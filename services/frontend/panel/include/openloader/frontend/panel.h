#pragma once

// Panel service (ServiceId::Panel, id 4, version 1).
// Registrations are staged while the owner loads, become active when the
// owner publishes (the publishing thread is captured as the UI thread) and
// are closed on quiesce and erased on finalize. Presentation goes through
// PanelGame; the inventory page lookup used by player page grid bindings
// goes through PanelPageSource, which the Inventory service supplies.

#include <openloader/frontend/common.h>

#include <D2RLPlugin/panels.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace openloader::frontend {

// Native PanelManager commands ("OpenPanel", "ClosePanel", "TogglePanel").
enum class PanelOp : uint32_t {
	Open   = 0,
	Close  = 1,
	Toggle = 2,
};

// Presentation flags of a native panel widget.
struct PanelWidgetState {
	bool visible = false;
	bool active  = false;
};

// What the PanelManager message reported, for the open-failure log line.
struct PanelMessageReport {
	bool consumed = false;
};

// A resolved player inventory page, as produced by the Inventory service
// page resolve. Opaque to this service; forwarded to the game.
struct PanelPageGrid {
	const void* page   = nullptr;
	uint32_t    width  = 0;
	uint32_t    height = 0;
};

// Game access used by the panel service. All calls are made without the
// registry lock held, on the thread that called the service.
class PanelGame {
public:
	virtual ~PanelGame() = default;
	// The root UI object exists (the global behind).
	[[nodiscard]] virtual bool HasRootUi() noexcept = 0;
	// Finds a top-level panel widget by name.
	[[nodiscard]] virtual std::optional<PanelWidgetState> FindPanel(const std::string& name) noexcept = 0;
	// Sends a PanelManager message for the op with the panel name as text.
	virtual PanelMessageReport SendPanelMessage(PanelOp op, const std::string& name) noexcept = 0;
	// The json resource state for a logical panel name:
	// 0 not-found, 1 found, 2 invalid, anything else unknown.
	[[nodiscard]] virtual uint32_t ResourceStatus(const std::string& name) noexcept = 0;
	// Refreshes the "ControllerOverlay" widget.
	virtual void RefreshControllerOverlay() noexcept = 0;
	// Applies a page to the InventoryGridWidget child of an open panel
	//. Returns 0, 2 (bad page or
	// size), 3 (verify mismatch) or 5 (panel or child missing).
	[[nodiscard]] virtual uint32_t ApplyPlayerPageGrid(const std::string& panel, const std::string& childName,
	                                                   const PanelPageGrid& grid) noexcept = 0;
	// The InventoryGridWidget child of a visible and active panel, or null
	// (root UI, find widget, &, the search).
	[[nodiscard]] virtual const void* FindBoundGrid(const std::string& panel, const std::string& childName) noexcept = 0;
	// The grid mode byte of a grid widget. The grid apply writes 6.
	[[nodiscard]] virtual uint8_t GridMode(const void* widget) noexcept = 0;
	[[nodiscard]] virtual uint32_t ApplyGrid(void* widget, const PanelPageGrid& grid) noexcept = 0;
	[[nodiscard]] virtual bool GridAcceptsPage(const void* widget, const PanelPageGrid& page) noexcept = 0;
	[[nodiscard]] virtual bool IsStockInventoryOpen() noexcept = 0;
};

// What ClassifyGridWidget answers for a grid widget.
enum class GridWidgetClass : uint8_t {
	Native    = 0, // a stock grid; no player page panel is bound or open
	Bound     = 1, // the grid of an active panel's player page binding
	NativeWhileBound = 2, // a stock grid while some bound panel grid is open
	Orphan    = 3, // a page grid (mode 6) no active binding claims, or null
};

// The binding behind a Bound or NativeWhileBound answer: the panel owner, the bound
// page and the bound grid widget. Filled by ClassifyGridWidget:
// owner (0x10), page, grid, set.
struct GridWidgetClaim {
	core::OwnerKey                          owner;
	D2RL::Inventory::PageRegistrationHandle page = 0;
	const void*                             grid = nullptr;
	bool                                    set  = false;
};

// Inventory page lookup, owned by the Inventory service.
class PanelPageSource {
public:
	virtual ~PanelPageSource() = default;
	// Inventory page owner check: Success when the page belongs to
	// the owner, otherwise the Panels::Result to return.
	[[nodiscard]] virtual D2RL::Panels::Result CheckPageOwner(const core::OwnerKey& owner,
	                                                          D2RL::Inventory::PageRegistrationHandle page) noexcept = 0;
	// Inventory page resolve for the panel's owner. Returns the raw
	// result code; 0 fills grid.
	[[nodiscard]] virtual uint32_t ResolvePage(const core::OwnerKey& owner, D2RL::Inventory::PageRegistrationHandle page,
	                                           PanelPageGrid& grid) noexcept = 0;
};

class PanelProvider final : public ProviderBase {
public:
	static constexpr size_t MaxPerOwner = 64;   // count > 63 answers Unavailable
	static constexpr size_t MaxLocalId  = 64;
	static constexpr size_t MaxChildName = 64;
	static constexpr size_t MaxLabel    = 255;

	// pages may be null; bindings then answer Unavailable.
	PanelProvider(PanelGame& game, PanelPageSource* pages) noexcept;
	~PanelProvider() override;

	[[nodiscard]] D2RL::ServiceId Id() const noexcept override { return D2RL::ServiceId::Panel; }
	[[nodiscard]] uint32_t Version() const noexcept override { return D2RL::PanelService::AbiVersion; }
	[[nodiscard]] const void* Table() const noexcept override;

	bool PublishOwner(const core::OwnerKey& owner) noexcept override;
	void QuiesceOwner(const core::OwnerKey& owner) noexcept override;
	void FinalizeOwner(const core::OwnerKey& owner) noexcept override;

	using Result = D2RL::Panels::Result;

	// Service entry points (the static table forwards here).
	Result RegisterPanel(const D2RL::PluginContext* context, const D2RL::Panels::PanelRegistration* registration,
	                     D2RL::Panels::RegistrationHandle* handle) noexcept;
	Result UnregisterPanel(const D2RL::PluginContext* context, D2RL::Panels::RegistrationHandle handle) noexcept;
	Result GetPanelInfo(const D2RL::PluginContext* context, D2RL::Panels::RegistrationHandle handle,
	                    D2RL::Panels::PanelInfo* info) noexcept;
	Result Present(const D2RL::PluginContext* context, D2RL::Panels::RegistrationHandle handle, PanelOp op) noexcept;
	Result BindPlayerPageGrid(const D2RL::PluginContext* context,
	                          const D2RL::Panels::PlayerPageGridBinding* binding) noexcept;
	Result RegisterChildLayout(const D2RL::PluginContext* context,
	                           const D2RL::Panels::ChildLayoutRegistration* registration,
	                           D2RL::Panels::ChildLayoutHandle* handle) noexcept;
	Result UnregisterChildLayout(const D2RL::PluginContext* context, D2RL::Panels::ChildLayoutHandle handle) noexcept;
	Result RegisterControllerRoute(const D2RL::PluginContext* context,
	                               const D2RL::Panels::ControllerRouteRegistration* registration,
	                               D2RL::Panels::ControllerRouteHandle* handle) noexcept;
	Result UnregisterControllerRoute(const D2RL::PluginContext* context,
	                                 D2RL::Panels::ControllerRouteHandle handle) noexcept;

	// Classifies a grid widget against the active panels with a
	// player page binding, in registration order. claim is filled for Bound
	// (the matching panel) and NativeWhileBound (the first panel with an open grid).
	[[nodiscard]] GridWidgetClass ClassifyGridWidget(const void* widget, GridWidgetClaim* claim) noexcept;
	[[nodiscard]] uint32_t ApplyGrid(void* widget, const PanelPageGrid& grid) noexcept;
	[[nodiscard]] bool GridAcceptsPage(const void* widget, const PanelPageGrid& page) noexcept;
	[[nodiscard]] bool PlayerPageOpenWithStockInventory() noexcept;
	struct ControllerRouteSnapshot {
		uint32_t    placement = 0;
		uint32_t    flags     = 0;
		std::string panelName;
		std::string labelKey;
		bool        dirty     = false;
		bool        applied   = false;
		bool        active    = false;
	};

	[[nodiscard]] bool VisitActiveChildLayouts(uint32_t stockPanel, bool controllerLayout,
	                                           void (*visitor)(const char* fullName, void* userData),
	                                           void* userData) const noexcept;
	[[nodiscard]] bool VisitControllerRoutes(bool clearDirty,
	                                         void (*visitor)(const ControllerRouteSnapshot& route, void* userData),
	                                         void* userData) noexcept;
	[[nodiscard]] bool SetControllerRouteActive(bool active) noexcept;

	// Inspection for tests and diagnostics.
	[[nodiscard]] size_t PanelCount() const;
	[[nodiscard]] size_t PanelCount(const core::OwnerKey& owner) const;
	[[nodiscard]] size_t ChildLayoutCount() const;
	[[nodiscard]] bool HasControllerRoute() const;
	[[nodiscard]] std::string ControllerRouteLabel() const;
	[[nodiscard]] bool ControllerRouteDirty() const;
	[[nodiscard]] uint32_t UiThread() const;
	[[nodiscard]] std::optional<std::string> PanelName(D2RL::Panels::RegistrationHandle handle) const;
	[[nodiscard]] std::optional<D2RL::Panels::RegistrationState> PanelState(D2RL::Panels::RegistrationHandle handle) const;

	// A copy of the whole registry, in registration order.
	struct InspectedPanel {
		core::OwnerKey                  owner;
		uint64_t                        handle = 0;
		uint32_t                        thread = 0;
		uint32_t                        flags  = 0;
		D2RL::Panels::RegistrationState state  = D2RL::Panels::RegistrationState::Unknown;
		std::string                     localId;
		std::string                     fullName;
		bool                            bound = false;
		uint64_t                        page  = 0;
		std::string                     childName;
	};
	struct InspectedChild {
		core::OwnerKey                  owner;
		uint64_t                        handle     = 0;
		uint32_t                        thread     = 0;
		uint32_t                        flags      = 0;
		uint32_t                        stockPanel = 0;
		D2RL::Panels::RegistrationState state      = D2RL::Panels::RegistrationState::Unknown;
		std::string                     localId;
		std::string                     fullName;
	};
	struct InspectedRoute {
		core::OwnerKey                  owner;
		uint64_t                        handle = 0;
		uint32_t                        thread = 0;
		D2RL::Panels::RegistrationState state  = D2RL::Panels::RegistrationState::Unknown;
		uint64_t                        panel  = 0;
		std::string                     label;
		bool                            applied = false;
	};
	struct Inspection {
		std::vector<InspectedPanel>   panels;
		std::vector<InspectedChild>   children;
		std::optional<InspectedRoute> route;
		uint32_t                      uiThread   = 0;
		bool                          routeDirty = false;
	};
	[[nodiscard]] Inspection Inspect() const;

protected:
	void OnAttach() noexcept override;
	void OnDetach() noexcept override;

private:
	struct Binding {
		D2RL::Inventory::PageRegistrationHandle page = 0;
		std::string                             childName;
	};

	struct PanelRecord {
		core::OwnerKey                   owner;
		uint64_t                         handle = 0;
		uint32_t                         thread = 0;
		uint32_t                         flags  = 0;
		D2RL::Panels::RegistrationState  state  = D2RL::Panels::RegistrationState::Staged;
		std::string                      localId;
		std::string                      fullName;
		std::optional<Binding>           binding;
	};

	struct ChildRecord {
		core::OwnerKey                  owner;
		uint64_t                        handle     = 0;
		uint32_t                        thread     = 0;
		uint32_t                        flags      = 0;
		uint32_t                        stockPanel = 0;
		D2RL::Panels::RegistrationState state      = D2RL::Panels::RegistrationState::Staged;
		std::string                     localId;
		std::string                     fullName;
	};

	struct RouteRecord {
		core::OwnerKey                  owner;
		uint64_t                        handle    = 0;
		uint32_t                        thread    = 0;
		uint32_t                        placement = 0;
		uint32_t                        flags     = 0;
		D2RL::Panels::RegistrationState state     = D2RL::Panels::RegistrationState::Staged;
		std::shared_ptr<PanelRecord>    panel;
		std::string                     label;
		bool                            applied   = false;
	};

	std::shared_ptr<PanelRecord> FindPanelLocked(uint64_t handle) const;
	bool UiThreadIsCaller() const;
	Result NativeOp(PanelOp op, const std::string& name) noexcept;
	bool RestoreCompanion(const std::string& name) noexcept;
	void RestoreCompanionAndRefresh(const std::string& name) noexcept;
	Result ApplyGridBinding(uint64_t handle) noexcept;

	PanelGame&       game_;
	PanelPageSource* pages_;

	mutable std::mutex                        mutex_;
	std::vector<std::shared_ptr<PanelRecord>> panels_;
	std::vector<std::shared_ptr<ChildRecord>> children_;
	std::shared_ptr<RouteRecord>              route_;
	uint32_t                                  uiThread_       = 0;
	bool                                      routeDirty_     = false;
	bool                                      overlayRefresh_ = false;
	HandleCounter                             panelHandles_;
	HandleCounter                             childHandles_;
	HandleCounter                             routeHandles_;
};

}
