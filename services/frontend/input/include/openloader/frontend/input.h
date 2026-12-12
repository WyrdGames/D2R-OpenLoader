#pragma once

// Input service (id 7, version 1). Game access goes through InputGame;
// tests use a fake.

#include <openloader/frontend/common.h>

#include <D2RLPlugin/input.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::frontend {

class InputGame {
public:
	virtual ~InputGame() = default;
	// Game key-state query. The dispatcher asks
	// for VK_SHIFT, VK_CONTROL and VK_MENU to build the modifier mask.
	[[nodiscard]] virtual bool IsKeyDown(uint32_t virtualKey) noexcept = 0;
	// <root>\d2rloader\config\input-bindings.toml, or empty when the root is
	// unknown (nothing is read or written then).
	[[nodiscard]] virtual std::filesystem::path BindingsFile() const = 0;
};

// Binding validity check.
[[nodiscard]] bool IsValidInputBinding(const D2RL::Input::Binding& binding) noexcept;

class InputProvider final : public ProviderBase {
public:
	using Result = D2RL::Input::Result;

	struct ActionInfo {
		core::OwnerKey         owner;
		std::string            pluginId;
		std::string            logicalId;
		std::string            displayName;
		std::string            category;
		D2RL::Input::Binding   defaultPrimary {};
		D2RL::Input::Binding   defaultSecondary {};
		D2RL::Input::Binding   primary {};
		D2RL::Input::Binding   secondary {};
		D2RL::Input::Binding   customPrimary {};
		D2RL::Input::Binding   customSecondary {};
		bool                   hasCustomDefaults = false;
		uint8_t                state             = 0; // 0 staged, 1 active, 2 closing
		bool                   primaryPressed    = false;
		bool                   secondaryPressed  = false;
	};

	explicit InputProvider(InputGame& game) noexcept;
	~InputProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Input; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::InputService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// PublishOwnerInputListeners, QuiesceOwnerInputListeners
	// FinalizeOwnerInputListeners.
	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	// Service entries behind the table thunks.
	Result RegisterAction(const D2RL::PluginContext* context, const D2RL::Input::ActionRegistration* registration,
	                      D2RL::Input::ActionHandle* action) noexcept;
	Result UnregisterAction(const D2RL::PluginContext* context, D2RL::Input::ActionHandle action) noexcept;
	Result GetBinding(const D2RL::PluginContext* context, D2RL::Input::ActionHandle action,
	                  D2RL::Input::BindingSlot slot, D2RL::Input::Binding* binding) noexcept;

	// Plugin key-press dispatch. True when a callback
	// handled the key, which consumes the game event.
	bool DispatchKeyDown(uint32_t key) noexcept;
	// Plugin key-release dispatch.
	void DispatchKeyUp(uint32_t key) noexcept;
	void SetKeybindCaptureActive(bool active) noexcept;

	uint32_t EnumControlsActions(
		void (*visitor)(int32_t actionId, const char* category, const char* displayName, void* userData),
		void* userData) noexcept;
	bool AssignControlsBinding(int32_t actionId, int32_t slot, uint32_t encodedKey, const char** errOut) noexcept;
	bool ClearControlsBinding(int32_t actionId, int32_t slot) noexcept;
	[[nodiscard]] const char* GetControlsActionName(int32_t actionId) noexcept;
	[[nodiscard]] const char* GetControlsKeyText(int32_t actionId, int32_t slot) noexcept;
	[[nodiscard]] bool IsControlsBound(int32_t actionId, int32_t slot) noexcept;
	void HandleControlsPanelEvent(uint32_t eventKind, uint32_t arg) noexcept;

	// Stands in for the Controls-menu rebind path: sets an active action's
	// current binding. False for unknown handles, closed actions or invalid
	// bindings.
	bool SetBinding(D2RL::Input::ActionHandle action, D2RL::Input::BindingSlot slot,
	                const D2RL::Input::Binding& binding) noexcept;
	// Writes input-bindings.toml: current bindings of active
	// actions are folded into the saved entries, then the file is replaced.
	bool SaveBindings() noexcept;

	[[nodiscard]] std::optional<ActionInfo> FindAction(D2RL::Input::ActionHandle action) const;
	[[nodiscard]] size_t ActionCount(const core::OwnerKey& owner) const;
	[[nodiscard]] size_t ActionCount() const;

	[[nodiscard]] static InputProvider* Instance() noexcept;

private:
	struct SavedEntry {
		std::string          name; // <pluginId>/<logicalId>
		D2RL::Input::Binding primary {};
		D2RL::Input::Binding secondary {};
		D2RL::Input::Binding customPrimary {};
		D2RL::Input::Binding customSecondary {};
		bool                 hasCustomDefaults = false;
	};
	struct Record;
	using RecordPtr = std::shared_ptr<Record>;

	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

	void LoadSavedLocked();
	[[nodiscard]] const SavedEntry* FindSavedLocked(std::string_view name) const;
	[[nodiscard]] RecordPtr FindRecordLocked(D2RL::Input::ActionHandle action) const;
	[[nodiscard]] RecordPtr FindControlsRecordLocked(int32_t actionId) const;
	void WaitForCallbacksLocked(std::unique_lock<std::mutex>& lock, const RecordPtr& record);
	// Holds a published owner use across the callback.
	D2RL::Input::ActionResult Invoke(const RecordPtr& record, bool secondary, D2RL::Input::ActionEventKind kind) noexcept;
	void FinishInvoke(const RecordPtr& record) noexcept;

	InputGame&               game_;
	HandleCounter            handles_;
	mutable std::mutex       mutex_;
	std::condition_variable  idle_;
	std::vector<RecordPtr>                 records_;
	std::vector<D2RL::Input::ActionHandle> controlsSnapshot_;
	uint64_t                               nextOrder_ = 0;
	std::vector<SavedEntry>                saved_;
	bool                                   savedLoaded_ = false;
	std::atomic<bool>                      keybindCaptureActive_ {false};
};

}
