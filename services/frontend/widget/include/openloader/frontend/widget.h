#pragma once

#include <openloader/frontend/common.h>

#include <D2RLPlugin/widgets.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::frontend {

// An opaque native widget pointer owned by the game.
using NativeWidget = void*;

// Game-side access used by the Widget service. A host supplies the
// implementation; tests use a fake widget tree.
class WidgetGame {
public:
	virtual ~WidgetGame() = default;

	// True on the captured UI thread. False before the UI thread is known
	// (a zero thread id means "not captured").
	[[nodiscard]] virtual bool IsUiThread() const noexcept = 0;
	// Top-level panel lookup under the root UI widget. Null when the root is
	// absent or no panel has the name.
	[[nodiscard]] virtual NativeWidget FindPanel(const char* name) noexcept = 0;
	// Child lookup by name below a widget. Null when not found.
	[[nodiscard]] virtual NativeWidget FindChild(NativeWidget parent, const char* name) noexcept = 0;
	// Widget rectangle, local to the parent.
	[[nodiscard]] virtual D2RL::Widgets::Rect GetRect(NativeWidget widget) noexcept = 0;
	// Calls the native setter. False when the widget has no vtable or the
	// setter slot is empty (the service then answers Unavailable).
	virtual bool SetVisible(NativeWidget widget, bool visible) noexcept = 0;
	virtual bool SetEnabled(NativeWidget widget, bool enabled) noexcept = 0;
	// True when the widget's runtime type is InputTextBoxWidget or derived.
	// False when the type descriptor is unavailable.
	[[nodiscard]] virtual bool IsInputTextBox(NativeWidget widget) noexcept = 0;
	// The input text buffer ({data, size}). Data may be
	// null only when size is zero.
	virtual void ReadInputText(NativeWidget widget, const char** data, size_t* size) noexcept = 0;
	// Builds a native panel message from target, command and optional text
	// and broadcasts it through the root UI.
	virtual void BroadcastUiMessage(const char* target, const char* command, const char* text) noexcept = 0;
};

// WidgetService (id 12, v1).
class WidgetProvider final : public ProviderBase {
public:
	// Per-owner handle limit.
	static constexpr size_t MaxHandlesPerOwner = 0x100;
	// Child paths stored in a handle hold at most this many names below the
	// panel; a parent already at this depth is rejected.
	static constexpr size_t MaxChildDepth = 32;
	// Names are 1..127 bytes; text is at most 4095 bytes.
	static constexpr size_t MaxNameSize = 0x80;
	static constexpr size_t MaxTextSize = 0x1000;
	// Input text longer than this is refused with Unavailable.
	static constexpr size_t MaxInputTextSize = 0x100000;

	// Offered each dispatched action before the native broadcast. Returning
	// true consumes the message. A host can route plugin panel messages here
	// (Panel service).
	using UiMessageInterceptor = std::function<bool(const char* target, const char* command, const char* text)>;

	explicit WidgetProvider(WidgetGame& game) noexcept;
	~WidgetProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Widget; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::WidgetService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	// Handles are erased from both the quiesce and the finalize paths.
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	void SetUiMessageInterceptor(UiMessageInterceptor interceptor);

	[[nodiscard]] size_t HandleCount() const;
	[[nodiscard]] size_t HandleCount(const core::OwnerKey& owner) const;

	// Service entry points (the static table forwards here).
	D2RL::Widgets::Result FindPanel(const D2RL::PluginContext* context, const char* name, D2RL::Widgets::WidgetHandle* handle) noexcept;
	D2RL::Widgets::Result FindWidget(const D2RL::PluginContext* context, D2RL::Widgets::WidgetHandle parent, const char* name,
	                                 D2RL::Widgets::WidgetHandle* handle) noexcept;
	D2RL::Widgets::Result GetWidgetRect(const D2RL::PluginContext* context, D2RL::Widgets::WidgetHandle handle,
	                                    D2RL::Widgets::Rect* rect) noexcept;
	D2RL::Widgets::Result SetWidgetFlag(const D2RL::PluginContext* context, D2RL::Widgets::WidgetHandle handle, bool value,
	                                    bool visibility) noexcept;
	D2RL::Widgets::Result DispatchUiAction(const D2RL::PluginContext* context, const D2RL::Widgets::UiAction* action) noexcept;
	D2RL::Widgets::Result GetInputText(const D2RL::PluginContext* context, D2RL::Widgets::WidgetHandle handle, char* output,
	                                   uint32_t outputSize, uint32_t* requiredSize) noexcept;

protected:
	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

private:
	struct PathEntry {
		core::OwnerKey           owner;
		uint64_t                 handle = 0;
		std::string              panel;
		std::vector<std::string> children;
	};

	D2RL::Widgets::Result StorePath(const core::OwnerKey& owner, std::string panel, std::vector<std::string> children,
	                                D2RL::Widgets::WidgetHandle* handle);
	D2RL::Widgets::Result LookupPath(const core::OwnerKey& owner, uint64_t handle, PathEntry& entry) const;
	NativeWidget ResolvePath(const PathEntry& entry) noexcept;
	D2RL::Widgets::Result ResolveHandle(const D2RL::PluginContext* context, uint64_t handle, core::OwnerUse& use,
	                                    NativeWidget& widget) noexcept;
	void EraseOwner(const core::OwnerKey& owner) noexcept;

	WidgetGame&            game_;
	mutable std::mutex     mutex_;
	std::vector<PathEntry> entries_;
	uint64_t               nextHandle_ = 0;
	UiMessageInterceptor   interceptor_;
};

}
