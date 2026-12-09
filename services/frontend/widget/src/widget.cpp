#include <openloader/frontend/widget.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <optional>

namespace openloader::frontend {

namespace {

using D2RL::Widgets::Rect;
using D2RL::Widgets::Result;
using D2RL::Widgets::UiAction;
using D2RL::Widgets::WidgetHandle;

std::atomic<WidgetProvider*> g_widget {nullptr};

// A name is 1..127 bytes.
std::optional<std::string> CopyName(const char* name) {
	if (name == nullptr) {
		return std::nullopt;
	}
	const size_t size = strnlen(name, WidgetProvider::MaxNameSize);
	if (size == 0 || size == WidgetProvider::MaxNameSize) {
		return std::nullopt;
	}
	return std::string(name, size);
}

// AcquirePluginOwnerUse with the active policy, then the reference
// widget check that the owner is published.
bool IsPublished(const core::OwnerUse& use) noexcept {
	return use && use.Snapshot().state == core::OwnerState::Published;
}

// Each table slot forwards to its implementation.
Result __cdecl TableFindPanel(const D2RL::PluginContext* context, const char* name, WidgetHandle* handle) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->FindPanel(context, name, handle) : Result::Unavailable;
}

Result __cdecl TableFindWidget(const D2RL::PluginContext* context, WidgetHandle parent, const char* name,
                               WidgetHandle* handle) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->FindWidget(context, parent, name, handle) : Result::Unavailable;
}

Result __cdecl TableGetWidgetRect(const D2RL::PluginContext* context, WidgetHandle handle, Rect* rect) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->GetWidgetRect(context, handle, rect) : Result::Unavailable;
}

Result __cdecl TableSetWidgetVisible(const D2RL::PluginContext* context, WidgetHandle handle, bool visible) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->SetWidgetFlag(context, handle, visible, true) : Result::Unavailable;
}

Result __cdecl TableSetWidgetEnabled(const D2RL::PluginContext* context, WidgetHandle handle, bool enabled) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->SetWidgetFlag(context, handle, enabled, false) : Result::Unavailable;
}

Result __cdecl TableDispatchUiAction(const D2RL::PluginContext* context, const UiAction* action) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->DispatchUiAction(context, action) : Result::Unavailable;
}

Result __cdecl TableGetInputText(const D2RL::PluginContext* context, WidgetHandle handle, char* output, uint32_t outputSize,
                                 uint32_t* requiredSize) noexcept {
	WidgetProvider* provider = g_widget.load();
	return provider != nullptr ? provider->GetInputText(context, handle, output, outputSize, requiredSize) : Result::Unavailable;
}

// Reference table: size 0x40, version 1.
const D2RL::WidgetService WidgetTable {
	D2RL::WidgetServiceSize,
	D2RL::WidgetService::AbiVersion,
	TableFindPanel,
	TableFindWidget,
	TableGetWidgetRect,
	TableSetWidgetVisible,
	TableSetWidgetEnabled,
	TableDispatchUiAction,
	TableGetInputText,
};

static_assert(D2RL::WidgetServiceSize == 0x40);

}

WidgetProvider::WidgetProvider(WidgetGame& game) noexcept : game_(game) {}

WidgetProvider::~WidgetProvider() {
	Detach();
}

const void* WidgetProvider::Table() const noexcept {
	return &WidgetTable;
}

void WidgetProvider::OnAttach() noexcept {
	g_widget.store(this);
}

void WidgetProvider::OnDetach() noexcept {
	WidgetProvider* expected = this;
	g_widget.compare_exchange_strong(expected, nullptr);
	std::lock_guard lock(mutex_);
	entries_.clear();
}

void WidgetProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	EraseOwner(owner);
}

void WidgetProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	EraseOwner(owner);
}

void WidgetProvider::SetUiMessageInterceptor(UiMessageInterceptor interceptor) {
	std::lock_guard lock(mutex_);
	interceptor_ = std::move(interceptor);
}

size_t WidgetProvider::HandleCount() const {
	std::lock_guard lock(mutex_);
	return entries_.size();
}

size_t WidgetProvider::HandleCount(const core::OwnerKey& owner) const {
	std::lock_guard lock(mutex_);
	return static_cast<size_t>(std::count_if(entries_.begin(), entries_.end(),
	                                          [&](const PathEntry& entry) { return entry.owner == owner; }));
}

// EraseOwnerWidgetHandles.
void WidgetProvider::EraseOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(entries_, [&](const PathEntry& entry) { return entry.owner == owner; });
}

// StoreWidgetPath. An identical path for the same owner returns
// the existing handle. Otherwise a new handle is issued unless the owner
// already holds 256 paths. Handles count up from 1 across all owners.
Result WidgetProvider::StorePath(const core::OwnerKey& owner, std::string panel, std::vector<std::string> children,
                                 WidgetHandle* handle) {
	std::lock_guard lock(mutex_);
	size_t owned = 0;
	for (const auto& entry : entries_) {
		if (entry.owner != owner) {
			continue;
		}
		if (entry.panel == panel && entry.children == children) {
			*handle = entry.handle;
			return Result::Success;
		}
		++owned;
	}
	if (owned >= MaxHandlesPerOwner) {
		return Result::Unavailable;
	}
	const uint64_t issued = nextHandle_ + (nextHandle_ == 0 ? 1 : 0);
	nextHandle_           = nextHandle_ == 0 ? 2 : nextHandle_ + 1;
	entries_.push_back(PathEntry {owner, issued, std::move(panel), std::move(children)});
	*handle = issued;
	return Result::Success;
}

// Handle 0 is InvalidArgument, an unknown handle StaleHandle, a
// handle of another owner (or an older generation) OwnerMismatch.
Result WidgetProvider::LookupPath(const core::OwnerKey& owner, uint64_t handle, PathEntry& entry) const {
	if (handle == D2RL::Widgets::InvalidHandle) {
		return Result::InvalidArgument;
	}
	std::lock_guard lock(mutex_);
	const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const PathEntry& e) { return e.handle == handle; });
	if (found == entries_.end()) {
		return Result::StaleHandle;
	}
	if (found->owner != owner) {
		return Result::OwnerMismatch;
	}
	entry = *found;
	return Result::Success;
}

// The panel under the root, then each child name in order.
NativeWidget WidgetProvider::ResolvePath(const PathEntry& entry) noexcept {
	NativeWidget widget = game_.FindPanel(entry.panel.c_str());
	for (const auto& child : entry.children) {
		if (widget == nullptr) {
			return nullptr;
		}
		widget = game_.FindChild(widget, child.c_str());
	}
	return widget;
}

// Shared by getWidgetRect, setWidgetVisible/Enabled and
// getInputText. A path that no longer resolves is StaleHandle.
Result WidgetProvider::ResolveHandle(const D2RL::PluginContext* context, uint64_t handle, core::OwnerUse& use,
                                     NativeWidget& widget) noexcept {
	if (context == nullptr) {
		return Result::InvalidArgument;
	}
	if (!game_.IsUiThread()) {
		return Result::Busy;
	}
	try {
		use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!IsPublished(use)) {
			return Result::OwnerInactive;
		}
		PathEntry entry;
		const Result looked = LookupPath(use.Snapshot().key, handle, entry);
		if (looked != Result::Success) {
			return looked;
		}
		widget = ResolvePath(entry);
		return widget != nullptr ? Result::Success : Result::StaleHandle;
	} catch (...) {
		return Result::Unavailable;
	}
}

// FindPanelWidgetImpl.
Result WidgetProvider::FindPanel(const D2RL::PluginContext* context, const char* name, WidgetHandle* handle) noexcept {
	if (context == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = D2RL::Widgets::InvalidHandle;
	if (!game_.IsUiThread()) {
		return Result::Busy;
	}
	try {
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!IsPublished(use)) {
			return Result::OwnerInactive;
		}
		auto panel = CopyName(name);
		if (!panel) {
			return Result::InvalidArgument;
		}
		if (game_.FindPanel(panel->c_str()) == nullptr) {
			return Result::NotFound;
		}
		return StorePath(use.Snapshot().key, std::move(*panel), {}, handle);
	} catch (...) {
		return Result::Unavailable;
	}
}

// FindChildWidgetImpl.
Result WidgetProvider::FindWidget(const D2RL::PluginContext* context, WidgetHandle parent, const char* name,
                                  WidgetHandle* handle) noexcept {
	if (context == nullptr || handle == nullptr) {
		return Result::InvalidArgument;
	}
	*handle = D2RL::Widgets::InvalidHandle;
	if (!game_.IsUiThread()) {
		return Result::Busy;
	}
	try {
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!IsPublished(use)) {
			return Result::OwnerInactive;
		}
		PathEntry entry;
		const Result looked = LookupPath(use.Snapshot().key, parent, entry);
		if (looked != Result::Success) {
			return looked;
		}
		if (entry.children.size() >= MaxChildDepth) {
			return Result::Unsupported;
		}
		auto child = CopyName(name);
		if (!child) {
			return Result::InvalidArgument;
		}
		NativeWidget native = ResolvePath(entry);
		if (native == nullptr || game_.FindChild(native, child->c_str()) == nullptr) {
			return Result::NotFound;
		}
		entry.children.push_back(std::move(*child));
		return StorePath(use.Snapshot().key, std::move(entry.panel), std::move(entry.children), handle);
	} catch (...) {
		return Result::Unavailable;
	}
}

// GetWidgetRectImpl. The output pointer is checked first.
Result WidgetProvider::GetWidgetRect(const D2RL::PluginContext* context, WidgetHandle handle, Rect* rect) noexcept {
	if (rect == nullptr) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use;
	NativeWidget   widget = nullptr;
	const Result   result = ResolveHandle(context, handle, use, widget);
	if (result == Result::Success) {
		*rect = game_.GetRect(widget);
	}
	return result;
}

// SetWidgetFlagImpl: vtable sets visibility, the
// enabled state. A missing vtable or slot is Unavailable.
Result WidgetProvider::SetWidgetFlag(const D2RL::PluginContext* context, WidgetHandle handle, bool value,
                                     bool visibility) noexcept {
	core::OwnerUse use;
	NativeWidget   widget = nullptr;
	const Result   result = ResolveHandle(context, handle, use, widget);
	if (result != Result::Success) {
		return result;
	}
	const bool applied = visibility ? game_.SetVisible(widget, value) : game_.SetEnabled(widget, value);
	return applied ? Result::Success : Result::Unavailable;
}

// DispatchWidgetUiActionImpl.
Result WidgetProvider::DispatchUiAction(const D2RL::PluginContext* context, const UiAction* action) noexcept {
	if (context == nullptr || action == nullptr) {
		return Result::InvalidArgument;
	}
	if (!game_.IsUiThread()) {
		return Result::Busy;
	}
	try {
		const core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!IsPublished(use)) {
			return Result::OwnerInactive;
		}
		if (action->structSize < D2RL::Widgets::UiActionSize) {
			return Result::InvalidArgument;
		}
		if (action->flags != 0) {
			return Result::Unsupported;
		}
		const auto target  = CopyName(action->target);
		if (!target) {
			return Result::InvalidArgument;
		}
		const auto command = CopyName(action->command);
		if (!command) {
			return Result::InvalidArgument;
		}
		std::optional<std::string> text;
		if (action->text != nullptr) {
			const size_t size = strnlen(action->text, MaxTextSize);
			if (size == MaxTextSize) {
				return Result::InvalidArgument;
			}
			text.emplace(action->text, size);
		}
		UiMessageInterceptor interceptor;
		{
			std::lock_guard lock(mutex_);
			interceptor = interceptor_;
		}
		const char* textValue = text ? text->c_str() : nullptr;
		if (!interceptor || !interceptor(target->c_str(), command->c_str(), textValue)) {
			game_.BroadcastUiMessage(target->c_str(), command->c_str(), textValue);
		}
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// GetWidgetInputTextImpl and the copy. requiredSize
// is written before the buffer check; the buffer must hold the text and its
// trailing null byte.
Result WidgetProvider::GetInputText(const D2RL::PluginContext* context, WidgetHandle handle, char* output, uint32_t outputSize,
                                    uint32_t* requiredSize) noexcept {
	core::OwnerUse use;
	NativeWidget   widget = nullptr;
	const Result   result = ResolveHandle(context, handle, use, widget);
	if (result != Result::Success) {
		return result;
	}
	if (!game_.IsInputTextBox(widget)) {
		return Result::Unsupported;
	}
	const char* data = nullptr;
	size_t      size = 0;
	game_.ReadInputText(widget, &data, &size);
	if (size > MaxInputTextSize) {
		return Result::Unavailable;
	}
	if (requiredSize != nullptr) {
		*requiredSize = static_cast<uint32_t>(size) + 1;
	}
	if (output == nullptr || static_cast<uint32_t>(size) >= outputSize) {
		return Result::BufferTooSmall;
	}
	if (size != 0 && data == nullptr) {
		return Result::Unavailable;
	}
	if (size != 0) {
		std::memcpy(output, data, size);
	}
	output[size] = '\0';
	return Result::Success;
}

}
