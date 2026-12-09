/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Stash UI service (OL_SERVICE_STASH_UI, id 1100, client v1.1).
//
// Serves <openloader/client/stash_ui.h> over the host's ol_stash_ui_backend:
// plugin stash tabs [SH-01], grid binding [SH-05], stash navigation [SH-06],
// all-page iteration [SH-12] and the belt [IT-20]. Presentation only:
// nothing here moves or writes an item.
//
// The core keeps plugin ownership and handles; the host gets ids. Item
// handles are the units service's ol_unit handles, reached through a
// StashUnitMapper the composer binds; plugin grid widgets are the v1 UI
// service's ol_widget handles, reached through a StashWidgetResolver.
//
// Availability: without a bound backend every table call answers
// OL_ERR_UNAVAILABLE; with a backend whose slot is NULL (or past its
// structSize) the call answers OL_ERR_UNSUPPORTED. Calls that return items
// answer OL_ERR_UNAVAILABLE while no StashUnitMapper is bound.
//
// Locking: one std::mutex guards the records. No backend function, event
// sink or mapper is called while it is held, so a backend that calls the
// core hooks inline, or an event handler that calls back into the table,
// cannot deadlock.
#pragma once

#include <openloader/client/stash_ui.h>
#include <openloader/host/backend/stash_ui.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openloader::stash_ui {

// Maps (type, id) unit pairs to client_world.h ol_unit handles (the units
// service's handle registry). Called without the service lock held.
class StashUnitMapper {
public:
    virtual ~StashUnitMapper() = default;
    // 0 when the unit cannot be given a handle.
    [[nodiscard]] virtual uint64_t toHandle(ol_unit_ref unit) noexcept = 0;
    // false for an unknown or stale handle.
    [[nodiscard]] virtual bool fromHandle(uint64_t handle, ol_unit_ref& out) noexcept = 0;
};

// Resolves a plugin ol_widget handle (v1 UI service) to the host widget id.
class StashWidgetResolver {
public:
    virtual ~StashWidgetResolver() = default;
    [[nodiscard]] virtual bool widgetHostId(uint64_t widgetHandle, uint64_t& outHostId) noexcept = 0;
};

// Delivers the service's events (OL_EVENT_STASH_TAB_SELECTED,
// OL_EVENT_STASH_PAGE_CHANGED, OL_EVENT_BELT_CHANGED) to subscribers.
// Called without the service lock held; header.sequence is left 0 for the
// core to stamp.
class StashEventSink {
public:
    virtual ~StashEventSink() = default;
    virtual void raise(const ol_event* event) noexcept = 0;
};

class StashUiService {
public:
    StashUiService();
    ~StashUiService();
    StashUiService(const StashUiService&) = delete;
    StashUiService& operator=(const StashUiService&) = delete;

    // ---- composition (attach thread) ----------------------------------------

    // Bind the host backend (NULL unbinds). Calls backend->bindCore with this
    // service's core hooks. OL_ERR_BAD_STRUCT_SIZE for a backend whose
    // structSize does not reach bindCore, OL_ERR_INVALID_ARG for a non-zero
    // reserved field; the bindCore result otherwise.
    ol_result Bind(const ol_stash_ui_backend* backend, void* userData) noexcept;
    void Unbind() noexcept;
    [[nodiscard]] bool Bound() const noexcept;

    void SetUnitMapper(StashUnitMapper* mapper) noexcept;
    void SetWidgetResolver(StashWidgetResolver* resolver) noexcept;
    void SetEventSink(StashEventSink* sink) noexcept;
    // UI-thread calls from another thread answer OL_ERR_WRONG_THREAD once a
    // UI thread is set (default: unset, no check).
    void SetUiThread(std::thread::id id) noexcept;

    // Make this the instance the plugin table's entries reach (process-wide;
    // the table answers OL_ERR_UNAVAILABLE while none is installed).
    void Install() noexcept;
    void Uninstall() noexcept;

    [[nodiscard]] const ol_stash_ui_api* Table() const noexcept { return &table_; }

    // Removes the plugin's tabs and grid bindings, newest first.
    void OnPluginUnload(ol_plugin plugin) noexcept;

    [[nodiscard]] size_t TabCount() const noexcept;
    [[nodiscard]] size_t BindingCount() const noexcept;

    // ---- the plugin table ----------------------------------------------------

    ol_result RegisterTab(ol_plugin self, const ol_stash_tab_desc* desc, ol_stash_tab* outTab) noexcept;
    ol_result RemoveTab(ol_plugin self, ol_stash_tab tab) noexcept;
    ol_result SetTabLabel(ol_plugin self, ol_stash_tab tab, const char* label) noexcept;
    ol_result SetTabHidden(ol_plugin self, ol_stash_tab tab, int32_t hidden) noexcept;
    ol_result EnumTabs(ol_plugin self, ol_stash_tab_info* out, uint32_t capacity, uint32_t* outCount) noexcept;
    ol_result GetActiveTab(ol_plugin self, ol_stash_tab_info* out) noexcept;
    ol_result SelectTab(ol_plugin self, uint32_t kind, uint32_t index) noexcept;
    ol_result FlashTab(ol_plugin self, uint32_t kind, uint32_t index, ol_color color, uint32_t durationMs) noexcept;
    ol_result BindGrid(ol_plugin self, const ol_grid_binding_desc* desc, ol_grid_binding* outBinding) noexcept;
    ol_result UnbindGrid(ol_plugin self, ol_grid_binding binding) noexcept;
    ol_result EnumPages(ol_plugin self, uint32_t location, uint32_t* out, uint32_t capacity,
                        uint32_t* outCount) noexcept;
    ol_result EnumPageItems(ol_plugin self, uint32_t location, uint32_t page, ol_unit* out, uint32_t capacity,
                            uint32_t* outCount) noexcept;
    ol_result GetBeltLayout(ol_plugin self, ol_belt_layout* out) noexcept;
    ol_result RouteToBelt(ol_plugin self, ol_unit item, uint32_t* outColumn, uint32_t* outRow) noexcept;

    // ---- core hooks (called by the host) ------------------------------------

    void OnTabSelected(uint32_t kind, uint32_t index, uint64_t tabId) noexcept;
    void OnPageChanged(uint32_t location, uint32_t page) noexcept;
    void OnBeltChanged(uint32_t change, uint32_t column, uint32_t row, ol_unit_ref item) noexcept;

private:
    struct TabRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        uint64_t tabId = 0;
        uint32_t pageId = 0;
        uint32_t flags = 0;
        std::string name;
        std::string label;
    };
    struct BindingRecord {
        uint64_t handle = 0;
        uint64_t owner = 0;
        uint64_t bindingId = 0;
    };
    // A consistent copy of what a call needs, taken under the lock.
    struct Snapshot {
        bool bound = false;
        ol_stash_ui_backend be {}; // zero past the host's structSize
        void* userData = nullptr;
        StashUnitMapper* mapper = nullptr;
        StashWidgetResolver* widgets = nullptr;
        StashEventSink* events = nullptr;
    };

    [[nodiscard]] Snapshot Take() const;
    [[nodiscard]] bool OnUiThread() const noexcept;
    [[nodiscard]] uint64_t HandleForTabId(uint64_t tabId) const;
    void ConvertTab(const ol_stash_ui_be_tab& in, ol_stash_tab_info& out) const;
    ol_result FetchTabs(const Snapshot& s, std::vector<ol_stash_ui_be_tab>& out) noexcept;

    mutable std::mutex mutex_;
    bool bound_ = false;
    ol_stash_ui_backend backend_ {};
    void* userData_ = nullptr;
    StashUnitMapper* mapper_ = nullptr;
    StashWidgetResolver* widgets_ = nullptr;
    StashEventSink* events_ = nullptr;
    std::thread::id uiThread_ {};
    std::vector<TabRecord> tabs_;
    std::vector<BindingRecord> bindings_;
    uint64_t nextHandle_ = 1;
    ol_stash_ui_core_hooks hooks_ {};
    ol_stash_ui_api table_ {};
};

} // namespace openloader::stash_ui
