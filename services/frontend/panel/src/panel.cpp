// Panel service. Validation order and result codes follow the reference loader.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/frontend/panel.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace openloader::frontend {

namespace {

using D2RL::Panels::RegistrationState;
using D2RL::Panels::PresentationState;
using Result = D2RL::Panels::Result;

std::atomic<PanelProvider*> g_instance {nullptr};

enum class TextKind {
	LocalId,    //1-64 of [A-Za-z0-9_-]
	ChildName,  //1-64 printable 0x20-0x7e
	Label,      //'@' then 1-254 of 0x21-0x7e
};

bool LocalIdChar(char c) noexcept {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// Copies a validated string into out. Returns 0 or InvalidArgument. Reads at
// most one character past the limit.
uint32_t ScanTextUnguarded(const char* text, TextKind kind, char* out, size_t outSize) noexcept {
	const size_t limit = kind == TextKind::Label ? PanelProvider::MaxLabel : PanelProvider::MaxLocalId;
	size_t       size  = 0;
	for (;; ++size) {
		const char c = text[size];
		if (c == '\0') {
			break;
		}
		if (size >= limit) {
			return 1;
		}
		const auto u = static_cast<unsigned char>(c);
		bool       ok = false;
		switch (kind) {
		case TextKind::LocalId:   ok = LocalIdChar(c); break;
		case TextKind::ChildName: ok = u >= 0x20 && u <= 0x7e; break;
		case TextKind::Label:     ok = u >= 0x21 && u <= 0x7e && (size != 0 || c == '@'); break;
		}
		if (!ok || size + 1 >= outSize) {
			return 1;
		}
		out[size] = c;
	}
	out[size] = '\0';
	if (size == 0 || (kind == TextKind::Label && size < 2)) {
		return 1;
	}
	return 0;
}

// A fault while reading plugin memory answers CallbackFault.
uint32_t ScanText(const char* text, TextKind kind, char* out, size_t outSize) noexcept {
	__try {
		return ScanTextUnguarded(text, kind, out, outSize);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return static_cast<uint32_t>(Result::CallbackFault);
	}
}

bool NamespaceChars(std::string_view text) noexcept {
	if (text.empty()) {
		return false;
	}
	for (size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (c == '%') {
			if (i + 2 >= text.size()) {
				return false;
			}
			if (!std::isxdigit(static_cast<unsigned char>(text[i + 1])) ||
			    !std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
				return false;
			}
			i += 2;
			continue;
		}
		if (!LocalIdChar(c) && c != '.') {
			return false;
		}
	}
	return true;
}

// The plugin id as an implicit namespace ( mode 2): 1..256 of
// [-_.A-Za-z0-9] with no %XX escapes, and not a reserved namespace.
bool PluginNamespace(std::string_view pluginId) noexcept {
	if (pluginId.empty() || pluginId.size() > 256 || pluginId == "d2r" || pluginId == "d2rloader") {
		return false;
	}
	for (const char c : pluginId) {
		if (!LocalIdChar(c) && c != '.') {
			return false;
		}
	}
	return true;
}

// Localization key qualification. key is the label
// without its '@'.
std::optional<std::string> QualifyLabel(std::string_view key, std::string_view pluginId) {
	const size_t colon = key.find(':');
	if (colon != std::string_view::npos) {
		const auto space = key.substr(0, colon);
		const auto name  = key.substr(colon + 1);
		if (!NamespaceChars(space) || name.empty() || name.find(':') != std::string_view::npos) {
			return std::nullopt;
		}
		return std::string(key);
	}
	if (key.empty() || !PluginNamespace(pluginId)) {
		return std::nullopt;
	}
	std::string out(pluginId);
	out += ':';
	out += key;
	return out;
}

uint32_t CurrentThread() noexcept {
	return GetCurrentThreadId();
}

const char* YesNo(bool value) noexcept {
	return value ? "yes" : "no";
}

// Names for results 0..2.
const char* ResourceStatusName(uint32_t status) noexcept {
	switch (status) {
	case 0: return "not-found";
	case 1: return "found";
	case 2: return "invalid";
	default: return "unknown";
	}
}

PanelProvider* Instance() noexcept {
	return g_instance.load(std::memory_order_acquire);
}

using namespace D2RL::Panels;

Result __cdecl RegisterPanelEntry(const D2RL::PluginContext* c, const PanelRegistration* r, RegistrationHandle* h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->RegisterPanel(c, r, h) : Result::Unavailable;
}
Result __cdecl UnregisterPanelEntry(const D2RL::PluginContext* c, RegistrationHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->UnregisterPanel(c, h) : Result::Unavailable;
}
Result __cdecl GetPanelInfoEntry(const D2RL::PluginContext* c, RegistrationHandle h, PanelInfo* i) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->GetPanelInfo(c, h, i) : Result::Unavailable;
}
Result __cdecl OpenPanelEntry(const D2RL::PluginContext* c, RegistrationHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->Present(c, h, PanelOp::Open) : Result::Unavailable;
}
Result __cdecl ClosePanelEntry(const D2RL::PluginContext* c, RegistrationHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->Present(c, h, PanelOp::Close) : Result::Unavailable;
}
Result __cdecl TogglePanelEntry(const D2RL::PluginContext* c, RegistrationHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->Present(c, h, PanelOp::Toggle) : Result::Unavailable;
}
Result __cdecl BindPlayerPageGridEntry(const D2RL::PluginContext* c, const PlayerPageGridBinding* b) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->BindPlayerPageGrid(c, b) : Result::Unavailable;
}
Result __cdecl RegisterChildLayoutEntry(const D2RL::PluginContext* c, const ChildLayoutRegistration* r,
                                        ChildLayoutHandle* h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->RegisterChildLayout(c, r, h) : Result::Unavailable;
}
Result __cdecl UnregisterChildLayoutEntry(const D2RL::PluginContext* c, ChildLayoutHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->UnregisterChildLayout(c, h) : Result::Unavailable;
}
Result __cdecl RegisterControllerRouteEntry(const D2RL::PluginContext* c, const ControllerRouteRegistration* r,
                                            ControllerRouteHandle* h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->RegisterControllerRoute(c, r, h) : Result::Unavailable;
}
Result __cdecl UnregisterControllerRouteEntry(const D2RL::PluginContext* c, ControllerRouteHandle h) noexcept {
	auto* p = Instance();
	return p != nullptr ? p->UnregisterControllerRoute(c, h) : Result::Unavailable;
}

// Reference table.
const D2RL::PanelService ServiceTable {
	sizeof(D2RL::PanelService),
	D2RL::PanelService::AbiVersion,
	&RegisterPanelEntry,
	&UnregisterPanelEntry,
	&GetPanelInfoEntry,
	&OpenPanelEntry,                 // op 0
	&ClosePanelEntry,                // op 1
	&TogglePanelEntry,               // op 2
	&BindPlayerPageGridEntry,
	&RegisterChildLayoutEntry,
	&UnregisterChildLayoutEntry,
	&RegisterControllerRouteEntry,
	&UnregisterControllerRouteEntry,
};

}

PanelProvider::PanelProvider(PanelGame& game, PanelPageSource* pages) noexcept : game_(game), pages_(pages) {}

PanelProvider::~PanelProvider() {
	Detach();
}

const void* PanelProvider::Table() const noexcept {
	return &ServiceTable;
}

void PanelProvider::OnAttach() noexcept {
	g_instance.store(this, std::memory_order_release);
}

void PanelProvider::OnDetach() noexcept {
	PanelProvider* expected = this;
	g_instance.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

std::shared_ptr<PanelProvider::PanelRecord> PanelProvider::FindPanelLocked(uint64_t handle) const {
	for (const auto& panel : panels_) {
		if (panel->handle == handle) {
			return panel;
		}
	}
	return nullptr;
}

bool PanelProvider::UiThreadIsCaller() const {
	return uiThread_ != 0 && uiThread_ == CurrentThread();
}

PanelProvider::Result PanelProvider::RegisterPanel(const D2RL::PluginContext* context, const PanelRegistration* registration,
                                                   RegistrationHandle* handle) noexcept {
	try {
		if (handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = 0;
		if (registration == nullptr || registration->structSize < PanelRegistrationRequiredSize ||
		    registration->localId == nullptr) {
			return Result::InvalidArgument;
		}
		if (FlagsValue(registration->flags) > 3) {
			return Result::Unsupported;
		}
		char       localId[MaxLocalId + 1] {};
		const auto scan = ScanText(registration->localId, TextKind::LocalId, localId, sizeof(localId));
		if (scan != 0) {
			return static_cast<Result>(scan);
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (use.Snapshot().state != core::OwnerState::Loading || !HasPluginId(context)) {
			return Result::Busy;
		}
		const auto     owner  = use.Snapshot().key;
		const uint32_t thread = CurrentThread();

		std::lock_guard lock(mutex_);
		if (uiThread_ != 0 && uiThread_ != thread) {
			return Result::Busy;
		}
		size_t count = 0;
		for (const auto& panel : panels_) {
			if (!(panel->owner == owner)) {
				continue;
			}
			if (panel->thread != thread) {
				return Result::Busy;
			}
			if (panel->localId == localId) {
				return Result::Conflict;
			}
			++count;
		}
		for (const auto& child : children_) {
			if (!(child->owner == owner)) {
				continue;
			}
			if (child->thread != thread) {
				return Result::Busy;
			}
			if (child->localId == localId) {
				return Result::Conflict;
			}
		}
		if (count > MaxPerOwner - 1) {
			return Result::Unavailable;
		}
		auto record      = std::make_shared<PanelRecord>();
		record->owner    = owner;
		record->handle   = panelHandles_.Next();
		record->thread   = thread;
		record->flags    = FlagsValue(registration->flags);
		record->state    = RegistrationState::Staged;
		record->localId  = localId;
		record->fullName = std::string(context->pluginId) + "/" + localId;
		panels_.push_back(record);
		*handle = record->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

PanelProvider::Result PanelProvider::UnregisterPanel(const D2RL::PluginContext* context, RegistrationHandle handle) noexcept {
	try {
		if (context == nullptr || handle == InvalidHandle) {
			return Result::InvalidArgument;
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto owner = use.Snapshot().key;

		std::unique_lock lock(mutex_);
		auto record = FindPanelLocked(handle);
		if (record == nullptr) {
			return Result::NotFound;
		}
		if (!(record->owner == owner)) {
			return Result::OwnerMismatch;
		}
		if (route_ != nullptr && route_->panel == record) {
			return Result::Conflict;
		}
		auto erase = [&] { std::erase(panels_, record); };
		if (record->state == RegistrationState::Staged) {
			if (record->thread != CurrentThread()) {
				return Result::Busy;
			}
			erase();
			return Result::Success;
		}
		if (!UiThreadIsCaller()) {
			return Result::Busy;
		}
		const auto previous = record->state;
		record->state       = RegistrationState::Closing;
		const auto name     = record->fullName;
		lock.unlock();
		const Result closed = NativeOp(PanelOp::Close, name);
		lock.lock();
		if (FindPanelLocked(handle) != record) {
			return Result::StaleHandle;
		}
		if (closed == Result::Success) {
			erase();
			return Result::Success;
		}
		if (use.Snapshot().state != core::OwnerState::Draining) {
			record->state = previous;
		}
		return closed;
	} catch (...) {
		return Result::Unavailable;
	}
}

// Presentation query
PanelProvider::Result PanelProvider::GetPanelInfo(const D2RL::PluginContext* context, RegistrationHandle handle,
                                                  PanelInfo* info) noexcept {
	try {
		if (context == nullptr || handle == InvalidHandle || info == nullptr) {
			return Result::InvalidArgument;
		}
		if (info->structSize < PanelInfoRequiredSize) {
			return Result::InvalidArgument;
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto owner = use.Snapshot().key;

		PanelInfo out {};
		{
			std::unique_lock lock(mutex_);
			auto             record = FindPanelLocked(handle);
			if (record == nullptr) {
				return Result::NotFound;
			}
			if (!(record->owner == owner)) {
				return Result::OwnerMismatch;
			}
			out.flags  = static_cast<PanelFlags>(record->flags);
			out.handle = record->handle;
			if (record->state == RegistrationState::Staged) {
				if (record->thread != CurrentThread()) {
					return Result::Busy;
				}
				out.registrationState = RegistrationState::Staged;
				out.presentationState = PresentationState::Closed;
			} else {
				if (!UiThreadIsCaller()) {
					return Result::Busy;
				}
				out.registrationState = record->state;
				const auto name       = record->fullName;
				lock.unlock();
				if (!game_.HasRootUi()) {
					return Result::Unavailable;
				}
				const auto widget = game_.FindPanel(name);
				if (!widget) {
					out.presentationState = PresentationState::Closed;
				} else if (widget->visible && widget->active) {
					out.presentationState = PresentationState::Open;
				} else if (!widget->visible && !widget->active) {
					out.presentationState = PresentationState::Closed;
				} else {
					out.presentationState = PresentationState::Unknown;
				}
			}
		}
		const uint32_t size = std::min<uint32_t>(info->structSize, PanelInfoSize);
		out.structSize      = size;
		out.ownerGeneration = owner.generation;
		out.reserved        = 0;
		std::memcpy(info, &out, size);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// (open op 0, close op 1, toggle op 2)
PanelProvider::Result PanelProvider::Present(const D2RL::PluginContext* context, RegistrationHandle handle,
                                             PanelOp op) noexcept {
	try {
		if (context == nullptr || handle == InvalidHandle) {
			return Result::InvalidArgument;
		}
		auto use = AcquireOwner(context, op == PanelOp::Close ? core::AcquirePolicy::IncludeTeardown
		                                                      : core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto  owner = use.Snapshot().key;
		std::string name;
		{
			std::lock_guard lock(mutex_);
			auto            record = FindPanelLocked(handle);
			if (record == nullptr) {
				return Result::NotFound;
			}
			if (!(record->owner == owner)) {
				return Result::OwnerMismatch;
			}
			const bool usable = record->state == RegistrationState::Active ||
			                    (op == PanelOp::Close && record->state == RegistrationState::Closing);
			if (!usable) {
				return Result::Busy;
			}
			if (op != PanelOp::Close && use.Snapshot().state != core::OwnerState::Published) {
				return Result::OwnerInactive;
			}
			if (!UiThreadIsCaller()) {
				return Result::Busy;
			}
			name = record->fullName;
		}
		const Result result = NativeOp(op, name);
		if (op != PanelOp::Close && result == Result::Success && game_.HasRootUi()) {
			const auto widget = game_.FindPanel(name);
			if (widget && widget->visible && widget->active) {
				const Result applied = ApplyGridBinding(handle);
				if (applied != Result::Success) {
					NativeOp(PanelOp::Close, name);
					return applied;
				}
			}
		}
		return result;
	} catch (...) {
		return Result::Unavailable;
	}
}

PanelProvider::Result PanelProvider::ApplyGridBinding(uint64_t handle) noexcept {
	std::shared_ptr<PanelRecord> record;
	Binding                      binding;
	std::string                  name;
	core::OwnerKey               owner;
	{
		std::lock_guard lock(mutex_);
		record = FindPanelLocked(handle);
		if (record == nullptr || !record->binding) {
			return Result::Success;
		}
		binding = *record->binding;
		name    = record->fullName;
		owner   = record->owner;
	}
	if (pages_ == nullptr) {
		return Result::Unavailable;
	}
	PanelPageGrid  grid {};
	const uint32_t code = pages_->ResolvePage(owner, binding.page, grid);
	switch (code) {
	case 0: break;
	case 1: case 2: case 5: case 6: case 7: case 8: case 9: case 10: return static_cast<Result>(code);
	case 4: case 11: return Result::Conflict;
	default: return Result::Unavailable;
	}
	if (!game_.FindPanel(name)) {
		return Result::NotFound;
	}
	const uint32_t applied = game_.ApplyPlayerPageGrid(name, binding.childName, grid);
	if (applied != 0) {
		return static_cast<Result>(applied);
	}
	std::lock_guard lock(mutex_);
	auto            current = FindPanelLocked(handle);
	if (current != record || current->state != RegistrationState::Active || !current->binding ||
	    current->binding->page != binding.page || current->binding->childName != binding.childName) {
		return Result::StaleHandle;
	}
	return Result::Success;
}

//. The snapshot keeps the Active panels with a binding;
// the grid lookups run without the lock.
GridWidgetClass PanelProvider::ClassifyGridWidget(const void* widget, GridWidgetClaim* claim) noexcept {
	if (claim != nullptr) {
		*claim = {};
	}
	if (widget == nullptr) {
		return GridWidgetClass::Orphan;
	}
	struct Bound {
		core::OwnerKey owner;
		Binding        binding;
		std::string    name;
	};
	std::vector<Bound> bound;
	try {
		std::lock_guard lock(mutex_);
		for (const auto& record : panels_) {
			if (record != nullptr && record->state == RegistrationState::Active && record->binding) {
				bound.push_back({record->owner, *record->binding, record->fullName});
			}
		}
	} catch (...) {
		return GridWidgetClass::Orphan;
	}
	auto fill = [claim](const Bound& b, const void* grid) {
		if (claim != nullptr) {
			*claim = {b.owner, b.binding.page, grid, true};
		}
	};
	for (const auto& b : bound) {
		if (game_.FindBoundGrid(b.name, b.binding.childName) == widget) {
			fill(b, widget);
			return GridWidgetClass::Bound;
		}
	}
	const uint8_t mode = game_.GridMode(widget);
	if (mode != 0) {
		return mode == 6 ? GridWidgetClass::Orphan : GridWidgetClass::Native;
	}
	for (const auto& b : bound) {
		if (const void* grid = game_.FindBoundGrid(b.name, b.binding.childName); grid != nullptr) {
			fill(b, grid);
			return GridWidgetClass::NativeWhileBound;
		}
	}
	return GridWidgetClass::Native;
}

uint32_t PanelProvider::ApplyGrid(void* widget, const PanelPageGrid& grid) noexcept {
	if (widget == nullptr || grid.page == nullptr || grid.width == 0 || grid.height == 0) {
		return 1u;
	}
	return game_.ApplyGrid(widget, grid);
}

bool PanelProvider::GridAcceptsPage(const void* widget, const PanelPageGrid& page) noexcept {
	if (widget == nullptr || page.page == nullptr || page.width == 0 || page.height == 0) {
		return false;
	}
	if (!game_.GridAcceptsPage(widget, page)) {
		return false;
	}
	return ClassifyGridWidget(widget, nullptr) == GridWidgetClass::NativeWhileBound;
}

bool PanelProvider::PlayerPageOpenWithStockInventory() noexcept {
	if (!game_.HasRootUi() || !game_.IsStockInventoryOpen()) {
		return false;
	}
	struct Bound {
		std::string name;
		std::string childName;
	};
	std::vector<Bound> bound;
	try {
		std::lock_guard lock(mutex_);
		for (const auto& record : panels_) {
			if (record != nullptr && record->state == RegistrationState::Active && record->binding) {
				bound.push_back({record->fullName, record->binding->childName});
			}
		}
	} catch (...) {
		return false;
	}
	for (const auto& b : bound) {
		if (game_.FindBoundGrid(b.name, b.childName) != nullptr) {
			return true;
		}
	}
	return false;
}

bool PanelProvider::VisitActiveChildLayouts(uint32_t stockPanel, bool controllerLayout,
                                            void (*visitor)(const char* fullName, void* userData),
                                            void* userData) const noexcept {
	if (visitor == nullptr) {
		return false;
	}
	try {
		std::vector<std::string> names;
		{
			std::lock_guard lock(mutex_);
			const uint32_t  excludedFlag = FlagsValue(controllerLayout ? ChildLayoutFlags::KeyboardMouseOnly
			                                                           : ChildLayoutFlags::ControllerOnly);
			for (const auto& child : children_) {
				if (child == nullptr || child->state != RegistrationState::Active || child->stockPanel != stockPanel) {
					continue;
				}
				if ((child->flags & excludedFlag) != 0) {
					continue;
				}
				names.push_back(child->fullName);
			}
		}
		for (const auto& name : names) {
			visitor(name.c_str(), userData);
		}
		return true;
	} catch (...) {
		return false;
	}
}

bool PanelProvider::VisitControllerRoutes(bool clearDirty,
                                          void (*visitor)(const ControllerRouteSnapshot& route, void* userData),
                                          void* userData) noexcept {
	try {
		bool                    hasRoute = false;
		ControllerRouteSnapshot snapshot;
		{
			std::lock_guard lock(mutex_);
			if (route_ != nullptr && route_->panel != nullptr &&
			    (route_->state == RegistrationState::Active || route_->state == RegistrationState::Staged)) {
				hasRoute = true;
				if (visitor != nullptr) {
					snapshot.placement = route_->placement;
					snapshot.flags     = route_->flags;
					snapshot.panelName = route_->panel->fullName;
					snapshot.labelKey  = route_->label;
					snapshot.dirty     = routeDirty_;
					snapshot.applied   = route_->applied;
					snapshot.active    = route_->state == RegistrationState::Active;
				}
			}
			if (clearDirty) {
				routeDirty_ = false;
			}
		}
		if (!hasRoute) {
			return false;
		}
		if (visitor != nullptr) {
			visitor(snapshot, userData);
		}
		return true;
	} catch (...) {
		return false;
	}
}

bool PanelProvider::SetControllerRouteActive(bool active) noexcept {
	try {
		if (active) {
			if (!game_.HasRootUi()) {
				return false;
			}
			std::shared_ptr<RouteRecord> route;
			std::string                  panelName;
			uint64_t                     panelHandle = 0;
			{
				std::lock_guard lock(mutex_);
				if (route_ == nullptr || route_->state != RegistrationState::Active || route_->panel == nullptr ||
				    route_->panel->state != RegistrationState::Active) {
					return false;
				}
				route       = route_;
				panelName   = route_->panel->fullName;
				panelHandle = route_->panel->handle;
			}
			if (NativeOp(PanelOp::Open, panelName) != Result::Success) {
				return false;
			}
			const auto widget = game_.FindPanel(panelName);
			if (!widget || !widget->visible || !widget->active) {
				return false;
			}
			if (ApplyGridBinding(panelHandle) != Result::Success) {
				(void)NativeOp(PanelOp::Close, panelName);
				RestoreCompanion(panelName);
				return false;
			}
			{
				std::lock_guard lock(mutex_);
				if (route_ == route && route_->state == RegistrationState::Active) {
					route_->applied = true;
					routeDirty_     = false;
					overlayRefresh_ = true;
					return true;
				}
			}
			(void)NativeOp(PanelOp::Close, panelName);
			return false;
		}
		std::string panelName;
		{
			std::lock_guard lock(mutex_);
			if (route_ == nullptr || route_->panel == nullptr) {
				return false;
			}
			panelName = route_->panel->fullName;
		}
		(void)NativeOp(PanelOp::Close, panelName);
		RestoreCompanionAndRefresh(panelName);
		return true;
	} catch (...) {
		return false;
	}
}

PanelProvider::Result PanelProvider::NativeOp(PanelOp op, const std::string& name) noexcept {
	try {
		if (!game_.HasRootUi()) {
			return Result::Unavailable;
		}
		auto widget = game_.FindPanel(name);
		if (!widget && op == PanelOp::Close) {
			RestoreCompanionAndRefresh(name);
			return Result::Success;
		}
		// cached-before: the widget existed before the message (inferred).
		const bool cachedBefore = widget.has_value();
		const bool wasOpen      = widget && widget->visible && widget->active;
		const auto report  = game_.SendPanelMessage(op, name);
		widget             = game_.FindPanel(name);
		if (!widget) {
			if (op == PanelOp::Close) {
				RestoreCompanion(name);
				return Result::Success;
			}
			const uint32_t status = game_.ResourceStatus(name);
			char           line[1024];
			std::snprintf(line, sizeof(line),
			              "Plugin panel open failed: logical=\"%s\", cached-before=%s, fallback-resource=%s, "
			              "panel-message-consumed=%s.%s Enable d2rloader.developer.logs.json_resources and "
			              "widget_panels for the resource trace.",
			              name.c_str(), YesNo(cachedBefore), ResourceStatusName(status), YesNo(report.consumed),
			              status == 1 ? " The resource exists; verify valid JSON, a root type derived from Panel, and "
			                            "a root name equal to the logical name."
			                          : "");
			Log(core::LogLevel::Warn, line);
			return Result::NotFound;
		}
		Result openResult  = Result::Busy;
		Result closeResult = Result::Busy;
		if (widget->visible && widget->active) {
			openResult = Result::Success;
		} else if (!widget->visible && !widget->active) {
			closeResult = Result::Success;
			RestoreCompanion(name);
		}
		switch (op) {
		case PanelOp::Open:  return openResult;
		case PanelOp::Close: return closeResult;
		default:             return wasOpen ? closeResult : openResult;
		}
	} catch (...) {
		return Result::Unavailable;
	}
}

bool PanelProvider::RestoreCompanion(const std::string& name) noexcept {
	std::lock_guard lock(mutex_);
	if (route_ != nullptr && route_->panel != nullptr && route_->panel->fullName == name) {
		route_->applied = false;
		return true;
	}
	return false;
}

void PanelProvider::RestoreCompanionAndRefresh(const std::string& name) noexcept {
	bool refresh = false;
	{
		std::lock_guard lock(mutex_);
		if (route_ == nullptr || route_->panel == nullptr || route_->panel->fullName != name) {
			return;
		}
		route_->applied = false;
		refresh         = overlayRefresh_;
		overlayRefresh_ = false;
	}
	if (refresh) {
		game_.RefreshControllerOverlay();
	}
}

PanelProvider::Result PanelProvider::BindPlayerPageGrid(const D2RL::PluginContext* context,
                                                        const PlayerPageGridBinding* binding) noexcept {
	try {
		if (binding == nullptr || binding->structSize < PlayerPageGridBindingRequiredSize) {
			return Result::InvalidArgument;
		}
		if (binding->panel == InvalidHandle || binding->page == 0 || binding->childName == nullptr) {
			return Result::InvalidArgument;
		}
		if (binding->flags != 0) {
			return Result::Unsupported;
		}
		char       childName[MaxChildName + 1] {};
		const auto scan = ScanText(binding->childName, TextKind::ChildName, childName, sizeof(childName));
		if (scan != 0) {
			return static_cast<Result>(scan);
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (use.Snapshot().state != core::OwnerState::Loading) {
			return Result::Busy;
		}
		const auto owner = use.Snapshot().key;
		if (pages_ == nullptr) {
			return Result::Unavailable;
		}
		const Result pageCheck = pages_->CheckPageOwner(owner, binding->page);
		if (pageCheck != Result::Success) {
			return pageCheck;
		}
		std::lock_guard lock(mutex_);
		auto            record = FindPanelLocked(binding->panel);
		if (record == nullptr) {
			return Result::NotFound;
		}
		if (!(record->owner == owner)) {
			return Result::OwnerMismatch;
		}
		if (record->state != RegistrationState::Staged || record->thread != CurrentThread()) {
			return Result::Busy;
		}
		if (record->binding) {
			return Result::Conflict;
		}
		record->binding = Binding {binding->page, childName};
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

PanelProvider::Result PanelProvider::RegisterChildLayout(const D2RL::PluginContext* context,
                                                         const ChildLayoutRegistration* registration,
                                                         ChildLayoutHandle* handle) noexcept {
	try {
		if (handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = 0;
		if (registration == nullptr || registration->structSize < ChildLayoutRegistrationRequiredSize ||
		    registration->localId == nullptr) {
			return Result::InvalidArgument;
		}
		if (FlagsValue(registration->flags) > 2 || registration->reserved != 0 ||
		    registration->stockPanel != StockPanel::PlayerInventory) {
			return Result::Unsupported;
		}
		char       localId[MaxLocalId + 1] {};
		const auto scan = ScanText(registration->localId, TextKind::LocalId, localId, sizeof(localId));
		if (scan != 0) {
			return static_cast<Result>(scan);
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		if (use.Snapshot().state != core::OwnerState::Loading || !HasPluginId(context)) {
			return Result::Busy;
		}
		const auto     owner  = use.Snapshot().key;
		const uint32_t thread = CurrentThread();

		std::lock_guard lock(mutex_);
		if (uiThread_ != 0 && uiThread_ != thread) {
			return Result::Busy;
		}
		size_t count = 0;
		for (const auto& child : children_) {
			if (!(child->owner == owner)) {
				continue;
			}
			if (child->thread != thread) {
				return Result::Busy;
			}
			if (child->localId == localId) {
				return Result::Conflict;
			}
			++count;
		}
		for (const auto& panel : panels_) {
			if (!(panel->owner == owner)) {
				continue;
			}
			if (panel->thread != thread) {
				return Result::Busy;
			}
			if (panel->localId == localId) {
				return Result::Conflict;
			}
		}
		// The limit is checked after both loops: a localId conflict with one
		// of the owner's panels wins over a full child list.
		if (count > MaxPerOwner - 1) {
			return Result::Unavailable;
		}
		auto record        = std::make_shared<ChildRecord>();
		record->owner      = owner;
		record->handle     = childHandles_.Next();
		record->thread     = thread;
		record->flags      = FlagsValue(registration->flags);
		record->stockPanel = static_cast<uint32_t>(registration->stockPanel);
		record->state      = RegistrationState::Staged;
		record->localId    = localId;
		record->fullName   = std::string(context->pluginId) + "/" + localId;
		children_.push_back(record);
		*handle = record->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

PanelProvider::Result PanelProvider::UnregisterChildLayout(const D2RL::PluginContext* context,
                                                           ChildLayoutHandle handle) noexcept {
	try {
		if (context == nullptr || handle == InvalidChildLayoutHandle) {
			return Result::InvalidArgument;
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto      owner = use.Snapshot().key;
		std::lock_guard lock(mutex_);
		const auto      it = std::find_if(children_.begin(), children_.end(),
		                                  [&](const auto& child) { return child->handle == handle; });
		if (it == children_.end()) {
			return Result::NotFound;
		}
		if (!((*it)->owner == owner)) {
			return Result::OwnerMismatch;
		}
		const bool allowed = (*it)->state == RegistrationState::Staged ? (*it)->thread == CurrentThread()
		                                                               : UiThreadIsCaller();
		if (!allowed) {
			return Result::Busy;
		}
		children_.erase(it);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// Label check, key qualification
PanelProvider::Result PanelProvider::RegisterControllerRoute(const D2RL::PluginContext* context,
                                                             const ControllerRouteRegistration* registration,
                                                             ControllerRouteHandle* handle) noexcept {
	try {
		if (handle == nullptr) {
			return Result::InvalidArgument;
		}
		*handle = 0;
		if (registration == nullptr || registration->structSize < ControllerRouteRegistrationRequiredSize) {
			return Result::InvalidArgument;
		}
		if (registration->panel == InvalidHandle || registration->localizedLabelKey == nullptr) {
			return Result::InvalidArgument;
		}
		if (FlagsValue(registration->flags) != 1) {
			return Result::Unsupported;
		}
		if (registration->placement != ControllerRoutePlacement::AfterPlayerInventory || registration->reserved != 0) {
			return Result::Unsupported;
		}
		char       label[MaxLabel + 1] {};
		const auto scan = ScanText(registration->localizedLabelKey, TextKind::Label, label, sizeof(label));
		if (scan != 0) {
			return static_cast<Result>(scan);
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::Active);
		if (!use) {
			return Result::OwnerInactive;
		}
		// Unlike panels and child layouts, routes do not require a plugin id.
		if (use.Snapshot().state != core::OwnerState::Loading) {
			return Result::Busy;
		}
		const auto     owner  = use.Snapshot().key;
		const uint32_t thread = CurrentThread();

		std::lock_guard lock(mutex_);
		if (uiThread_ != 0 && uiThread_ != thread) {
			return Result::Busy;
		}
		if (route_ != nullptr) {
			return Result::Unavailable;
		}
		auto panel = FindPanelLocked(registration->panel);
		if (panel == nullptr) {
			return Result::NotFound;
		}
		if (!(panel->owner == owner)) {
			return Result::OwnerMismatch;
		}
		if (panel->state != RegistrationState::Staged || panel->thread != thread) {
			return Result::Busy;
		}
		// The handle is taken before the label is qualified, so a rejected
		// label still consumes one.
		const uint64_t routeHandle = routeHandles_.Next();
		auto qualified = QualifyLabel(std::string_view(label + 1),
		                              context->pluginId != nullptr ? context->pluginId : "");
		if (!qualified) {
			return Result::InvalidArgument;
		}
		auto route       = std::make_shared<RouteRecord>();
		route->owner     = owner;
		route->handle    = routeHandle;
		route->thread    = thread;
		route->placement = static_cast<uint32_t>(registration->placement);
		route->flags     = FlagsValue(registration->flags);
		route->state     = RegistrationState::Staged;
		route->panel     = panel;
		route->label     = std::move(*qualified);
		route_           = route;
		routeDirty_      = true;
		*handle          = route->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// Overlay update
PanelProvider::Result PanelProvider::UnregisterControllerRoute(const D2RL::PluginContext* context,
                                                               ControllerRouteHandle handle) noexcept {
	try {
		if (context == nullptr || handle == InvalidControllerRouteHandle) {
			return Result::InvalidArgument;
		}
		auto use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return Result::OwnerInactive;
		}
		const auto       owner = use.Snapshot().key;
		std::unique_lock lock(mutex_);
		auto             route = route_;
		if (route == nullptr || route->handle != handle) {
			return Result::NotFound;
		}
		if (!(route->owner == owner)) {
			return Result::OwnerMismatch;
		}
		if (route->state == RegistrationState::Staged) {
			if (route->thread != CurrentThread()) {
				return Result::Busy;
			}
			route_.reset();
			routeDirty_     = true;
			overlayRefresh_ = false;
			return Result::Success;
		}
		if (!UiThreadIsCaller()) {
			return Result::Busy;
		}
		const auto previous           = route->state;
		const bool applied            = route->applied;
		const bool prevOverlayRefresh = overlayRefresh_;
		route->state                  = RegistrationState::Closing;
		route->applied                = false;
		overlayRefresh_               = false;
		const auto name               = route->panel->fullName;
		lock.unlock();
		const Result closed = NativeOp(PanelOp::Close, name);
		lock.lock();
		if (route_ != route) {
			return Result::StaleHandle;
		}
		if (closed != Result::Success) {
			if (use.Snapshot().state != core::OwnerState::Draining) {
				route->state    = previous;
				route->applied  = applied;
				overlayRefresh_ = prevOverlayRefresh;
			}
			return closed;
		}
		route_.reset();
		routeDirty_     = true;
		overlayRefresh_ = false;
		lock.unlock();
		game_.RefreshControllerOverlay();
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

bool PanelProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	try {
		std::lock_guard lock(mutex_);
		const uint32_t  thread = CurrentThread();
		bool            any    = false;
		for (const auto& panel : panels_) {
			if (panel->owner == owner) {
				any = true;
				if (panel->thread != thread) {
					return false;
				}
			}
		}
		for (const auto& child : children_) {
			if (child->owner == owner) {
				any = true;
				if (child->thread != thread) {
					return false;
				}
			}
		}
		const bool ownsRoute = route_ != nullptr && route_->owner == owner;
		if (ownsRoute) {
			any = true;
			if (route_->thread != thread) {
				return false;
			}
		}
		if (!any) {
			return true;
		}
		if (uiThread_ != 0 && uiThread_ != thread) {
			return false;
		}
		uiThread_ = thread;
		for (const auto& panel : panels_) {
			if (panel->owner == owner && panel->state == RegistrationState::Staged) {
				panel->state = RegistrationState::Active;
			}
		}
		for (const auto& child : children_) {
			if (child->owner == owner && child->state == RegistrationState::Staged) {
				child->state = RegistrationState::Active;
			}
		}
		if (ownsRoute && route_->state == RegistrationState::Staged) {
			route_->state   = RegistrationState::Active;
			routeDirty_     = true;
			overlayRefresh_ = true;
		}
		return true;
	} catch (...) {
		return false;
	}
}

void PanelProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	try {
		std::vector<std::string> names;
		bool                     closeNow       = false;
		bool                     refreshOverlay = false;
		{
			std::lock_guard lock(mutex_);
			for (const auto& panel : panels_) {
				if (!(panel->owner == owner)) {
					continue;
				}
				if (panel->state == RegistrationState::Active) {
					names.push_back(panel->fullName);
				}
				panel->state = RegistrationState::Closing;
			}
			for (const auto& child : children_) {
				if (child->owner == owner) {
					child->state = RegistrationState::Closing;
				}
			}
			if (route_ != nullptr && route_->owner == owner) {
				refreshOverlay  = route_->state == RegistrationState::Active || route_->applied;
				route_->state   = RegistrationState::Closing;
				route_->applied = false;
				routeDirty_     = true;
				overlayRefresh_ = false;
			}
			closeNow = UiThreadIsCaller();
		}
		if (closeNow) {
			for (const auto& name : names) {
				NativeOp(PanelOp::Close, name);
			}
			if (refreshOverlay) {
				game_.RefreshControllerOverlay();
			}
		}
	} catch (...) {
	}
}

void PanelProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(panels_, [&](const auto& panel) { return panel->owner == owner; });
	std::erase_if(children_, [&](const auto& child) { return child->owner == owner; });
	if (route_ != nullptr && route_->owner == owner) {
		route_.reset();
		routeDirty_     = true;
		overlayRefresh_ = false;
	}
}

size_t PanelProvider::PanelCount() const {
	std::lock_guard lock(mutex_);
	return panels_.size();
}

size_t PanelProvider::PanelCount(const core::OwnerKey& owner) const {
	std::lock_guard lock(mutex_);
	return static_cast<size_t>(
		std::count_if(panels_.begin(), panels_.end(), [&](const auto& panel) { return panel->owner == owner; }));
}

size_t PanelProvider::ChildLayoutCount() const {
	std::lock_guard lock(mutex_);
	return children_.size();
}

bool PanelProvider::HasControllerRoute() const {
	std::lock_guard lock(mutex_);
	return route_ != nullptr;
}

std::string PanelProvider::ControllerRouteLabel() const {
	std::lock_guard lock(mutex_);
	return route_ != nullptr ? route_->label : std::string();
}

bool PanelProvider::ControllerRouteDirty() const {
	std::lock_guard lock(mutex_);
	return routeDirty_;
}

uint32_t PanelProvider::UiThread() const {
	std::lock_guard lock(mutex_);
	return uiThread_;
}

std::optional<std::string> PanelProvider::PanelName(RegistrationHandle handle) const {
	std::lock_guard lock(mutex_);
	auto            record = FindPanelLocked(handle);
	return record != nullptr ? std::optional<std::string>(record->fullName) : std::nullopt;
}

std::optional<RegistrationState> PanelProvider::PanelState(RegistrationHandle handle) const {
	std::lock_guard lock(mutex_);
	auto            record = FindPanelLocked(handle);
	return record != nullptr ? std::optional<RegistrationState>(record->state) : std::nullopt;
}

PanelProvider::Inspection PanelProvider::Inspect() const {
	std::lock_guard lock(mutex_);
	Inspection      out;
	for (const auto& panel : panels_) {
		InspectedPanel item {panel->owner, panel->handle, panel->thread, panel->flags, panel->state, panel->localId, panel->fullName};
		if (panel->binding) {
			item.bound     = true;
			item.page      = panel->binding->page;
			item.childName = panel->binding->childName;
		}
		out.panels.push_back(std::move(item));
	}
	for (const auto& child : children_) {
		out.children.push_back({child->owner, child->handle, child->thread, child->flags, child->stockPanel,
		                        child->state, child->localId, child->fullName});
	}
	if (route_ != nullptr) {
		out.route = InspectedRoute {route_->owner, route_->handle, route_->thread, route_->state,
		                            route_->panel != nullptr ? route_->panel->handle : 0, route_->label, route_->applied};
	}
	out.uiThread   = uiThread_;
	out.routeDirty = routeDirty_;
	return out;
}

}
