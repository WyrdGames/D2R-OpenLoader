#include "frontend_test.h"

#include <openloader/frontend/overlay.h>

#include FIXTURE_PATHS_HEADER

#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace openloader::frontend;
using namespace openloader::frontend::test;
using openloader::core::OwnerState;
using Result = D2RL::Overlay::Result;

namespace {

constexpr float Nan = std::numeric_limits<float>::quiet_NaN();
constexpr float Inf = std::numeric_limits<float>::infinity();

// Records every renderer call as a line of text.
struct FakeGame final : OverlayGame {
	OverlayFrameInputs       inputs {1920.0f, 1080.0f, 0.016f, 16.0f};
	bool                     inputsAvailable = true;
	bool                     windowOpens     = true;
	int                      list            = 0;
	std::vector<std::string> calls;

	bool ReadFrameInputs(OverlayFrameInputs& out) noexcept override {
		out = inputs;
		return inputsAvailable;
	}
	void* BeginOverlayWindow(float width, float height) noexcept override {
		calls.push_back(std::format("begin {} {}", width, height));
		return windowOpens ? &list : nullptr;
	}
	void EndOverlayWindow() noexcept override { calls.push_back("end"); }
	void AddLine(void* drawList, OverlayVec2 a, OverlayVec2 b, uint32_t color, float thickness) noexcept override {
		calls.push_back(std::format("line {} {},{} {},{} {:08x} {}", drawList == &list, a.x, a.y, b.x, b.y, color, thickness));
	}
	void AddRect(void*, OverlayVec2 a, OverlayVec2 b, uint32_t color, float rounding, float thickness) noexcept override {
		calls.push_back(std::format("rect {},{} {},{} {:08x} {} {}", a.x, a.y, b.x, b.y, color, rounding, thickness));
	}
	void AddRectFilled(void*, OverlayVec2 a, OverlayVec2 b, uint32_t color, float rounding) noexcept override {
		calls.push_back(std::format("fill {},{} {},{} {:08x} {}", a.x, a.y, b.x, b.y, color, rounding));
	}
	void AddText(void*, float size, OverlayVec2 pos, uint32_t color, const char* begin, const char* end) noexcept override {
		calls.push_back(std::format("text {} {},{} {:08x} {}", size, pos.x, pos.y, color, std::string(begin, end).size()));
	}
	OverlayVec2 CalcTextSize(const char* begin, const char* end) noexcept override {
		return {static_cast<float>(end - begin) * 7.0f, 13.0f};
	}
	void PushClipRect(void*, OverlayVec2 a, OverlayVec2 b, bool intersect) noexcept override {
		calls.push_back(std::format("push {},{} {},{} {}", a.x, a.y, b.x, b.y, intersect));
	}
	void PopClipRect(void*) noexcept override { calls.push_back("pop"); }

	[[nodiscard]] size_t Count(std::string_view prefix) const {
		size_t count = 0;
		for (const auto& call : calls) {
			count += call.starts_with(prefix) ? 1 : 0;
		}
		return count;
	}
	[[nodiscard]] bool Has(std::string_view line) const {
		for (const auto& call : calls) {
			if (call == line) {
				return true;
			}
		}
		return false;
	}
};

// A frame callback body reached through userData.
struct Probe {
	std::function<void(const D2RL::PluginContext*, const D2RL::Overlay::Frame*)> body;
	int                                                                          runs = 0;
	D2RL::Overlay::Frame                                                         last {};
};

void __cdecl ProbeCallback(const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame, void* userData) noexcept {
	auto* probe = static_cast<Probe*>(userData);
	++probe->runs;
	probe->last = *frame;
	if (probe->body) {
		probe->body(context, frame);
	}
}

void __cdecl FaultCallback(const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame, void*) noexcept {
	auto* overlay = static_cast<const D2RL::OverlayService*>(OverlayProvider::Active()->Table());
	D2RL::Overlay::ClipRequest clip {D2RL::Overlay::ClipRequestSize, 0, frame->canvas, {0, 0, 5, 5}};
	overlay->pushClip(context, &clip);
	*static_cast<volatile int*>(nullptr) = 1;
}

struct Rig {
	Host            host;
	FakeGame        game;
	OverlayProvider provider {game};

	Rig() { CHECK(provider.AttachTo(*host.core)); }

	const D2RL::OverlayService* Table() const { return static_cast<const D2RL::OverlayService*>(provider.Table()); }

	void Enable(const FakeOwner& owner) {
		const void* table = nullptr;
		CHECK(host.core->Services().Query(&owner.context, D2RL::ServiceId::Overlay, 1, &table) == D2RL::ServiceQueryResult::Success);
		CHECK(table == provider.Table());
	}

	D2RL::Overlay::CallbackHandle Register(const FakeOwner& owner, D2RL::Overlay::FrameCallback callback, void* userData,
	                                       int32_t priority = 0) {
		D2RL::Overlay::CallbackRegistration registration {D2RL::Overlay::CallbackRegistrationSize, 0,
		                                                  D2RL::Overlay::Phase::AfterGameUi, priority, callback, userData};
		D2RL::Overlay::CallbackHandle handle = 0;
		CHECK(provider.RegisterFrameCallback(&owner.context, &registration, &handle) == Result::Success);
		return handle;
	}

	void Publish(const FakeOwner& owner) { CHECK(host.core->Owners().Publish(owner.key)); }
};

// A loading owner with one probe callback, then published, with frames enabled.
struct ProbeSetup {
	FakeOwner                     owner;
	Probe                         probe;
	D2RL::Overlay::CallbackHandle handle = 0;

	ProbeSetup(Rig& rig, const char* id, int32_t priority = 0) : owner(*rig.host.core, id, false) {
		handle = rig.Register(owner, ProbeCallback, &probe, priority);
		rig.Publish(owner);
		rig.Enable(owner);
	}
};

D2RL::Overlay::LineRequest Line(D2RL::Overlay::CanvasHandle canvas) {
	return {D2RL::Overlay::LineRequestSize, 0, canvas, {1, 2}, {3, 4}, {1, 0, 0, 1}, 2.0f, 0};
}

D2RL::Overlay::RectangleRequest Rectangle(D2RL::Overlay::CanvasHandle canvas) {
	return {D2RL::Overlay::RectangleRequestSize, 0, canvas, {1, 2, 3, 4}, {0, 1, 0, 1}, 0.0f, 1.0f};
}

D2RL::Overlay::FilledRectangleRequest Filled(D2RL::Overlay::CanvasHandle canvas) {
	return {D2RL::Overlay::FilledRectangleRequestSize, 0, canvas, {1, 2, 3, 4}, {0, 0, 1, 1}, 2.0f, 0};
}

D2RL::Overlay::TextRequest Text(D2RL::Overlay::CanvasHandle canvas, const char* text, uint32_t length) {
	return {D2RL::Overlay::TextRequestSize, 0, canvas, {5, 6}, {1, 1, 1, 1}, 0.0f, 0, text, length, 0};
}

D2RL::Overlay::ClipRequest Clip(D2RL::Overlay::CanvasHandle canvas, D2RL::Overlay::Rect rect = {0, 0, 10, 10}) {
	return {D2RL::Overlay::ClipRequestSize, 0, canvas, rect};
}

}

FRONTEND_TEST(overlay_table_layout) {
	Rig        rig;
	const auto table = rig.Table();
	CHECK_EQ(table->serviceSize, 0x58u);
	CHECK_EQ(table->serviceVersion, 1u);
	CHECK(table->registerFrameCallback && table->unregisterFrameCallback && table->getMetrics && table->drawLine &&
	      table->drawRectangle && table->drawFilledRectangle && table->drawText && table->measureText && table->pushClip &&
	      table->popClip);
	CHECK(rig.provider.Id() == D2RL::ServiceId::Overlay);
	CHECK_EQ(rig.provider.Version(), 1u);
	CHECK(OverlayProvider::Active() == &rig.provider);
	FakeOwner   owner(*rig.host.core, "table.plugin");
	const void* other = nullptr;
	CHECK(rig.host.core->Services().Query(&owner.context, D2RL::ServiceId::Overlay, 2, &other) ==
	      D2RL::ServiceQueryResult::UnsupportedVersion);
}

FRONTEND_TEST(overlay_unavailable_without_provider) {
	Rig        rig;
	const auto table = rig.Table();
	rig.provider.Detach();
	CHECK(OverlayProvider::Active() == nullptr);
	FakeOwner              owner(*rig.host.core, "gone.plugin");
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(table->getMetrics(&owner.context, &metrics) == Result::Unavailable);
	CHECK(table->popClip(&owner.context, 1) == Result::Unavailable);
	const void* out = nullptr;
	CHECK(rig.host.core->Services().Query(&owner.context, D2RL::ServiceId::Overlay, 1, &out) ==
	      D2RL::ServiceQueryResult::Unavailable);
}

FRONTEND_TEST(overlay_query_enables_frames) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "query.plugin", false);
	Probe     probe;
	rig.Register(owner, ProbeCallback, &probe);
	rig.Publish(owner);
	CHECK(!rig.provider.Enabled());
	rig.provider.RunFrame();
	CHECK_EQ(probe.runs, 0);
	CHECK(rig.game.calls.empty());
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::NotReady);
	rig.Enable(owner);
	CHECK(rig.provider.Enabled());
	rig.provider.RunFrame();
	CHECK_EQ(probe.runs, 1);
}

FRONTEND_TEST(overlay_register_validation) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "register.plugin", false);
	Probe     probe;
	D2RL::Overlay::CallbackRegistration good {D2RL::Overlay::CallbackRegistrationSize, 0, D2RL::Overlay::Phase::AfterGameUi,
	                                          0, ProbeCallback, &probe};
	D2RL::Overlay::CallbackHandle handle = 99;
	CHECK(rig.provider.RegisterFrameCallback(nullptr, &good, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 99u);
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, nullptr, &handle) == Result::InvalidArgument);
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &good, nullptr) == Result::InvalidArgument);

	auto bad = good;
	bad.structSize = D2RL::Overlay::CallbackRegistrationSize - 1;
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &bad, &handle) == Result::InvalidArgument);
	CHECK_EQ(handle, 0u);
	bad = good;
	bad.flags = 1;
	bad.callback = nullptr;
	handle = 99;
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &bad, &handle) == Result::Unsupported);
	CHECK_EQ(handle, 0u);
	bad = good;
	bad.phase = static_cast<D2RL::Overlay::Phase>(1);
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &bad, &handle) == Result::Unsupported);
	bad = good;
	bad.callback = nullptr;
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &bad, &handle) == Result::InvalidArgument);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {0});

	// Any priority is accepted; handles start at 1.
	bad = good;
	bad.priority = std::numeric_limits<int32_t>::min();
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &bad, &handle) == Result::Success);
	CHECK_EQ(handle, 1u);
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &good, &handle) == Result::Success);
	CHECK_EQ(handle, 2u);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {2});
}

FRONTEND_TEST(overlay_register_after_publish_busy) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "late.plugin");
	Probe     probe;
	D2RL::Overlay::CallbackRegistration registration {D2RL::Overlay::CallbackRegistrationSize, 0,
	                                                  D2RL::Overlay::Phase::AfterGameUi, 0, ProbeCallback, &probe};
	D2RL::Overlay::CallbackHandle handle = 7;
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &registration, &handle) == Result::Busy);
	CHECK_EQ(handle, 0u);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {0});
}

FRONTEND_TEST(overlay_register_inactive_owner) {
	Rig                 rig;
	D2RL::PluginContext stranger {};
	stranger.pluginId = "stranger.plugin";
	Probe probe;
	D2RL::Overlay::CallbackRegistration registration {D2RL::Overlay::CallbackRegistrationSize, 0,
	                                                  D2RL::Overlay::Phase::AfterGameUi, 0, ProbeCallback, &probe};
	D2RL::Overlay::CallbackHandle handle = 7;
	CHECK(rig.provider.RegisterFrameCallback(&stranger, &registration, &handle) == Result::OwnerInactive);
	CHECK_EQ(handle, 0u);
	// A draining owner is not active either.
	FakeOwner owner(*rig.host.core, "drain.plugin", false);
	CHECK(rig.host.core->Owners().Drain(owner.key));
	CHECK(rig.provider.RegisterFrameCallback(&owner.context, &registration, &handle) == Result::OwnerInactive);
}

FRONTEND_TEST(overlay_unregister_validation) {
	Rig       rig;
	FakeOwner a(*rig.host.core, "a.plugin", false);
	FakeOwner b(*rig.host.core, "b.plugin", false);
	Probe     probe;
	const auto handle = rig.Register(a, ProbeCallback, &probe);
	CHECK(rig.provider.UnregisterFrameCallback(nullptr, handle) == Result::InvalidArgument);
	CHECK(rig.provider.UnregisterFrameCallback(&a.context, 0) == Result::InvalidArgument);
	D2RL::PluginContext stranger {};
	CHECK(rig.provider.UnregisterFrameCallback(&stranger, handle) == Result::OwnerInactive);
	CHECK(rig.provider.UnregisterFrameCallback(&a.context, handle + 100) == Result::NotFound);
	CHECK(rig.provider.UnregisterFrameCallback(&b.context, handle) == Result::OwnerMismatch);
	CHECK(rig.provider.UnregisterFrameCallback(&a.context, handle) == Result::Success);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {0});
	CHECK(rig.provider.UnregisterFrameCallback(&a.context, handle) == Result::NotFound);
	// Teardown owners may still unregister.
	const auto again = rig.Register(b, ProbeCallback, &probe);
	CHECK(rig.host.core->Owners().Drain(b.key));
	CHECK(rig.provider.UnregisterFrameCallback(&b.context, again) == Result::Success);
}

FRONTEND_TEST(overlay_unregister_from_callback) {
	Rig        rig;
	ProbeSetup setup(rig, "self.plugin");
	Result     result = Result::Unavailable;
	setup.probe.body  = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame*) {
		result = rig.provider.UnregisterFrameCallback(context, setup.handle);
	};
	rig.provider.RunFrame();
	CHECK(result == Result::Success);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {0});
	rig.provider.RunFrame();
	CHECK_EQ(setup.probe.runs, 1);
}

FRONTEND_TEST(overlay_metrics_not_ready_then_ready) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "metrics.plugin");
	rig.Enable(owner);
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::NotReady);
	// Metrics update even when no callback is registered.
	rig.provider.RunFrame();
	CHECK(rig.game.calls.empty());
	metrics = {D2RL::Overlay::MetricsSize + 8};
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::Success);
	CHECK_EQ(metrics.structSize, D2RL::Overlay::MetricsSize);
	CHECK_EQ(metrics.flags, 0u);
	CHECK_EQ(metrics.frameNumber, uint64_t {1});
	CHECK(metrics.screenWidth == 1920.0f && metrics.screenHeight == 1080.0f);
	CHECK(metrics.deltaTimeSeconds == 0.016f && metrics.defaultTextSize == 16.0f);
	rig.game.inputs.displayWidth = 800.0f;
	rig.provider.RunFrame();
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::Success);
	CHECK_EQ(metrics.frameNumber, uint64_t {2});
	CHECK(metrics.screenWidth == 800.0f);
}

FRONTEND_TEST(overlay_metrics_validation) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "metrics.plugin");
	rig.Enable(owner);
	rig.provider.RunFrame();
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(nullptr, &metrics) == Result::InvalidArgument);
	CHECK(rig.provider.GetMetrics(&owner.context, nullptr) == Result::InvalidArgument);
	metrics = {D2RL::Overlay::MetricsSize - 1};
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::InvalidArgument);
	metrics = {D2RL::Overlay::MetricsSize, 1};
	CHECK(rig.provider.GetMetrics(&owner.context, &metrics) == Result::Unsupported);
	D2RL::PluginContext stranger {};
	metrics = {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(&stranger, &metrics) == Result::OwnerInactive);
}

FRONTEND_TEST(overlay_frame_input_validation) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "inputs.plugin");
	rig.Enable(owner);
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	const auto             skipped = [&](auto change) {
		FakeGame& game = rig.game;
		game.inputs    = {1920.0f, 1080.0f, 0.016f, 16.0f};
		change(game);
		rig.provider.RunFrame();
		return rig.provider.GetMetrics(&owner.context, &metrics) == Result::NotReady;
	};
	CHECK(skipped([](FakeGame& g) { g.inputsAvailable = false; }));
	rig.game.inputsAvailable = true;
	CHECK(skipped([](FakeGame& g) { g.inputs.displayWidth = 0.0f; }));
	CHECK(skipped([](FakeGame& g) { g.inputs.displayHeight = Nan; }));
	CHECK(skipped([](FakeGame& g) { g.inputs.displayWidth = Inf; }));
	CHECK(skipped([](FakeGame& g) { g.inputs.deltaTime = -0.5f; }));
	CHECK(skipped([](FakeGame& g) { g.inputs.deltaTime = Inf; }));
	CHECK(skipped([](FakeGame& g) { g.inputs.fontSize = 0.0f; }));
	CHECK(!skipped([](FakeGame& g) { g.inputs.deltaTime = 0.0f; }));
	CHECK_EQ(metrics.frameNumber, uint64_t {1});
}

FRONTEND_TEST(overlay_priority_order) {
	Rig                      rig;
	FakeOwner                a(*rig.host.core, "a.plugin", false);
	FakeOwner                b(*rig.host.core, "b.plugin", false);
	std::vector<std::string> order;
	Probe                    p1, p2, p3, p4, p5;
	p1.body = [&](auto, auto) { order.push_back("a5"); };
	p2.body = [&](auto, auto) { order.push_back("b10"); };
	p3.body = [&](auto, auto) { order.push_back("a5second"); };
	p4.body = [&](auto, auto) { order.push_back("b-1"); };
	p5.body = [&](auto, auto) { order.push_back("b5"); };
	rig.Register(a, ProbeCallback, &p1, 5);
	rig.Register(b, ProbeCallback, &p2, 10);
	rig.Register(a, ProbeCallback, &p3, 5);
	rig.Register(b, ProbeCallback, &p4, -1);
	rig.Register(b, ProbeCallback, &p5, 5);
	rig.Publish(a);
	rig.Publish(b);
	rig.Enable(a);
	rig.provider.RunFrame();
	CHECK((order == std::vector<std::string> {"b10", "a5", "a5second", "b5", "b-1"}));
	// Each callback gets its own canvas; frame data is shared.
	CHECK(p1.last.canvas != p2.last.canvas);
	CHECK_EQ(p1.last.frameNumber, p2.last.frameNumber);
	CHECK_EQ(p1.last.structSize, D2RL::Overlay::FrameSize);
	CHECK(p1.last.defaultTextSize == 16.0f && p1.last.screenWidth == 1920.0f);
}

FRONTEND_TEST(overlay_staged_until_publish) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "staged.plugin", false);
	Probe     probe;
	rig.Register(owner, ProbeCallback, &probe);
	rig.Enable(owner);
	rig.provider.RunFrame();
	CHECK_EQ(probe.runs, 0);
	CHECK(rig.game.calls.empty());
	rig.Publish(owner);
	rig.provider.RunFrame();
	CHECK_EQ(probe.runs, 1);
}

FRONTEND_TEST(overlay_no_window_without_callbacks) {
	Rig       rig;
	FakeOwner owner(*rig.host.core, "window.plugin");
	rig.Enable(owner);
	rig.provider.RunFrame();
	CHECK(rig.game.calls.empty());

	ProbeSetup setup(rig, "drawer.plugin");
	rig.provider.RunFrame();
	CHECK((rig.game.calls == std::vector<std::string> {"begin 1920 1080", "push 0,0 1920,1080 false", "pop", "end"}));
}

FRONTEND_TEST(overlay_draw_line_validation) {
	Rig                 rig;
	ProbeSetup          setup(rig, "line.plugin");
	D2RL::PluginContext stranger {};
	std::vector<Result> results;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		const auto draw = [&](auto change) {
			auto request = Line(frame->canvas);
			change(request);
			results.push_back(rig.provider.DrawLine(context, &request));
		};
		results.push_back(rig.provider.DrawLine(nullptr, nullptr));
		results.push_back(rig.provider.DrawLine(context, nullptr));
		draw([](auto& r) { r.structSize -= 1; });
		draw([](auto& r) { r.flags = 1; r.thickness = 0.0f; });
		draw([](auto& r) { r.start.x = Nan; });
		draw([](auto& r) { r.end.y = Inf; });
		draw([](auto& r) { r.color.red = 1.5f; });
		draw([](auto& r) { r.color.alpha = -0.1f; });
		draw([](auto& r) { r.color.green = Nan; });
		draw([](auto& r) { r.thickness = 0.0f; });
		draw([](auto& r) { r.thickness = Inf; });
		draw([](auto& r) { r.reserved = 1; });
		draw([](auto& r) { r.canvas = 0; });
		draw([](auto& r) { r.canvas += 1000; });
		draw([](auto& r) { r.color.blue = -0.0f; });
		auto request = Line(frame->canvas);
		results.push_back(rig.provider.DrawLine(&stranger, &request));
	};
	rig.provider.RunFrame();
	const std::vector<Result> expected {
		Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument, Result::Unsupported,
		Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument,
		Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument,
		Result::InvalidArgument, Result::StaleCanvas,     Result::Success,         Result::OwnerInactive};
	CHECK((results == expected));
	CHECK_EQ(rig.game.Count("line"), size_t {1});
	CHECK(rig.game.Has("line true 1,2 3,4 ff0000ff 2"));
}

FRONTEND_TEST(overlay_draw_rectangle_validation) {
	Rig                 rig;
	ProbeSetup          setup(rig, "rect.plugin");
	std::vector<Result> results;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		const auto draw = [&](auto change) {
			auto request = Rectangle(frame->canvas);
			change(request);
			results.push_back(rig.provider.DrawRectangle(context, &request));
		};
		draw([](auto& r) { r.structSize -= 1; });
		draw([](auto& r) { r.flags = 2; });
		draw([](auto& r) { r.rect.left = 5.0f; });
		draw([](auto& r) { r.rect.top = 5.0f; });
		draw([](auto& r) { r.rect.right = Nan; });
		draw([](auto& r) { r.color.red = 2.0f; });
		draw([](auto& r) { r.rounding = -1.0f; });
		draw([](auto& r) { r.rounding = Inf; });
		draw([](auto& r) { r.thickness = -1.0f; });
		draw([](auto& r) { r.rect = {3, 4, 3, 4}; r.rounding = -0.0f; });
		draw([](auto& r) { r.rounding = 3.0f; r.thickness = 1.5f; });
	};
	rig.provider.RunFrame();
	const std::vector<Result> expected {Result::InvalidArgument, Result::Unsupported,     Result::InvalidArgument,
	                                    Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument,
	                                    Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument,
	                                    Result::Success,         Result::Success};
	CHECK((results == expected));
	CHECK(rig.game.Has("rect 3,4 3,4 ff00ff00 -0 1"));
	CHECK(rig.game.Has("rect 1,2 3,4 ff00ff00 3 1.5"));
}

FRONTEND_TEST(overlay_draw_filled_rectangle_validation) {
	Rig                 rig;
	ProbeSetup          setup(rig, "fill.plugin");
	std::vector<Result> results;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		const auto draw = [&](auto change) {
			auto request = Filled(frame->canvas);
			change(request);
			results.push_back(rig.provider.DrawFilledRectangle(context, &request));
		};
		draw([](auto& r) { r.structSize -= 1; });
		draw([](auto& r) { r.flags = 1; });
		draw([](auto& r) { r.rect.left = 9.0f; });
		draw([](auto& r) { r.color.alpha = 1.01f; });
		draw([](auto& r) { r.rounding = -0.5f; });
		draw([](auto& r) { r.reserved = 3; });
		draw([](auto& r) { r.canvas = 0; });
		draw([](auto&) {});
	};
	rig.provider.RunFrame();
	const std::vector<Result> expected {Result::InvalidArgument, Result::Unsupported,     Result::InvalidArgument,
	                                    Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument,
	                                    Result::InvalidArgument, Result::Success};
	CHECK((results == expected));
	CHECK(rig.game.Has("fill 1,2 3,4 ffff0000 2"));
}

FRONTEND_TEST(overlay_draw_text_validation) {
	Rig                 rig;
	ProbeSetup          setup(rig, "text.plugin");
	D2RL::PluginContext stranger {};
	const std::string   big(D2RL::Overlay::MaxTextBytes + 1, 'x');
	std::vector<Result> results;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		const auto draw = [&](auto change, const D2RL::PluginContext* who = nullptr) {
			auto request = Text(frame->canvas, "hello", 5);
			change(request);
			results.push_back(rig.provider.DrawTextCommand(who != nullptr ? who : context, &request));
		};
		draw([](auto& r) { r.structSize -= 1; });
		draw([](auto& r) { r.flags = 1; });
		draw([](auto& r) { r.position.x = Nan; });
		draw([](auto& r) { r.color.red = -1.0f; });
		draw([](auto& r) { r.reserved = 1; });
		draw([](auto& r) { r.reserved2 = 1; });
		draw([](auto& r) { r.text = nullptr; });
		draw([&](auto& r) { r.text = big.data(); r.textLength = static_cast<uint32_t>(big.size()); }, &stranger);
		draw([](auto& r) { r.textSize = 600.0f; }, &stranger);
		draw([](auto& r) { r.textSize = 600.0f; r.canvas += 50; });
		draw([](auto& r) { r.textSize = 512.5f; });
		draw([](auto& r) { r.textSize = -1.0f; });
		draw([](auto& r) { r.textSize = Nan; });
		draw([](auto& r) { r.text = nullptr; r.textLength = 0; });
		draw([&](auto& r) { r.text = big.data(); r.textLength = D2RL::Overlay::MaxTextBytes; });
		draw([](auto& r) { r.textSize = 20.0f; });
		draw([](auto& r) { r.textSize = 512.0f; });
	};
	rig.provider.RunFrame();
	const std::vector<Result> expected {
		Result::InvalidArgument, Result::Unsupported,     Result::InvalidArgument, Result::InvalidArgument,
		Result::InvalidArgument, Result::InvalidArgument, Result::InvalidArgument, Result::LimitExceeded,
		Result::OwnerInactive,   Result::StaleCanvas,     Result::InvalidArgument, Result::InvalidArgument,
		Result::InvalidArgument, Result::Success,         Result::Success,         Result::Success,
		Result::Success};
	CHECK((results == expected));
	// Empty text draws nothing; textSize 0 uses the frame default.
	CHECK_EQ(rig.game.Count("text"), size_t {3});
	CHECK(rig.game.Has("text 16 5,6 ffffffff 4096"));
	CHECK(rig.game.Has("text 20 5,6 ffffffff 5"));
	CHECK(rig.game.Has("text 512 5,6 ffffffff 5"));
}

FRONTEND_TEST(overlay_measure_text) {
	Rig                         rig;
	ProbeSetup                  setup(rig, "measure.plugin");
	const std::string           big(D2RL::Overlay::MaxTextBytes + 1, 'x');
	std::vector<Result>         results;
	D2RL::Overlay::TextMetrics  measured {};
	D2RL::Overlay::CanvasHandle saved = 0;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		saved             = frame->canvas;
		const auto measure = [&](auto change, D2RL::Overlay::TextMetrics metrics = {D2RL::Overlay::TextMetricsSize}) {
			D2RL::Overlay::MeasureTextRequest request {D2RL::Overlay::MeasureTextRequestSize, 0, frame->canvas, 0.0f, 0, "abcd", 4, 0};
			change(request);
			results.push_back(rig.provider.MeasureText(context, &request, &metrics));
			measured = metrics;
		};
		D2RL::Overlay::MeasureTextRequest plain {D2RL::Overlay::MeasureTextRequestSize, 0, frame->canvas, 0.0f, 0, "abcd", 4, 0};
		results.push_back(rig.provider.MeasureText(context, &plain, nullptr));
		measure([](auto&) {}, {D2RL::Overlay::TextMetricsSize - 1});
		measure([](auto& r) { r.flags = 9; }, {D2RL::Overlay::TextMetricsSize, 1});
		D2RL::Overlay::TextMetrics metrics {D2RL::Overlay::TextMetricsSize};
		results.push_back(rig.provider.MeasureText(context, nullptr, &metrics));
		measure([](auto& r) { r.structSize -= 1; });
		measure([](auto& r) { r.flags = 1; });
		measure([](auto& r) { r.reserved = 1; });
		measure([](auto& r) { r.reserved2 = 1; });
		measure([](auto& r) { r.text = nullptr; });
		measure([&](auto& r) { r.text = big.data(); r.textLength = static_cast<uint32_t>(big.size()); });
		measure([](auto& r) { r.textSize = 513.0f; });
		measure([](auto& r) { r.textSize = 32.0f; });
		CHECK(measured.width == 56.0f && measured.height == 26.0f);
		measure([](auto&) {}, {D2RL::Overlay::TextMetricsSize + 4});
		CHECK_EQ(measured.structSize, D2RL::Overlay::TextMetricsSize);
		CHECK(measured.width == 28.0f && measured.height == 13.0f);
	};
	rig.provider.RunFrame();
	const std::vector<Result> expected {
		Result::InvalidArgument, Result::InvalidArgument, Result::Unsupported,     Result::InvalidArgument,
		Result::InvalidArgument, Result::Unsupported,     Result::InvalidArgument, Result::InvalidArgument,
		Result::InvalidArgument, Result::LimitExceeded,   Result::InvalidArgument, Result::Success,
		Result::Success};
	CHECK((results == expected));
	D2RL::Overlay::MeasureTextRequest late {D2RL::Overlay::MeasureTextRequestSize, 0, saved, 0.0f, 0, "abcd", 4, 0};
	D2RL::Overlay::TextMetrics        metrics {D2RL::Overlay::TextMetricsSize};
	CHECK(rig.provider.MeasureText(&setup.owner.context, &late, &metrics) == Result::StaleCanvas);
}

FRONTEND_TEST(overlay_clip_stack) {
	Rig                 rig;
	ProbeSetup          setup(rig, "clip.plugin");
	std::vector<Result> results;
	int                 frames = 0;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		++frames;
		results.push_back(rig.provider.PopClip(context, frame->canvas));
		if (frames > 1) {
			return;
		}
		auto bad = Clip(frame->canvas, {5, 0, 1, 1});
		results.push_back(rig.provider.PushClip(context, &bad));
		bad = Clip(frame->canvas);
		bad.flags = 1;
		results.push_back(rig.provider.PushClip(context, &bad));
		bad = Clip(frame->canvas);
		bad.structSize -= 1;
		results.push_back(rig.provider.PushClip(context, &bad));
		results.push_back(rig.provider.PopClip(context, 0));
		const auto clip = Clip(frame->canvas);
		for (int i = 0; i < 64; ++i) {
			CHECK(rig.provider.PushClip(context, &clip) == Result::Success);
		}
		results.push_back(rig.provider.PushClip(context, &clip));
		results.push_back(rig.provider.PopClip(context, frame->canvas));
	};
	rig.provider.RunFrame();
	CHECK((results == std::vector<Result> {Result::InvalidArgument, Result::InvalidArgument, Result::Unsupported,
	                                       Result::InvalidArgument, Result::InvalidArgument, Result::LimitExceeded,
	                                       Result::Success}));
	CHECK(rig.game.Has("push 0,0 10,10 true"));
	// 1 explicit pop, 63 restored after the callback, 1 for the window clip.
	CHECK_EQ(rig.game.Count("push"), size_t {65});
	CHECK_EQ(rig.game.Count("pop"), size_t {65});
	CHECK(rig.game.calls[rig.game.calls.size() - 2] == "pop" && rig.game.calls.back() == "end");
	// The next frame starts with an empty clip stack.
	rig.provider.RunFrame();
	CHECK(results.back() == Result::InvalidArgument);
}

FRONTEND_TEST(overlay_canvas_stale_after_callback) {
	Rig                         rig;
	ProbeSetup                  setup(rig, "stale.plugin");
	std::vector<D2RL::Overlay::CanvasHandle> canvases;
	setup.probe.body = [&](auto, const D2RL::Overlay::Frame* frame) { canvases.push_back(frame->canvas); };
	rig.provider.RunFrame();
	rig.provider.RunFrame();
	CHECK_EQ(canvases.size(), size_t {2});
	CHECK(canvases[0] != 0 && canvases[0] != canvases[1]);
	const auto line = Line(canvases[1]);
	CHECK(rig.provider.DrawLine(&setup.owner.context, &line) == Result::StaleCanvas);
	CHECK(rig.provider.PopClip(&setup.owner.context, canvases[1]) == Result::StaleCanvas);
	const auto clip = Clip(canvases[1]);
	CHECK(rig.provider.PushClip(&setup.owner.context, &clip) == Result::StaleCanvas);
	CHECK(rig.provider.PopClip(&setup.owner.context, 0) == Result::InvalidArgument);
	CHECK_EQ(rig.game.Count("line"), size_t {0});
}

FRONTEND_TEST(overlay_canvas_wrong_thread) {
	Rig        rig;
	ProbeSetup setup(rig, "thread.plugin");
	Result     line = Result::Success, pop = Result::Success, own = Result::Unavailable;
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		std::thread worker([&] {
			const auto request = Line(frame->canvas);
			line               = rig.provider.DrawLine(context, &request);
			pop                = rig.provider.PopClip(context, frame->canvas);
		});
		worker.join();
		const auto request = Line(frame->canvas);
		own                = rig.provider.DrawLine(context, &request);
	};
	rig.provider.RunFrame();
	CHECK(line == Result::WrongThread);
	CHECK(pop == Result::WrongThread);
	CHECK(own == Result::Success);
	CHECK_EQ(rig.game.Count("line"), size_t {1});
}

FRONTEND_TEST(overlay_canvas_owner_mismatch) {
	Rig        rig;
	ProbeSetup a(rig, "a.plugin", 1);
	FakeOwner  b(*rig.host.core, "b.plugin");
	Result     result = Result::Success;
	a.probe.body      = [&](auto, const D2RL::Overlay::Frame* frame) {
		const auto request = Line(frame->canvas);
		result             = rig.provider.DrawLine(&b.context, &request);
	};
	rig.provider.RunFrame();
	CHECK(result == Result::OwnerMismatch);
}

FRONTEND_TEST(overlay_null_draw_list) {
	Rig        rig;
	ProbeSetup setup(rig, "nolist.plugin");
	rig.game.windowOpens = false;
	rig.provider.RunFrame();
	// Without a draw list no callback runs, and the window is still ended.
	CHECK_EQ(setup.probe.runs, 0);
	CHECK((rig.game.calls == std::vector<std::string> {"begin 1920 1080", "end"}));
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(&setup.owner.context, &metrics) == Result::Success);
}

FRONTEND_TEST(overlay_color_packing) {
	Rig        rig;
	ProbeSetup setup(rig, "color.plugin");
	setup.probe.body = [&](const D2RL::PluginContext* context, const D2RL::Overlay::Frame* frame) {
		auto request  = Line(frame->canvas);
		request.color = {1.0f, 0.5f, 0.0f, 0.25f};
		CHECK(rig.provider.DrawLine(context, &request) == Result::Success);
		request.color = {0.0f, 0.0f, 1.0f, 0.0f};
		CHECK(rig.provider.DrawLine(context, &request) == Result::Success);
	};
	rig.provider.RunFrame();
	CHECK(rig.game.Has("line true 1,2 3,4 400080ff 2"));
	CHECK(rig.game.Has("line true 1,2 3,4 00ff0000 2"));
}

FRONTEND_TEST(overlay_quiesce_stops_callbacks) {
	Rig        rig;
	ProbeSetup setup(rig, "quiet.plugin");
	rig.provider.RunFrame();
	CHECK_EQ(setup.probe.runs, 1);
	CHECK(rig.host.core->Owners().QuiescePublished(setup.owner.key));
	rig.provider.RunFrame();
	CHECK_EQ(setup.probe.runs, 1);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {1});
	D2RL::Overlay::Metrics metrics {D2RL::Overlay::MetricsSize};
	CHECK(rig.provider.GetMetrics(&setup.owner.context, &metrics) == Result::OwnerInactive);
	CHECK(rig.provider.UnregisterFrameCallback(&setup.owner.context, setup.handle) == Result::Success);
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {0});
}

FRONTEND_TEST(overlay_finalize_erases) {
	Rig        rig;
	ProbeSetup a(rig, "a.plugin");
	ProbeSetup b(rig, "b.plugin");
	CHECK(rig.host.core->Owners().Drain(a.owner.key));
	rig.provider.RunFrame();
	CHECK_EQ(a.probe.runs, 0);
	CHECK_EQ(b.probe.runs, 1);
	CHECK(rig.host.core->Owners().Finalize(a.owner.key));
	CHECK_EQ(rig.provider.RegistrationCount(), size_t {1});
	rig.provider.RunFrame();
	CHECK_EQ(b.probe.runs, 2);
}

FRONTEND_TEST(overlay_callback_fault) {
	Rig       rig;
	FakeOwner bad(*rig.host.core, "fault.plugin", false);
	rig.Register(bad, FaultCallback, nullptr, 10);
	rig.Publish(bad);
	ProbeSetup after(rig, "after.plugin");
	rig.provider.RunFrame();
	CHECK(rig.host.log.Contains("Plugin 'fault.plugin' overlay callback raised a structured exception."));
	CHECK(rig.host.log.Contains("An overlay callback raised a structured exception."));
	// The faulting callback's clip is restored and later callbacks still run.
	CHECK_EQ(after.probe.runs, 1);
	CHECK_EQ(rig.game.Count("push"), rig.game.Count("pop"));
	const auto line = Line(after.probe.last.canvas);
	CHECK(rig.provider.DrawLine(&after.owner.context, &line) == Result::StaleCanvas);
}

FRONTEND_TEST(overlay_fixture_draw_and_unload) {
	Game game(FIXTURE_WORK_DIR, "overlay_fixture_draw");
	game.Put(FIXTURE_DLL_overlay_draw, D2RL::LoadScope::Mod, L"overlay_draw.dll");
	Host            host;
	FakeGame        fake;
	OverlayProvider provider(fake);
	CHECK(provider.AttachTo(*host.core));
	host.core->LoadStartupPlugins(game.settings);
	CHECK(openloader::test::HasRecord("query:overlay.draw:0"));
	CHECK(openloader::test::HasRecord("register:overlay.draw:0:1"));
	const auto  plugins = host.core->LoadedPlugins();
	const auto  loaded  = FindLoaded(plugins, "overlay.draw");
	CHECK(loaded.has_value());
	CHECK(host.core->Owners().Find(loaded->context)->state == OwnerState::Published);
	CHECK(provider.Enabled());

	provider.RunFrame();
	CHECK(openloader::test::HasRecord("frame:overlay.draw:1:0:0:0:1"));
	CHECK(fake.Has("line true 1,2 3,4 ff0000ff 1"));
	CHECK(fake.Has("text 16 5,6 ffffffff 5"));
	CHECK(fake.Has("push 0,0 10,10 true"));
	CHECK_EQ(fake.Count("pop"), size_t {2});

	host.core->UnloadLoadedPlugins();
	CHECK(openloader::test::HasRecord("unload:overlay.draw"));
	CHECK_EQ(provider.RegistrationCount(), size_t {0});
	openloader::test::ClearRecords();
	fake.calls.clear();
	provider.RunFrame();
	CHECK(openloader::test::FindRecord("frame:") < 0);
	CHECK(fake.calls.empty());
}

FRONTEND_TEST(overlay_fixture_fault) {
	Game game(FIXTURE_WORK_DIR, "overlay_fixture_fault");
	game.Put(FIXTURE_DLL_overlay_fault, D2RL::LoadScope::Mod, L"overlay_fault.dll");
	Host            host;
	FakeGame        fake;
	OverlayProvider provider(fake);
	CHECK(provider.AttachTo(*host.core));
	host.core->LoadStartupPlugins(game.settings);
	const auto  plugins = host.core->LoadedPlugins();
	const auto  loaded  = FindLoaded(plugins, "overlay.fault");
	CHECK(loaded.has_value());
	const D2RL::PluginContext* context = loaded->context;

	provider.RunFrame();
	CHECK(openloader::test::HasRecord("fault:overlay.fault"));
	CHECK(host.log.Contains("Plugin 'overlay.fault' overlay callback raised a structured exception."));
	CHECK(host.log.Contains("Plugin 'overlay.fault' faulted in An overlay callback raised a structured exception."));
	CHECK(host.core->Owners().Find(context)->state == OwnerState::Quiesced);

	openloader::test::ClearRecords();
	provider.RunFrame();
	CHECK(openloader::test::FindRecord("fault:") < 0);
	host.core->UnloadLoadedPlugins();
	CHECK_EQ(provider.RegistrationCount(), size_t {0});
}
