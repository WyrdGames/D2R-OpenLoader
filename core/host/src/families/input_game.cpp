#include "ui_family.h"

#include <openloader/core/core.h>
#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/frontend/input.h>

#include <filesystem>
#include <string>

namespace openloader::core {

namespace {

constexpr const char* KeyStateSymbol = "core.fn.get_async_key_state";
constexpr uint32_t    KeyHeldBit     = 0x8000;

using KeyStateFn = uint32_t (*)(uint32_t virtualKey);

// <OpenLoader.toml directory>/config, or the plugin directory's parent when there is no OpenLoader.toml; empty when neither is known.
std::filesystem::path BindingsPath(const internal::AttachSnapshot& attach) {
	const std::string_view anchor = attach.configPath.empty() ? attach.pluginDir : attach.configPath;
	if (anchor.empty()) {
		return {};
	}
	return std::filesystem::path(Widen(anchor)).parent_path() / L"config" / L"input-bindings.toml";
}

class HostInputGame final : public frontend::InputGame {
public:
	HostInputGame(KeyStateFn keyState, std::filesystem::path bindings) noexcept
		: keyState_(keyState), bindings_(std::move(bindings)) {}

	[[nodiscard]] bool IsKeyDown(uint32_t virtualKey) noexcept override { return (keyState_(virtualKey) & KeyHeldBit) != 0; }
	[[nodiscard]] std::filesystem::path BindingsFile() const override { return bindings_; }

private:
	KeyStateFn            keyState_;
	std::filesystem::path bindings_;
};

// A key press is consumed only when an action handled it; releases never are.
class KeySink final : public internal::GameEventSink {
public:
	explicit KeySink(frontend::InputProvider& provider) noexcept : provider_(provider) {}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (down) {
			return provider_.DispatchKeyDown(virtualKey);
		}
		provider_.DispatchKeyUp(virtualKey);
		return false;
	}

	uint32_t onKeybindEnumActions(ol_keybind_action_visitor_fn visitor, void* visitorUserData) noexcept override {
		return provider_.EnumControlsActions(visitor, visitorUserData);
	}

	bool onKeybindAssign(int32_t actionId, int32_t slot, uint32_t encodedKey, const char** errOut) noexcept override {
		return provider_.AssignControlsBinding(actionId, slot, encodedKey, errOut);
	}

	bool onKeybindClear(int32_t actionId, int32_t slot) noexcept override {
		return provider_.ClearControlsBinding(actionId, slot);
	}

	const char* onKeybindActionName(int32_t actionId) noexcept override {
		return provider_.GetControlsActionName(actionId);
	}

	const char* onKeybindKeyText(int32_t actionId, int32_t slot) noexcept override {
		return provider_.GetControlsKeyText(actionId, slot);
	}

	bool onKeybindIsBound(int32_t actionId, int32_t slot) noexcept override {
		return provider_.IsControlsBound(actionId, slot);
	}

	void onKeybindPanelEvent(uint32_t eventKind, uint32_t arg) noexcept override {
		provider_.HandleControlsPanelEvent(eventKind, arg);
	}

private:
	frontend::InputProvider& provider_;
};

class InputFamily final : public ServiceFamily {
public:
	InputFamily(ServiceFamilyContext& context, KeyStateFn keyState)
		: core_(context.core), tables_(context.tables), events_(*context.events),
		  game_(keyState, BindingsPath(context.host.attach())), provider_(game_), sink_(provider_) {}

	~InputFamily() override {
		events_.Unsubscribe(sink_);
		tables_.Disable(D2RL::ServiceId::Input);
	}

	// Registers the provider, enables id 7, then starts listening for keys; nothing stays registered on failure.
	[[nodiscard]] bool Start() {
		if (!provider_.AttachTo(core_)) {
			return false;
		}
		if (!tables_.Enable(provider_) || !events_.Subscribe(sink_)) {
			tables_.Disable(D2RL::ServiceId::Input);
			provider_.Detach();
			return false;
		}
		return true;
	}

private:
	Core&                    core_;
	ServiceTables&           tables_;
	CoreEventHub&            events_;
	HostInputGame            game_;
	frontend::InputProvider  provider_;
	KeySink                  sink_;
};

}

std::unique_ptr<ServiceFamily> CreateInputFamily(ServiceFamilyContext& context) {
	if (context.events == nullptr) {
		context.log.Write(LogLevel::Warn, "Input service unavailable: the host supplies no game events.");
		return nullptr;
	}
	const auto keyState = context.symbols != nullptr ? context.symbols->Fn<KeyStateFn>(KeyStateSymbol) : nullptr;
	if (keyState == nullptr) {
		context.log.Write(LogLevel::Warn, std::string("Input service unavailable: the game symbol ") + KeyStateSymbol + " is not bound.");
		return nullptr;
	}
	auto family = std::make_unique<InputFamily>(context, keyState);
	if (!family->Start()) {
		context.log.Write(LogLevel::Warn, "Input service unavailable: the provider could not be registered.");
		return nullptr;
	}
	return family;
}

}
