#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "frontend_test.h"

#include <openloader/frontend/input.h>
#include <openloader/host/attach.h>

#include FIXTURE_PATHS_HEADER

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using D2RL::Input::ActionEvent;
using D2RL::Input::ActionEventKind;
using D2RL::Input::ActionHandle;
using D2RL::Input::ActionRegistration;
using D2RL::Input::ActionResult;
using D2RL::Input::Binding;
using D2RL::Input::BindingSlot;
using D2RL::Input::Key;
using D2RL::Input::Modifier;
using D2RL::Input::Result;

namespace {

struct FakeInputGame final : InputGame {
	std::set<uint32_t>    down;
	std::filesystem::path file;

	bool IsKeyDown(uint32_t virtualKey) noexcept override { return down.count(virtualKey) != 0; }
	std::filesystem::path BindingsFile() const override { return file; }
};

// Per-action callback state passed as userData.
struct Probe {
	ActionResult                 result = ActionResult::Handled;
	std::vector<ActionEvent>     events;
	std::function<void()>        during;
	const D2RL::PluginContext*   context = nullptr;
	ActionEventKind              raiseOn = ActionEventKind::Pressed;
};

ActionResult __cdecl OnAction(const D2RL::PluginContext* context, const ActionEvent* event, void* userData) noexcept {
	auto* probe    = static_cast<Probe*>(userData);
	probe->context = context;
	probe->events.push_back(*event);
	if (probe->during) {
		probe->during();
	}
	return probe->result;
}

// Records like OnAction, then raises on the event kind `during` leaves armed.
ActionResult __cdecl RaisingAction(const D2RL::PluginContext*, const ActionEvent* event, void* userData) noexcept {
	auto* probe = static_cast<Probe*>(userData);
	probe->events.push_back(*event);
	if (event->kind == probe->raiseOn) {
		RaiseException(0xE0001239, 0, 0, nullptr);
	}
	return ActionResult::Handled;
}

std::filesystem::path WorkFile(const char* name) {
	const auto dir = std::filesystem::path(FIXTURE_WORK_DIR) / "input" / name;
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	std::filesystem::create_directories(dir);
	return dir / "d2rloader" / "config" / "input-bindings.toml";
}

void WriteFile(const std::filesystem::path& path, const std::string& text) {
	std::filesystem::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out << text;
}

std::string ReadFile(const std::filesystem::path& path) {
	std::ifstream      in(path, std::ios::binary);
	std::ostringstream buffer;
	buffer << in.rdbuf();
	return buffer.str();
}

struct Fixture {
	Host          host;
	FakeInputGame game;
	InputProvider provider {game};

	Fixture() { CHECK(provider.AttachTo(*host.core)); }

	const D2RL::InputService* Service(const D2RL::PluginContext* context) {
		const void* table = nullptr;
		CHECK(host.core->Services().Query(context, D2RL::ServiceId::Input, 1, &table) ==
		      D2RL::ServiceQueryResult::Success);
		return static_cast<const D2RL::InputService*>(table);
	}
};

ActionRegistration MakeRegistration(const char* logicalId, Probe* probe, Binding primary = {Key::F5, Modifier::None},
                                    Binding secondary = {Key::None, Modifier::None}) {
	return ActionRegistration {
		.structSize       = D2RL::Input::ActionRegistrationSize,
		.flags            = 0,
		.logicalId        = logicalId,
		.displayName      = "Display",
		.category         = "Category",
		.defaultPrimary   = primary,
		.defaultSecondary = secondary,
		.callback         = OnAction,
		.userData         = probe,
	};
}

// Registers on a loading owner, then publishes it.
ActionHandle RegisterPublished(Fixture& f, FakeOwner& owner, const ActionRegistration& registration) {
	ActionHandle handle = 0;
	CHECK(f.provider.RegisterAction(&owner.context, &registration, &handle) == Result::Success);
	return handle;
}

bool SameBinding(const Binding& a, Key key, Modifier modifier) {
	return a.key == key && a.modifier == modifier;
}

} // namespace

FRONTEND_TEST(input_table) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "input.table");
	const auto* service = f.Service(&owner.context);
	CHECK(service != nullptr);
	CHECK_EQ(service->serviceSize, 32u);
	CHECK_EQ(service->serviceVersion, 1u);
	CHECK(service->registerAction != nullptr && service->unregisterAction != nullptr && service->getBinding != nullptr);
	CHECK(f.provider.Id() == D2RL::ServiceId::Input);
	CHECK_EQ(static_cast<uint32_t>(D2RL::ServiceId::Input), 7u);
	CHECK_EQ(f.provider.Version(), 1u);
	const void* table = nullptr;
	CHECK(f.host.core->Services().Query(&owner.context, D2RL::ServiceId::Input, 2, &table) ==
	      D2RL::ServiceQueryResult::UnsupportedVersion);
}

FRONTEND_TEST(input_register_validation) {
	Fixture   f;
	FakeOwner owner(*f.host.core, "input.valid", false);
	Probe     probe;
	auto      good   = MakeRegistration("act", &probe);
	ActionHandle handle = 77;

	CHECK(f.provider.RegisterAction(nullptr, &good, &handle) == Result::InvalidArgument);
	CHECK(f.provider.RegisterAction(&owner.context, nullptr, &handle) == Result::InvalidArgument);
	CHECK(f.provider.RegisterAction(&owner.context, &good, nullptr) == Result::InvalidArgument);
	CHECK_EQ(handle, 77u);

	// Null and empty plugin ids fail before the output is cleared.
	D2RL::PluginContext noId {};
	CHECK(f.provider.RegisterAction(&noId, &good, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 77u);
	D2RL::PluginContext emptyId {};
	emptyId.pluginId = "";
	CHECK(f.provider.RegisterAction(&emptyId, &good, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 77u);

	auto expect = [&](ActionRegistration registration, Result result) {
		handle = 77;
		CHECK(f.provider.RegisterAction(&owner.context, &registration, &handle) == result);
		CHECK_EQ(handle, 0u);
	};

	auto r = good;
	r.structSize = D2RL::Input::ActionRegistrationSize - 1;
	expect(r, Result::InvalidArgument);
	for (const char* id : {static_cast<const char*>(nullptr), "", "Upper", "with space", "slash/id", "\xc3\xa9"}) {
		r           = good;
		r.logicalId = id;
		expect(r, Result::InvalidArgument);
	}
	for (const char* name : {static_cast<const char*>(nullptr), "", "\xff\xfe"}) {
		r             = good;
		r.displayName = name;
		expect(r, Result::InvalidArgument);
	}
	r          = good;
	r.category = nullptr;
	expect(r, Result::InvalidArgument);
	r          = good;
	r.category = "\xc0";
	expect(r, Result::InvalidArgument);
	r                = good;
	r.defaultPrimary = {static_cast<Key>(0x01), Modifier::None};
	expect(r, Result::InvalidArgument);
	r                = good;
	r.defaultPrimary = {Key::A, static_cast<Modifier>(4)};
	expect(r, Result::InvalidArgument);
	r                = good;
	r.defaultPrimary = {Key::None, Modifier::Shift};
	expect(r, Result::InvalidArgument);
	r                  = good;
	r.defaultSecondary = {static_cast<Key>(0x88), Modifier::None};
	expect(r, Result::InvalidArgument);
	r          = good;
	r.callback = nullptr;
	expect(r, Result::InvalidArgument);
	// Argument errors win over unsupported flags.
	r.flags = 1;
	expect(r, Result::InvalidArgument);
	r       = good;
	r.flags = 1;
	expect(r, Result::Unsupported);

	// Argument checks come before the owner check.
	D2RL::PluginContext stranger {};
	stranger.pluginId = "input.stranger";
	r                 = good;
	r.callback        = nullptr;
	handle            = 77;
	CHECK(f.provider.RegisterAction(&stranger, &r, &handle) == Result::InvalidArgument);

	// A full-size registration with an empty category and valid UTF-8 text.
	r             = good;
	r.logicalId   = "a-b.c_9";
	r.displayName = "Caf\xc3\xa9";
	r.category    = "";
	handle        = 0;
	CHECK(f.provider.RegisterAction(&owner.context, &r, &handle) == Result::Success);
	CHECK(handle != 0);
	const auto info = f.provider.FindAction(handle);
	CHECK(info.has_value());
	CHECK_EQ(info->category, std::string("Extensions"));
	CHECK_EQ(info->displayName, std::string("Caf\xc3\xa9"));
	CHECK_EQ(info->pluginId, std::string("input.valid"));
	CHECK_EQ(info->state, 0);
	CHECK(SameBinding(info->primary, Key::F5, Modifier::None));
}

FRONTEND_TEST(input_register_owner_state) {
	Fixture      f;
	Probe        probe;
	auto         good   = MakeRegistration("act", &probe);
	ActionHandle handle = 77;

	D2RL::PluginContext stranger {};
	stranger.pluginId = "input.stranger";
	CHECK(f.provider.RegisterAction(&stranger, &good, &handle) == Result::OwnerInactive);
	CHECK_EQ(handle, 0u);

	FakeOwner published(*f.host.core, "input.published");
	handle = 77;
	CHECK(f.provider.RegisterAction(&published.context, &good, &handle) == Result::Busy);
	CHECK_EQ(handle, 0u);

	FakeOwner loading(*f.host.core, "input.loading", false);
	CHECK(f.provider.RegisterAction(&loading.context, &good, &handle) == Result::Success);
	CHECK(f.host.core->Owners().Drain(loading.key));
	CHECK(f.provider.RegisterAction(&loading.context, &good, &handle) == Result::OwnerInactive);
}

FRONTEND_TEST(input_register_conflict) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);

	ActionHandle first = 0, second = 0, other = 0;
	CHECK(f.provider.RegisterAction(&a.context, &reg, &first) == Result::Success);
	CHECK(f.provider.RegisterAction(&a.context, &reg, &second) == Result::Conflict);
	CHECK_EQ(second, 0u);
	CHECK(f.provider.RegisterAction(&b.context, &reg, &other) == Result::Success);
	CHECK(other != first);
	CHECK(f.provider.UnregisterAction(&a.context, first) == Result::Success);
	CHECK(f.provider.RegisterAction(&a.context, &reg, &second) == Result::Success);
	CHECK(second > other);
}

FRONTEND_TEST(input_binding_rules) {
	auto valid = [](uint32_t key, uint32_t modifier) {
		return IsValidInputBinding(Binding {static_cast<Key>(key), static_cast<Modifier>(modifier)});
	};
	std::set<uint32_t> accepted;
	for (uint32_t key = 0; key < 0x100; ++key) {
		if (valid(key, 0)) {
			accepted.insert(key);
		}
	}
	std::set<uint32_t> expected {0x00, 0x08, 0x09, 0x0d, 0x13, 0x14, 0x20, 0x21, 0x22, 0x23, 0x24, 0x2a, 0x2c, 0x2d, /* next */
	                             0x2e, 0x2f, 0x6a, 0x6b, 0x6d, 0x6e, 0x6f, 0x91, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
	                             0xc0, 0xdb, 0xdc, 0xdd, 0xde};
	for (uint32_t key = 0x30; key <= 0x39; ++key) expected.insert(key);
	for (uint32_t key = 0x41; key <= 0x5a; ++key) expected.insert(key);
	for (uint32_t key = 0x60; key <= 0x69; ++key) expected.insert(key);
	for (uint32_t key = 0x70; key <= 0x87; ++key) expected.insert(key);
	CHECK(accepted == expected);
	CHECK(!valid(0x10, 0) && !valid(0x11, 0) && !valid(0x12, 0) && !valid(0x1b, 0) && !valid(0x100, 0));
	CHECK(valid(0x41, 1) && valid(0x41, 2) && valid(0x41, 3));
	CHECK(!valid(0x41, 4));
	CHECK(!valid(0, 1) && !valid(0, 3));
}

FRONTEND_TEST(input_get_binding) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     probe;
	auto      reg    = MakeRegistration("act", &probe, {Key::F5, Modifier::None}, {Key::Q, Modifier::Alt});
	const ActionHandle handle = RegisterPublished(f, a, reg);

	Binding out {Key::Z, Modifier::Shift};
	CHECK(f.provider.GetBinding(&a.context, handle, static_cast<BindingSlot>(2), &out) == Result::InvalidArgument);
	CHECK(f.provider.GetBinding(nullptr, handle, BindingSlot::Primary, &out) == Result::InvalidArgument);
	CHECK(f.provider.GetBinding(&a.context, 0, BindingSlot::Primary, &out) == Result::InvalidArgument);
	CHECK(SameBinding(out, Key::Z, Modifier::Shift));
	CHECK(f.provider.GetBinding(&a.context, handle, BindingSlot::Primary, nullptr) == Result::InvalidArgument);

	D2RL::PluginContext stranger {};
	stranger.pluginId = "input.stranger";
	CHECK(f.provider.GetBinding(&stranger, handle, BindingSlot::Primary, &out) == Result::OwnerInactive);
	CHECK(SameBinding(out, Key::None, Modifier::None));
	out = {Key::Z, Modifier::Shift};
	CHECK(f.provider.GetBinding(&a.context, handle + 100, BindingSlot::Primary, &out) == Result::NotFound);
	CHECK(SameBinding(out, Key::None, Modifier::None));
	CHECK(f.provider.GetBinding(&b.context, handle, BindingSlot::Primary, &out) == Result::OwnerMismatch);

	CHECK(f.provider.GetBinding(&a.context, handle, BindingSlot::Primary, &out) == Result::Success);
	CHECK(SameBinding(out, Key::F5, Modifier::None));
	CHECK(f.provider.GetBinding(&a.context, handle, BindingSlot::Secondary, &out) == Result::Success);
	CHECK(SameBinding(out, Key::Q, Modifier::Alt));

	// Published owners keep reading; a rebind shows up.
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK(f.provider.SetBinding(handle, BindingSlot::Primary, {Key::F7, Modifier::Control}));
	CHECK(!f.provider.SetBinding(handle, BindingSlot::Primary, {Key::None, Modifier::Control}));
	CHECK(f.provider.GetBinding(&a.context, handle, BindingSlot::Primary, &out) == Result::Success);
	CHECK(SameBinding(out, Key::F7, Modifier::Control));
}

FRONTEND_TEST(input_unregister) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	const ActionHandle handle = RegisterPublished(f, a, reg);

	CHECK(f.provider.UnregisterAction(nullptr, handle) == Result::InvalidArgument);
	CHECK(f.provider.UnregisterAction(&a.context, 0) == Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	stranger.pluginId = "input.stranger";
	CHECK(f.provider.UnregisterAction(&stranger, handle) == Result::OwnerInactive);
	// No plugin-id check: a context without one fails on the owner lookup.
	D2RL::PluginContext noId {};
	CHECK(f.provider.UnregisterAction(&noId, handle) == Result::OwnerInactive);
	CHECK(f.provider.UnregisterAction(&a.context, handle + 100) == Result::NotFound);
	CHECK(f.provider.UnregisterAction(&b.context, handle) == Result::OwnerMismatch);
	CHECK(f.provider.UnregisterAction(&a.context, handle) == Result::Success);
	CHECK(f.provider.UnregisterAction(&a.context, handle) == Result::NotFound);
	CHECK(!f.provider.FindAction(handle).has_value());
	CHECK_EQ(f.provider.ActionCount(a.key), 0u);
}

FRONTEND_TEST(input_publish_activates) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	const ActionHandle handle = RegisterPublished(f, a, reg);

	CHECK(!f.provider.DispatchKeyDown(0x74));
	CHECK(probe.events.empty());
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK_EQ(f.provider.FindAction(handle)->state, 1);
	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(probe.events.size(), 1u);
	CHECK(probe.context == &a.context);
}

FRONTEND_TEST(input_dispatch_press_release) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::Shift});
	const ActionHandle handle = RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));

	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(probe.events.size(), 1u);
	const ActionEvent& pressed = probe.events[0];
	CHECK_EQ(pressed.structSize, 32u);
	CHECK_EQ(pressed.flags, 0u);
	CHECK_EQ(pressed.action, handle);
	CHECK(pressed.kind == ActionEventKind::Pressed);
	CHECK_EQ(pressed.reserved, 0u);
	CHECK(SameBinding(pressed.binding, Key::F5, Modifier::None));
	CHECK(f.provider.FindAction(handle)->primaryPressed);

	// Auto-repeat while held does not fire again.
	CHECK(!f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(probe.events.size(), 1u);

	f.provider.DispatchKeyUp(0x74);
	CHECK_EQ(probe.events.size(), 2u);
	CHECK(probe.events[1].kind == ActionEventKind::Released);
	CHECK(SameBinding(probe.events[1].binding, Key::F5, Modifier::None));
	CHECK(!f.provider.FindAction(handle)->primaryPressed);
	f.provider.DispatchKeyUp(0x74);
	CHECK_EQ(probe.events.size(), 2u);

	// F6 without shift does nothing; with shift the secondary fires.
	CHECK(!f.provider.DispatchKeyDown(0x75));
	f.game.down = {0x10};
	CHECK(f.provider.DispatchKeyDown(0x75));
	CHECK_EQ(probe.events.size(), 3u);
	CHECK(SameBinding(probe.events[2].binding, Key::F6, Modifier::Shift));
	CHECK(f.provider.FindAction(handle)->secondaryPressed);
	// Releasing the modifier key releases the binding.
	f.provider.DispatchKeyUp(0x10);
	CHECK_EQ(probe.events.size(), 4u);
	CHECK(probe.events[3].kind == ActionEventKind::Released);
	CHECK(!f.provider.FindAction(handle)->secondaryPressed);

	// F5 with a modifier held does not match the unmodified binding.
	CHECK(!f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(probe.events.size(), 4u);
	// Key 0 never matches.
	f.game.down.clear();
	CHECK(!f.provider.DispatchKeyDown(0));
}

FRONTEND_TEST(input_dispatch_order) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     first, second;
	first.result = ActionResult::Ignored;
	// Primary and secondary both on F5: an ignored primary falls through to
	// the secondary of the same action.
	auto regFirst  = MakeRegistration("first", &first, {Key::F5, Modifier::None}, {Key::F5, Modifier::None});
	auto regSecond = MakeRegistration("second", &second);
	RegisterPublished(f, a, regFirst);
	RegisterPublished(f, a, regSecond);
	CHECK(f.host.core->Owners().Publish(a.key));

	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(first.events.size(), 2u);
	CHECK(SameBinding(first.events[0].binding, Key::F5, Modifier::None));
	CHECK_EQ(second.events.size(), 1u);
	f.provider.DispatchKeyUp(0x74);
	CHECK_EQ(first.events.size(), 4u);
	CHECK_EQ(second.events.size(), 2u);

	// A handled press stops the walk.
	first.result = ActionResult::Handled;
	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(first.events.size(), 5u);
	CHECK_EQ(second.events.size(), 2u);

	// Nothing handled: not consumed.
	f.provider.DispatchKeyUp(0x74);
	first.result  = ActionResult::Ignored;
	second.result = ActionResult::Ignored;
	CHECK(!f.provider.DispatchKeyDown(0x74));
}

FRONTEND_TEST(input_dispatch_modifier_exact) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     shift, ctrl, alt;
	auto      rs = MakeRegistration("shift", &shift, {Key::A, Modifier::Shift});
	auto      rc = MakeRegistration("ctrl", &ctrl, {Key::A, Modifier::Control});
	auto      ra = MakeRegistration("alt", &alt, {Key::A, Modifier::Alt});
	RegisterPublished(f, a, rs);
	RegisterPublished(f, a, rc);
	RegisterPublished(f, a, ra);
	CHECK(f.host.core->Owners().Publish(a.key));

	f.game.down = {0x10, 0x11};
	CHECK(!f.provider.DispatchKeyDown(0x41));
	f.game.down = {0x11};
	CHECK(f.provider.DispatchKeyDown(0x41));
	CHECK_EQ(ctrl.events.size(), 1u);
	f.game.down = {0x12};
	CHECK(f.provider.DispatchKeyDown(0x41));
	CHECK_EQ(alt.events.size(), 1u);
	CHECK(shift.events.empty());
	// Releasing control releases only the control binding.
	f.provider.DispatchKeyUp(0x11);
	CHECK_EQ(ctrl.events.size(), 2u);
	CHECK_EQ(alt.events.size(), 1u);
}

FRONTEND_TEST(input_callback_invalid_result) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     bad, next;
	bad.result = static_cast<ActionResult>(5);
	auto rb    = MakeRegistration("bad", &bad);
	auto rn    = MakeRegistration("next", &next);
	RegisterPublished(f, a, rb);
	RegisterPublished(f, b, rn);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK(f.host.core->Owners().Publish(b.key));

	// The invalid result counts as ignored, so the walk continues. The fault
	// quiesces input.a, so the next action is on another owner.
	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(bad.events.size(), 1u);
	CHECK_EQ(next.events.size(), 1u);
	CHECK(f.host.log.Contains("E Input callback 'input.a/bad' returned an invalid result."));
	CHECK(f.host.log.Contains("faulted in input callback 'input.a/bad'"));
}

FRONTEND_TEST(input_callback_raises) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     bad, next;
	auto      rb = MakeRegistration("bad", &bad);
	rb.callback  = RaisingAction;
	auto rn      = MakeRegistration("next", &next);
	RegisterPublished(f, a, rb);
	RegisterPublished(f, b, rn);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK(f.host.core->Owners().Publish(b.key));

	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(bad.events.size(), 1u);
	CHECK_EQ(next.events.size(), 1u);
	CHECK(f.host.log.Contains("E Input callback 'input.a/bad' raised a structured exception."));
	CHECK(f.host.log.Contains("faulted in input callback 'input.a/bad'"));
	CHECK_EQ(f.host.core->Owners().UseCount(&a.context), 0u);
	// No in-flight callback is left behind for teardown to wait on.
	CHECK(f.host.core->Owners().Drain(a.key));
	CHECK(f.host.core->Owners().Finalize(a.key));
	CHECK_EQ(f.provider.ActionCount(a.key), 0u);
}

FRONTEND_TEST(input_release_callback_raises) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     bad;
	bad.raiseOn  = ActionEventKind::Released;
	auto reg     = MakeRegistration("bad", &bad);
	reg.callback = RaisingAction;
	RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));

	CHECK(f.provider.DispatchKeyDown(0x74));
	f.provider.DispatchKeyUp(0x74);
	CHECK_EQ(bad.events.size(), 2u);
	CHECK(f.host.log.Contains("E Input callback 'input.a/bad' raised a structured exception."));
	CHECK(!f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(bad.events.size(), 2u);
	CHECK(f.host.core->Owners().Drain(a.key));
	CHECK(f.host.core->Owners().Finalize(a.key));
}

FRONTEND_TEST(input_owner_quiesce) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	const ActionHandle handle = RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK(f.provider.DispatchKeyDown(0x74));

	CHECK(f.host.core->Owners().QuiescePublished(a.key));
	const auto info = f.provider.FindAction(handle);
	CHECK(info.has_value());
	CHECK_EQ(info->state, 2);
	CHECK(!info->primaryPressed);
	f.provider.DispatchKeyUp(0x74);
	CHECK(!f.provider.DispatchKeyDown(0x74));
	CHECK_EQ(probe.events.size(), 1u);
	Binding out {};
	CHECK(f.provider.GetBinding(&a.context, handle, BindingSlot::Primary, &out) == Result::OwnerInactive);
	CHECK(!f.provider.SetBinding(handle, BindingSlot::Primary, {Key::B, Modifier::None}));
	// Teardown policy: a quiesced owner may still unregister.
	CHECK(f.provider.UnregisterAction(&a.context, handle) == Result::Success);
	CHECK_EQ(f.provider.ActionCount(), 0u);
}

FRONTEND_TEST(input_owner_finalize) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner b(*f.host.core, "input.b", false);
	Probe     probe;
	auto      r1 = MakeRegistration("one", &probe);
	auto      r2 = MakeRegistration("two", &probe);
	RegisterPublished(f, a, r1);
	RegisterPublished(f, a, r2);
	const ActionHandle kept = RegisterPublished(f, b, r1);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK(f.host.core->Owners().Publish(b.key));
	CHECK_EQ(f.provider.ActionCount(a.key), 2u);

	CHECK(f.host.core->Owners().Drain(a.key));
	CHECK_EQ(f.provider.ActionCount(a.key), 2u);
	CHECK(f.host.core->Owners().Finalize(a.key));
	CHECK_EQ(f.provider.ActionCount(a.key), 0u);
	CHECK_EQ(f.provider.ActionCount(), 1u);
	CHECK(f.provider.FindAction(kept).has_value());
	// Failed publication quiesces and the rollback finalizes.
	FakeOwner c(*f.host.core, "input.c", false);
	RegisterPublished(f, c, r1);
	CHECK(f.host.core->Owners().Rollback(c.key));
	CHECK_EQ(f.provider.ActionCount(c.key), 0u);
}

FRONTEND_TEST(input_finalize_waits_for_callback) {
	Fixture           f;
	FakeOwner         a(*f.host.core, "input.a", false);
	Probe             probe;
	std::atomic<bool> entered {false}, release {false}, finalized {false};
	probe.during = [&] {
		entered = true;
		while (!release) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	auto reg = MakeRegistration("act", &probe);
	RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));

	std::thread dispatcher([&] { f.provider.DispatchKeyDown(0x74); });
	while (!entered) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	std::thread teardown([&] {
		f.host.core->Owners().Drain(a.key);
		f.host.core->Owners().Finalize(a.key);
		finalized = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	// The callback holds a use of the published owner, so teardown waits.
	CHECK(!finalized);
	release = true;
	dispatcher.join();
	teardown.join();
	CHECK(finalized);
	CHECK_EQ(f.provider.ActionCount(), 0u);
}

FRONTEND_TEST(input_unregister_from_callback) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	ActionHandle handle = 0;
	Result       inside = Result::Unavailable;
	probe.during = [&] { inside = f.provider.UnregisterAction(&a.context, handle); };
	auto reg = MakeRegistration("act", &probe);
	handle   = RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));

	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK(inside == Result::Success);
	CHECK_EQ(f.provider.ActionCount(), 0u);
	// The released key finds nothing.
	f.provider.DispatchKeyUp(0x74);
	CHECK_EQ(probe.events.size(), 1u);
}

FRONTEND_TEST(input_unregister_waits_for_callback) {
	Fixture           f;
	FakeOwner         a(*f.host.core, "input.a", false);
	Probe             probe;
	std::atomic<bool> entered {false}, release {false}, done {false};
	probe.during = [&] {
		entered = true;
		while (!release) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	auto reg = MakeRegistration("act", &probe);
	const ActionHandle handle = RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));

	std::thread dispatcher([&] { f.provider.DispatchKeyDown(0x74); });
	while (!entered) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	Result      result = Result::Unavailable;
	std::thread remover([&] {
		result = f.provider.UnregisterAction(&a.context, handle);
		done   = true;
	});
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	CHECK(!done);
	// Already unreachable for lookups while the callback drains.
	CHECK(!f.provider.FindAction(handle).has_value());
	release = true;
	dispatcher.join();
	remover.join();
	CHECK(result == Result::Success);
}

FRONTEND_TEST(input_stale_handles) {
	Fixture   f;
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	ActionHandle old = 0;
	D2RL::PluginContext* context = nullptr;
	FakeOwner first(*f.host.core, "input.a", false);
	context = &first.context;
	old     = RegisterPublished(f, first, reg);
	CHECK(f.host.core->Owners().Rollback(first.key));

	// Same context address, new generation.
	const auto key = f.host.core->Owners().Register(context);
	CHECK(key.has_value());
	CHECK(key->generation != first.key.generation);
	Binding out {};
	CHECK(f.provider.GetBinding(context, old, BindingSlot::Primary, &out) == Result::NotFound);
	CHECK(f.provider.UnregisterAction(context, old) == Result::NotFound);
	ActionHandle fresh = 0;
	CHECK(f.provider.RegisterAction(context, &reg, &fresh) == Result::Success);
	CHECK(fresh != old);
	// Handles are owner-bound: another owner's handle is a mismatch.
	FakeOwner other(*f.host.core, "input.other", false);
	CHECK(f.provider.GetBinding(&other.context, fresh, BindingSlot::Primary, &out) == Result::OwnerMismatch);
	CHECK(f.provider.UnregisterAction(&other.context, fresh) == Result::OwnerMismatch);
	CHECK(f.host.core->Owners().Rollback(*key));
}

FRONTEND_TEST(input_bindings_load) {
	Fixture f;
	f.game.file = WorkFile("load");
	WriteFile(f.game.file,
	          "schema_version = 1\n"
	          "\n[bindings.\"input.a/act\"]\n"
	          "primary_key = 66\nprimary_modifier = 2\n"
	          "secondary_key = 117\nsecondary_modifier = 1\n"
	          "has_custom_defaults = true\n"
	          "custom_primary_key = 67\ncustom_primary_modifier = 0\n"
	          "custom_secondary_key = 0\ncustom_secondary_modifier = 0\n"
	          "\n[bindings.\"input.a/bad\"]\n"
	          "primary_key = 16\nprimary_modifier = 0\n"
	          "secondary_key = 65\nsecondary_modifier = 9\n"
	          "has_custom_defaults = true\n"
	          "custom_primary_key = 67\ncustom_primary_modifier = 0\n"
	          "custom_secondary_key = 1\ncustom_secondary_modifier = 0\n"
	          "\n[bindings.\"input.a/text\"]\n"
	          "primary_key = 68\nprimary_modifier = 0\n"
	          "has_custom_defaults = \"true\"\n"
	          "custom_primary_key = 69\n");
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      ra  = MakeRegistration("act", &probe, {Key::F5, Modifier::None}, {Key::None, Modifier::None});
	auto      rb  = MakeRegistration("bad", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::None});
	auto      rt  = MakeRegistration("text", &probe);
	auto      rn  = MakeRegistration("new", &probe, {Key::F8, Modifier::Alt});
	const auto act  = RegisterPublished(f, a, ra);
	const auto bad  = RegisterPublished(f, a, rb);
	const auto text = RegisterPublished(f, a, rt);
	const auto neu  = RegisterPublished(f, a, rn);

	auto info = f.provider.FindAction(act);
	CHECK(SameBinding(info->primary, Key::B, Modifier::Control));
	CHECK(SameBinding(info->secondary, Key::F6, Modifier::Shift));
	CHECK(SameBinding(info->defaultPrimary, Key::F5, Modifier::None));
	CHECK(info->hasCustomDefaults);
	CHECK(SameBinding(info->customPrimary, Key::C, Modifier::None));
	Binding out {};
	CHECK(f.provider.GetBinding(&a.context, act, BindingSlot::Primary, &out) == Result::Success);
	CHECK(SameBinding(out, Key::B, Modifier::Control));

	// Invalid saved bindings are cleared rather than replaced by defaults.
	info = f.provider.FindAction(bad);
	CHECK(SameBinding(info->primary, Key::None, Modifier::None));
	CHECK(SameBinding(info->secondary, Key::None, Modifier::None));
	CHECK(!info->hasCustomDefaults);
	CHECK(SameBinding(info->customPrimary, Key::None, Modifier::None));

	// The flag compares the value text, so a quoted "true" sets it; missing values read as 0.
	info = f.provider.FindAction(text);
	CHECK(SameBinding(info->primary, Key::D, Modifier::None));
	CHECK(SameBinding(info->secondary, Key::None, Modifier::None));
	CHECK(info->hasCustomDefaults);
	CHECK(SameBinding(info->customPrimary, Key::E, Modifier::None));

	info = f.provider.FindAction(neu);
	CHECK(SameBinding(info->primary, Key::F8, Modifier::Alt));
	CHECK(!f.host.log.Contains("Could not read saved plugin input bindings"));
}

FRONTEND_TEST(input_bindings_load_value_rules) {
	Fixture f;
	f.game.file = WorkFile("values");
	WriteFile(f.game.file,
	          "schema_version = 1\n"
	          "bindings.\"input.a/neg\".primary_key = -5\n"
	          "bindings.\"input.a/neg\".secondary_key = true\n"
	          "\n[bindings.\"input.a/str\"]\n"
	          "primary_key = \"66\"\nprimary_modifier = \"+1\"\n"
	          "\n[bindings.\"input.a/big\"]\n"
	          "primary_key = 4294967296\n"
	          "\n[BINDINGS.\"INPUT.A/UP\"]\n"
	          "PRIMARY_KEY = 67\n");
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      rneg = MakeRegistration("neg", &probe);
	auto      rstr = MakeRegistration("str", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::None});
	auto      rbig = MakeRegistration("big", &probe);
	auto      rup  = MakeRegistration("up", &probe);
	const auto neg = RegisterPublished(f, a, rneg);
	const auto str = RegisterPublished(f, a, rstr);
	const auto big = RegisterPublished(f, a, rbig);
	const auto up  = RegisterPublished(f, a, rup);

	// Values that are not plain digits within uint32 never create a saved entry.
	CHECK(SameBinding(f.provider.FindAction(neg)->primary, Key::F5, Modifier::None));
	CHECK(SameBinding(f.provider.FindAction(big)->primary, Key::F5, Modifier::None));
	// Quoted digits are accepted; "+1" is skipped, so the modifier stays 0 and
	// the saved entry replaces both slots.
	auto info = f.provider.FindAction(str);
	CHECK(SameBinding(info->primary, Key::B, Modifier::None));
	CHECK(SameBinding(info->secondary, Key::None, Modifier::None));
	// Keys are matched case-insensitively.
	CHECK(SameBinding(f.provider.FindAction(up)->primary, Key::C, Modifier::None));
	CHECK(!f.host.log.Contains("Could not read saved plugin input bindings"));
}

FRONTEND_TEST(input_bindings_parse_error) {
	Fixture f;
	f.game.file = WorkFile("parse");
	WriteFile(f.game.file, "schema_version = 1\n[bindings.\"input.a/act\"\nprimary_key = 66\n");
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg    = MakeRegistration("act", &probe);
	const auto handle = RegisterPublished(f, a, reg);
	CHECK(f.host.log.Contains("E Could not read saved plugin input bindings: "));
	CHECK(SameBinding(f.provider.FindAction(handle)->primary, Key::F5, Modifier::None));
	// The file is read once per provider.
	f.host.log.Clear();
	auto other = MakeRegistration("other", &probe);
	RegisterPublished(f, a, other);
	CHECK(!f.host.log.Contains("Could not read"));
}

FRONTEND_TEST(input_bindings_size_limit) {
	Fixture f;
	f.game.file = WorkFile("large");
	WriteFile(f.game.file, std::string((1u << 20) + 1, '#'));
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	RegisterPublished(f, a, reg);
	CHECK(f.host.log.Contains("E Could not read saved plugin input bindings: "));
}

FRONTEND_TEST(input_bindings_save) {
	const auto file = WorkFile("save");
	WriteFile(file, "schema_version = 1\n\n[bindings.\"zz.other/kept\"]\nprimary_key = 65\nprimary_modifier = 0\n");
	ActionHandle handle = 0;
	{
		Fixture f;
		f.game.file = file;
		FakeOwner a(*f.host.core, "input.a", false);
		Probe     probe;
		auto      reg = MakeRegistration("act", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::Shift});
		auto      staged = MakeRegistration("staged", &probe);
		handle = RegisterPublished(f, a, reg);
		CHECK(f.host.core->Owners().Publish(a.key));
		FakeOwner b(*f.host.core, "input.b", false);
		RegisterPublished(f, b, staged);
		CHECK(f.provider.SetBinding(handle, BindingSlot::Primary, {Key::F9, Modifier::Control}));
		CHECK(f.provider.SaveBindings());
		CHECK(!std::filesystem::exists(std::filesystem::path(file) += L".tmp"));
		CHECK(f.host.core->Owners().Rollback(b.key));
	}
	const std::string expected =
		"schema_version = 1\n"
		"\n[bindings.\"input.a/act\"]\n"
		"primary_key = 120\nprimary_modifier = 2\n"
		"secondary_key = 117\nsecondary_modifier = 1\n"
		"has_custom_defaults = false\n"
		"custom_primary_key = 0\ncustom_primary_modifier = 0\n"
		"custom_secondary_key = 0\ncustom_secondary_modifier = 0\n"
		"\n[bindings.\"zz.other/kept\"]\n"
		"primary_key = 65\nprimary_modifier = 0\n"
		"secondary_key = 0\nsecondary_modifier = 0\n"
		"has_custom_defaults = false\n"
		"custom_primary_key = 0\ncustom_primary_modifier = 0\n"
		"custom_secondary_key = 0\ncustom_secondary_modifier = 0\n";
	CHECK_EQ(ReadFile(file), expected);

	// A new provider restores the binding.
	Fixture f;
	f.game.file = file;
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe);
	const auto restored = RegisterPublished(f, a, reg);
	CHECK(SameBinding(f.provider.FindAction(restored)->primary, Key::F9, Modifier::Control));
	CHECK(SameBinding(f.provider.FindAction(restored)->secondary, Key::F6, Modifier::Shift));
}

FRONTEND_TEST(input_bindings_write_failure) {
	{
		Fixture f;
		// The temporary file's directory is a regular file.
		const auto dir = WorkFile("blocked").parent_path();
		std::filesystem::create_directories(dir.parent_path());
		WriteFile(dir.parent_path() / "blocker", "x");
		f.game.file = dir.parent_path() / "blocker" / "input-bindings.toml";
		CHECK(!f.provider.SaveBindings());
		CHECK(f.host.log.Contains("E Could not write the temporary plugin input-bindings file."));
	}
	{
		// The target is a directory, so the replace fails.
		Fixture    f;
		const auto target = WorkFile("replace");
		std::filesystem::create_directories(target);
		f.game.file = target;
		CHECK(!f.provider.SaveBindings());
		CHECK(f.host.log.Contains("E Could not replace the plugin input-bindings file."));
	}
	{
		// No root: nothing is written.
		Fixture f;
		CHECK(!f.provider.SaveBindings());
		CHECK(f.host.log.Lines().empty());
	}
}

FRONTEND_TEST(input_detach_clears_instance) {
	Host          host;
	FakeInputGame game;
	InputProvider provider(game);
	CHECK(InputProvider::Instance() == nullptr);
	CHECK(provider.AttachTo(*host.core));
	CHECK(InputProvider::Instance() == &provider);
	const auto* table = static_cast<const D2RL::InputService*>(provider.Table());
	provider.Detach();
	CHECK(InputProvider::Instance() == nullptr);
	FakeOwner    owner(*host.core, "input.a", false);
	Probe        probe;
	auto         reg    = MakeRegistration("act", &probe);
	ActionHandle handle = 0;
	CHECK(table->registerAction(&owner.context, &reg, &handle) == Result::Unavailable);
	Binding out {};
	CHECK(table->getBinding(&owner.context, 1, BindingSlot::Primary, &out) == Result::Unavailable);
	CHECK(table->unregisterAction(&owner.context, 1) == Result::Unavailable);
	const void* queried = nullptr;
	CHECK(host.core->Services().Query(&owner.context, D2RL::ServiceId::Input, 1, &queried) ==
	      D2RL::ServiceQueryResult::Unavailable);
}

// Fixture plugin: queries Input v1 and registers during load, the host
// presses and releases through the fake, then unload tears the action down.
FRONTEND_TEST(plugin_input_scenario) {
	Game game(FIXTURE_WORK_DIR, "input_scenario");
	game.Put(FIXTURE_DLL_input_fixture, D2RL::LoadScope::Mod, L"input_fixture.dll");
	Fixture f;
	f.game.file = WorkFile("scenario");
	f.host.core->LoadStartupPlugins(game.settings);

	CHECK(openloader::test::HasRecord("input.query:0:32:1"));
	CHECK(openloader::test::HasRecord("input.register:0:1"));
	CHECK(openloader::test::HasRecord("input.duplicate:1:4"));
	CHECK(openloader::test::HasRecord("input.binding:0:117:1"));
	const auto loaded = FindLoaded(f.host.core->LoadedPlugins(), "input.plugin");
	CHECK(loaded.has_value());
	CHECK_EQ(f.provider.ActionCount(loaded->owner), 1u);

	CHECK(f.provider.DispatchKeyDown(0x74));
	CHECK(openloader::test::HasRecord("input.event:1:116:0:1:1"));
	f.provider.DispatchKeyUp(0x74);
	CHECK(openloader::test::HasRecord("input.event:2:116:0:1:1"));
	f.game.down = {0x10};
	CHECK(f.provider.DispatchKeyDown(0x75));
	CHECK(openloader::test::HasRecord("input.event:1:117:1:1:1"));
	f.game.down.clear();

	const auto owner = loaded->owner;
	f.host.core->UnloadLoadedPlugins();
	// The unload export runs after quiesce: reads answer OwnerInactive and
	// the teardown policy still lets the plugin unregister.
	CHECK(openloader::test::HasRecord("input.unload:7:0"));
	CHECK_EQ(f.provider.ActionCount(owner), 0u);
	CHECK_EQ(f.provider.ActionCount(), 0u);
	CHECK(!f.provider.DispatchKeyDown(0x74));
}

FRONTEND_TEST(input_controls_enum_snapshot) {
	Fixture   f;
	FakeOwner a(*f.host.core, "input.a", false);
	FakeOwner staged(*f.host.core, "input.staged", false);
	Probe     probe;

	auto r1        = MakeRegistration("z-first", &probe);
	r1.displayName = "Zeta First";
	r1.category    = "Zeta";
	auto r2        = MakeRegistration("ext-one", &probe);
	r2.displayName = "Ext One";
	r2.category    = "";
	auto r3        = MakeRegistration("alpha-one", &probe);
	r3.displayName = "Alpha One";
	r3.category    = "Alpha";
	auto r4        = MakeRegistration("ext-two", &probe);
	r4.displayName = "Ext Two";
	r4.category    = "Extensions";
	auto rStaged   = MakeRegistration("staged-act", &probe);
	rStaged.displayName = "Staged";
	rStaged.category    = "Alpha";

	RegisterPublished(f, a, r1);
	RegisterPublished(f, a, r2);
	RegisterPublished(f, a, r3);
	RegisterPublished(f, a, r4);
	RegisterPublished(f, staged, rStaged);
	CHECK(f.host.core->Owners().Publish(a.key));

	struct Row {
		int32_t     actionId;
		std::string category;
		std::string displayName;
	};
	std::vector<Row> rows;
	const uint32_t   count = f.provider.EnumControlsActions(
		[](int32_t actionId, const char* category, const char* displayName, void* userData) {
			static_cast<std::vector<Row>*>(userData)->push_back(Row {actionId, category, displayName});
		},
		&rows);
	CHECK_EQ(count, 4u);
	CHECK_EQ(rows.size(), 4u);
	CHECK_EQ(rows[0].actionId, -1);
	CHECK_EQ(rows[0].category, std::string("Alpha"));
	CHECK_EQ(rows[0].displayName, std::string("Alpha One"));
	CHECK_EQ(rows[1].actionId, -2);
	CHECK_EQ(rows[1].category, std::string("Extensions"));
	CHECK_EQ(rows[1].displayName, std::string("Ext One"));
	CHECK_EQ(rows[2].actionId, -3);
	CHECK_EQ(rows[2].category, std::string("Extensions"));
	CHECK_EQ(rows[2].displayName, std::string("Ext Two"));
	CHECK_EQ(rows[3].actionId, -4);
	CHECK_EQ(rows[3].category, std::string("Zeta"));
	CHECK_EQ(rows[3].displayName, std::string("Zeta First"));

	CHECK_EQ(f.provider.EnumControlsActions(nullptr, nullptr), 4u);
	CHECK(f.host.core->Owners().Rollback(staged.key));
}

FRONTEND_TEST(input_controls_assign_and_persist) {
	const auto file = WorkFile("controls_assign");
	{
		Fixture   f;
		f.game.file = file;
		FakeOwner a(*f.host.core, "input.a", false);
		Probe     probe;
		auto      r1 = MakeRegistration("act1", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::None});
		r1.displayName = "Action One";
		r1.category    = "Alpha";
		auto r2        = MakeRegistration("act2", &probe, {Key::F7, Modifier::None}, {Key::None, Modifier::None});
		r2.displayName = "Action Two";
		r2.category    = "Beta";
		const ActionHandle h1 = RegisterPublished(f, a, r1);
		const ActionHandle h2 = RegisterPublished(f, a, r2);
		CHECK(f.host.core->Owners().Publish(a.key));
		CHECK_EQ(f.provider.EnumControlsActions(nullptr, nullptr), 2u);

		const char* err = nullptr;
		// In D2R's KeyBindingPanel, slot 1 is Key 1 (Primary) and slot 0 is Key 2 (Secondary).
		CHECK(f.provider.AssignControlsBinding(-1, 1, static_cast<uint32_t>(Key::B), &err));
		CHECK(err == nullptr);
		CHECK(SameBinding(f.provider.FindAction(h1)->primary, Key::B, Modifier::None));

		CHECK(f.provider.AssignControlsBinding(-1, 0, 0x1000u | static_cast<uint32_t>(Key::C), &err));
		CHECK(err == nullptr);
		CHECK(SameBinding(f.provider.FindAction(h1)->secondary, Key::C, Modifier::Shift));

		CHECK(f.provider.AssignControlsBinding(-2, 1, 0x2000u | static_cast<uint32_t>(Key::D), &err));
		CHECK(SameBinding(f.provider.FindAction(h2)->primary, Key::D, Modifier::Control));

		CHECK(f.provider.AssignControlsBinding(-2, 0, 0x4000u | static_cast<uint32_t>(Key::E), &err));
		CHECK(SameBinding(f.provider.FindAction(h2)->secondary, Key::E, Modifier::Alt));

		// Conflict unbinding: assigning Ctrl+D to action 1 primary unbinds action 2 primary.
		CHECK(f.provider.AssignControlsBinding(-1, 1, 0x2000u | static_cast<uint32_t>(Key::D), &err));
		CHECK(SameBinding(f.provider.FindAction(h1)->primary, Key::D, Modifier::Control));
		CHECK(SameBinding(f.provider.FindAction(h2)->primary, Key::None, Modifier::None));

		// Controller slots, invalid modifiers, invalid keys, and unknown actions are rejected.
		CHECK(!f.provider.AssignControlsBinding(-1, 2, static_cast<uint32_t>(Key::A), &err));
		CHECK(err != nullptr);
		CHECK(!f.provider.AssignControlsBinding(-1, -1, static_cast<uint32_t>(Key::A), &err));
		CHECK(err != nullptr);
		CHECK(!f.provider.AssignControlsBinding(-1, 0, 0x3000u | static_cast<uint32_t>(Key::A), &err));
		CHECK(err != nullptr);
		CHECK(!f.provider.AssignControlsBinding(-1, 0, 0x10u, &err));
		CHECK(err != nullptr);
		CHECK(!f.provider.AssignControlsBinding(-1, 0, 0u, &err));
		CHECK(err != nullptr);
		CHECK(!f.provider.AssignControlsBinding(0, 0, static_cast<uint32_t>(Key::A), &err));
		CHECK(err == nullptr);
		CHECK(!f.provider.AssignControlsBinding(-99, 0, static_cast<uint32_t>(Key::A), &err));
		CHECK(err == nullptr);
	}

	// Reopening loads the persisted bindings from input-bindings.toml.
	Fixture   reloaded;
	reloaded.game.file = file;
	FakeOwner a(*reloaded.host.core, "input.a", false);
	Probe     probe;
	auto      r1 = MakeRegistration("act1", &probe);
	auto      r2 = MakeRegistration("act2", &probe);
	const ActionHandle h1 = RegisterPublished(reloaded, a, r1);
	const ActionHandle h2 = RegisterPublished(reloaded, a, r2);
	CHECK(SameBinding(reloaded.provider.FindAction(h1)->primary, Key::D, Modifier::Control));
	CHECK(SameBinding(reloaded.provider.FindAction(h1)->secondary, Key::C, Modifier::Shift));
	CHECK(SameBinding(reloaded.provider.FindAction(h2)->primary, Key::None, Modifier::None));
	CHECK(SameBinding(reloaded.provider.FindAction(h2)->secondary, Key::E, Modifier::Alt));
}

FRONTEND_TEST(input_controls_clear_and_text) {
	Fixture   f;
	f.game.file = WorkFile("controls_clear");
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      r1 = MakeRegistration("act1", &probe, {Key::PageUp, Modifier::Alt}, {Key::F12, Modifier::Shift});
	r1.displayName = "Open Map";
	r1.category    = "Alpha";
	auto r2        = MakeRegistration("act2", &probe, {Key::Numpad5, Modifier::Control}, {Key::None, Modifier::None});
	r2.displayName = "Quick Cast";
	r2.category    = "Beta";
	RegisterPublished(f, a, r1);
	RegisterPublished(f, a, r2);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK_EQ(f.provider.EnumControlsActions(nullptr, nullptr), 2u);

	// Rotating TLS ring keeps multiple returned strings valid at once.
	const char* name1 = f.provider.GetControlsActionName(-1);
	const char* name2 = f.provider.GetControlsActionName(-2);
	const char* text1 = f.provider.GetControlsKeyText(-1, 1);
	const char* text2 = f.provider.GetControlsKeyText(-1, 0);
	const char* text3 = f.provider.GetControlsKeyText(-2, 1);
	CHECK_EQ(std::string(name1), std::string("Open Map"));
	CHECK_EQ(std::string(name2), std::string("Quick Cast"));
	CHECK_EQ(std::string(text1), std::string("Alt+Page Up"));
	CHECK_EQ(std::string(text2), std::string("Shift+F12"));
	CHECK_EQ(std::string(text3), std::string("Ctrl+Numpad 5"));
	CHECK_EQ(std::string(f.provider.GetControlsActionName(-99)), std::string(""));
	CHECK_EQ(std::string(f.provider.GetControlsKeyText(-2, 0)), std::string("None"));
	CHECK_EQ(std::string(f.provider.GetControlsKeyText(-1, 2)), std::string(""));

	CHECK(f.provider.IsControlsBound(-1, 1));
	CHECK(f.provider.IsControlsBound(-1, 0));
	CHECK(f.provider.IsControlsBound(-2, 1));
	CHECK(!f.provider.IsControlsBound(-2, 0));
	CHECK(!f.provider.IsControlsBound(-1, 2));
	CHECK(!f.provider.IsControlsBound(-99, 1));

	CHECK(f.provider.ClearControlsBinding(-1, 1));
	CHECK(!f.provider.IsControlsBound(-1, 1));
	CHECK_EQ(std::string(f.provider.GetControlsKeyText(-1, 1)), std::string("None"));
	CHECK(!f.provider.ClearControlsBinding(-1, 1));
	CHECK(!f.provider.ClearControlsBinding(-1, 2));
	CHECK(!f.provider.ClearControlsBinding(-99, 1));
}

FRONTEND_TEST(input_controls_panel_events) {
	Fixture   f;
	f.game.file = WorkFile("controls_events");
	FakeOwner a(*f.host.core, "input.a", false);
	Probe     probe;
	auto      reg = MakeRegistration("act", &probe, {Key::F5, Modifier::None}, {Key::F6, Modifier::Shift});
	const ActionHandle handle = RegisterPublished(f, a, reg);
	CHECK(f.host.core->Owners().Publish(a.key));
	CHECK_EQ(f.provider.EnumControlsActions(nullptr, nullptr), 1u);

	// Capture state suppresses plugin key-down dispatch while active.
	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_CAPTURE_STATE, 1u);
	CHECK(!f.provider.DispatchKeyDown(static_cast<uint32_t>(Key::F5)));
	CHECK(probe.events.empty());
	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_CAPTURE_STATE, 0u);
	CHECK(f.provider.DispatchKeyDown(static_cast<uint32_t>(Key::F5)));
	CHECK_EQ(probe.events.size(), 1u);
	f.provider.DispatchKeyUp(static_cast<uint32_t>(Key::F5));

	// Rebind, save custom defaults, reset to defaults, restore custom defaults, then delete custom defaults.
	CHECK(f.provider.AssignControlsBinding(-1, 1, static_cast<uint32_t>(Key::G), nullptr));
	CHECK(f.provider.AssignControlsBinding(-1, 0, 0x2000u | static_cast<uint32_t>(Key::H), nullptr));
	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_SAVE_CUSTOM_DEFAULTS, 0u);
	auto info = f.provider.FindAction(handle);
	CHECK(info->hasCustomDefaults);
	CHECK(SameBinding(info->customPrimary, Key::G, Modifier::None));
	CHECK(SameBinding(info->customSecondary, Key::H, Modifier::Control));

	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_RESET_DEFAULTS, 0u);
	info = f.provider.FindAction(handle);
	CHECK(SameBinding(info->primary, Key::F5, Modifier::None));
	CHECK(SameBinding(info->secondary, Key::F6, Modifier::Shift));

	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_RESTORE_CUSTOM_DEFAULTS, 0u);
	info = f.provider.FindAction(handle);
	CHECK(SameBinding(info->primary, Key::G, Modifier::None));
	CHECK(SameBinding(info->secondary, Key::H, Modifier::Control));

	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_DELETE_CUSTOM_DEFAULTS, 0u);
	info = f.provider.FindAction(handle);
	CHECK(!info->hasCustomDefaults);
	CHECK(SameBinding(info->customPrimary, Key::None, Modifier::None));
	CHECK(SameBinding(info->customSecondary, Key::None, Modifier::None));

	// Restoring custom defaults after delete leaves current bindings unchanged.
	CHECK(f.provider.AssignControlsBinding(-1, 1, static_cast<uint32_t>(Key::J), nullptr));
	f.provider.HandleControlsPanelEvent(OL_KEYBIND_PANEL_EVENT_RESTORE_CUSTOM_DEFAULTS, 0u);
	CHECK(SameBinding(f.provider.FindAction(handle)->primary, Key::J, Modifier::None));
}
