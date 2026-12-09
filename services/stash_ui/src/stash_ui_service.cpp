/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Stash UI service: see stash_ui_service.h.
#include <openloader/stash_ui/stash_ui_service.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <new>

namespace openloader::stash_ui {

namespace {

std::atomic<StashUiService*> g_current {nullptr};

constexpr uint32_t kMinStructSize = 4;
constexpr uint32_t kStockPanelFirst = OL_STOCK_PANEL_INVENTORY;
constexpr uint32_t kStockPanelLast = OL_STOCK_PANEL_HUD;
// Host enumerations are re-queried when they grow between the size query
// and the fill; past this many attempts the call reports OL_ERR_BUSY.
constexpr int kEnumAttempts = 4;

bool validTabKind(uint32_t kind) noexcept {
    return kind >= OL_STASH_TAB_PERSONAL && kind <= OL_STASH_TAB_EXTRA;
}

bool validItemLocation(uint32_t location) noexcept {
    return location >= OL_ITEM_LOC_GROUND && location <= OL_ITEM_LOC_CUSTOM;
}

bool pageLocation(uint32_t location) noexcept {
    return location == OL_ITEM_LOC_STASH || location == OL_ITEM_LOC_SHARED_STASH ||
           location == OL_ITEM_LOC_CUSTOM;
}

constexpr uint32_t kTabFlags =
    OL_STASH_TAB_FLAG_HIDDEN | OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT | OL_STASH_TAB_FLAG_SHARED;

// Copies one output struct, honouring the caller's structSize: at most
// min(out->structSize, sizeof(T)) bytes are written and structSize reports
// how many.
template <class T>
ol_result copyStructOut(T* out, T value) noexcept {
    const uint32_t size = out->structSize;
    const uint32_t n = std::min<uint32_t>(size, static_cast<uint32_t>(sizeof(T)));
    value.structSize = n;
    std::memcpy(static_cast<void*>(out), &value, n);
    return OL_OK;
}

ol_result checkStructOut(const void* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t size = 0;
    std::memcpy(&size, out, sizeof(size));
    return size < kMinStructSize ? OL_ERR_BAD_STRUCT_SIZE : OL_OK;
}

// Array copy-out argument check: outCount required, out may be NULL only
// for a size query, element 0's structSize is the stride.
template <class T>
ol_result checkArrayOut(const T* out, uint32_t capacity, const uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    if (capacity > 0 && out->structSize < kMinStructSize) return OL_ERR_BAD_STRUCT_SIZE;
    return OL_OK;
}

template <class T>
ol_result copyArrayOut(T* out, uint32_t capacity, uint32_t* outCount, const std::vector<T>& items) noexcept {
    const uint32_t total = static_cast<uint32_t>(items.size());
    const uint32_t n = std::min(capacity, total);
    if (n > 0) {
        const uint32_t stride = out->structSize;
        const uint32_t bytes = std::min<uint32_t>(stride, static_cast<uint32_t>(sizeof(T)));
        auto* base = reinterpret_cast<unsigned char*>(out);
        for (uint32_t i = 0; i < n; ++i) {
            T value = items[i];
            value.structSize = bytes;
            std::memcpy(base + static_cast<size_t>(i) * stride, &value, bytes);
        }
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

void copyLabel(char (&dst)[64], const char* src) noexcept {
    std::memset(dst, 0, sizeof(dst));
    if (src == nullptr) return;
    size_t n = 0;
    while (n + 1 < sizeof(dst) && src[n] != '\0') ++n;
    // Never cut a UTF-8 sequence in half.
    while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0u) == 0x80u) --n;
    std::memcpy(dst, src, n);
}

// Every entry: no exception crosses the ABI.
template <class F>
ol_result guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const std::bad_alloc&) {
        return OL_ERR_LIMIT;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

StashUiService* current() noexcept { return g_current.load(std::memory_order_acquire); }

// ---- plugin table entries -------------------------------------------------

ol_result OL_CALL RegisterTabEntry(ol_plugin s, const ol_stash_tab_desc* d, ol_stash_tab* o) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->RegisterTab(s, d, o) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL RemoveTabEntry(ol_plugin s, ol_stash_tab t) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->RemoveTab(s, t) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL SetTabLabelEntry(ol_plugin s, ol_stash_tab t, const char* l) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->SetTabLabel(s, t, l) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL SetTabHiddenEntry(ol_plugin s, ol_stash_tab t, int32_t h) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->SetTabHidden(s, t, h) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL EnumTabsEntry(ol_plugin s, ol_stash_tab_info* o, uint32_t cap, uint32_t* n) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->EnumTabs(s, o, cap, n) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL GetActiveTabEntry(ol_plugin s, ol_stash_tab_info* o) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->GetActiveTab(s, o) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL SelectTabEntry(ol_plugin s, uint32_t k, uint32_t i) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->SelectTab(s, k, i) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL FlashTabEntry(ol_plugin s, uint32_t k, uint32_t i, ol_color col, uint32_t ms) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->FlashTab(s, k, i, col, ms) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL BindGridEntry(ol_plugin s, const ol_grid_binding_desc* d, ol_grid_binding* o) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->BindGrid(s, d, o) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL UnbindGridEntry(ol_plugin s, ol_grid_binding b) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->UnbindGrid(s, b) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL EnumPagesEntry(ol_plugin s, uint32_t loc, uint32_t* o, uint32_t cap, uint32_t* n) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->EnumPages(s, loc, o, cap, n) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL EnumPageItemsEntry(ol_plugin s, uint32_t loc, uint32_t page, ol_unit* o, uint32_t cap,
                                     uint32_t* n) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->EnumPageItems(s, loc, page, o, cap, n) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL GetBeltLayoutEntry(ol_plugin s, ol_belt_layout* o) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->GetBeltLayout(s, o) : OL_ERR_UNAVAILABLE;
}
ol_result OL_CALL RouteToBeltEntry(ol_plugin s, ol_unit item, uint32_t* col, uint32_t* row) OL_NOEXCEPT_TYPE {
    auto* c = current();
    return c ? c->RouteToBelt(s, item, col, row) : OL_ERR_UNAVAILABLE;
}

// ---- core hooks -------------------------------------------------------------

void OL_CALL TabSelectedHook(uint32_t kind, uint32_t index, uint64_t tabId, void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx != nullptr) static_cast<StashUiService*>(ctx)->OnTabSelected(kind, index, tabId);
}
void OL_CALL PageChangedHook(uint32_t location, uint32_t page, void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx != nullptr) static_cast<StashUiService*>(ctx)->OnPageChanged(location, page);
}
void OL_CALL BeltChangedHook(uint32_t change, uint32_t column, uint32_t row, ol_unit_ref item,
                             void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx != nullptr) static_cast<StashUiService*>(ctx)->OnBeltChanged(change, column, row, item);
}

} // namespace

// ---- construction and composition ---------------------------------------------

StashUiService::StashUiService() {
    table_.structSize = OL_STASH_UI_API_V1_SIZE;
    table_.version = OL_STASH_UI_VERSION;
    table_.registerTab = RegisterTabEntry;
    table_.removeTab = RemoveTabEntry;
    table_.setTabLabel = SetTabLabelEntry;
    table_.setTabHidden = SetTabHiddenEntry;
    table_.enumTabs = EnumTabsEntry;
    table_.getActiveTab = GetActiveTabEntry;
    table_.selectTab = SelectTabEntry;
    table_.flashTab = FlashTabEntry;
    table_.bindGrid = BindGridEntry;
    table_.unbindGrid = UnbindGridEntry;
    table_.enumPages = EnumPagesEntry;
    table_.enumPageItems = EnumPageItemsEntry;
    table_.getBeltLayout = GetBeltLayoutEntry;
    table_.routeToBelt = RouteToBeltEntry;

    hooks_.structSize = OL_STASH_UI_CORE_HOOKS_V1_SIZE;
    hooks_.tabSelected = TabSelectedHook;
    hooks_.pageChanged = PageChangedHook;
    hooks_.beltChanged = BeltChangedHook;
}

StashUiService::~StashUiService() {
    Uninstall();
}

ol_result StashUiService::Bind(const ol_stash_ui_backend* backend, void* userData) noexcept {
    if (backend == nullptr) {
        Unbind();
        return OL_OK;
    }
    constexpr uint32_t kMinBackend =
        static_cast<uint32_t>(offsetof(ol_stash_ui_backend, bindCore) + sizeof(void (*)(void)));
    if (backend->structSize < kMinBackend) return OL_ERR_BAD_STRUCT_SIZE;
    if (backend->reserved != 0) return OL_ERR_INVALID_ARG;

    ol_stash_ui_backend copy {};
    std::memcpy(&copy, backend, std::min<size_t>(backend->structSize, sizeof(copy)));
    copy.structSize = std::min<uint32_t>(backend->structSize, static_cast<uint32_t>(sizeof(copy)));

    if (copy.bindCore != nullptr) {
        const int32_t rc = copy.bindCore(&hooks_, this, userData);
        if (rc != OL_OK) return rc;
    }
    std::lock_guard lock(mutex_);
    backend_ = copy;
    userData_ = userData;
    bound_ = true;
    return OL_OK;
}

void StashUiService::Unbind() noexcept {
    std::lock_guard lock(mutex_);
    backend_ = ol_stash_ui_backend {};
    userData_ = nullptr;
    bound_ = false;
}

bool StashUiService::Bound() const noexcept {
    std::lock_guard lock(mutex_);
    return bound_;
}

void StashUiService::SetUnitMapper(StashUnitMapper* mapper) noexcept {
    std::lock_guard lock(mutex_);
    mapper_ = mapper;
}

void StashUiService::SetWidgetResolver(StashWidgetResolver* resolver) noexcept {
    std::lock_guard lock(mutex_);
    widgets_ = resolver;
}

void StashUiService::SetEventSink(StashEventSink* sink) noexcept {
    std::lock_guard lock(mutex_);
    events_ = sink;
}

void StashUiService::SetUiThread(std::thread::id id) noexcept {
    std::lock_guard lock(mutex_);
    uiThread_ = id;
}

void StashUiService::Install() noexcept { g_current.store(this, std::memory_order_release); }

void StashUiService::Uninstall() noexcept {
    StashUiService* expected = this;
    g_current.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

size_t StashUiService::TabCount() const noexcept {
    std::lock_guard lock(mutex_);
    return tabs_.size();
}

size_t StashUiService::BindingCount() const noexcept {
    std::lock_guard lock(mutex_);
    return bindings_.size();
}

StashUiService::Snapshot StashUiService::Take() const {
    std::lock_guard lock(mutex_);
    Snapshot s;
    s.bound = bound_;
    s.be = backend_;
    s.userData = userData_;
    s.mapper = mapper_;
    s.widgets = widgets_;
    s.events = events_;
    return s;
}

bool StashUiService::OnUiThread() const noexcept {
    std::lock_guard lock(mutex_);
    return uiThread_ == std::thread::id {} || uiThread_ == std::this_thread::get_id();
}

uint64_t StashUiService::HandleForTabId(uint64_t tabId) const {
    if (tabId == 0) return 0;
    std::lock_guard lock(mutex_);
    for (const auto& t : tabs_) {
        if (t.tabId == tabId) return t.handle;
    }
    return 0;
}

void StashUiService::ConvertTab(const ol_stash_ui_be_tab& in, ol_stash_tab_info& out) const {
    out = ol_stash_tab_info {};
    out.structSize = sizeof(ol_stash_tab_info);
    out.kind = in.kind;
    out.index = in.index;
    out.pageCount = in.pageCount;
    out.itemCount = in.itemCount;
    out.flags = in.flags;
    out.tab.value = in.kind == OL_STASH_TAB_PLUGIN ? HandleForTabId(in.tabId) : 0;
    char label[sizeof(in.label) + 1] {};
    std::memcpy(label, in.label, sizeof(in.label));
    copyLabel(out.label, label);
}

ol_result StashUiService::FetchTabs(const Snapshot& s, std::vector<ol_stash_ui_be_tab>& out) noexcept {
    return guarded([&]() -> ol_result {
        uint32_t want = 0;
        int32_t rc = s.be.enumTabs(nullptr, 0, &want, s.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        for (int attempt = 0; attempt < kEnumAttempts; ++attempt) {
            out.assign(want, ol_stash_ui_be_tab {});
            for (auto& t : out) t.structSize = sizeof(ol_stash_ui_be_tab);
            uint32_t got = 0;
            rc = s.be.enumTabs(out.empty() ? nullptr : out.data(), want, &got, s.userData);
            if (rc == OL_OK) {
                out.resize(std::min(got, want));
                return OL_OK;
            }
            if (rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
            want = got;
        }
        return OL_ERR_BUSY;
    });
}

// ---- tabs [SH-01] ---------------------------------------------------------------

ol_result StashUiService::RegisterTab(ol_plugin self, const ol_stash_tab_desc* desc, ol_stash_tab* outTab) noexcept {
    if (desc == nullptr || outTab == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_STASH_TAB_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->name == nullptr || desc->name[0] == '\0' || desc->label == nullptr) return OL_ERR_INVALID_ARG;
    if ((desc->flags & ~kTabFlags) != 0 || desc->reserved != 0) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.addTab == nullptr) return OL_ERR_UNSUPPORTED;
        std::string name = desc->name;
        std::string label = desc->label;
        {
            std::lock_guard lock(mutex_);
            for (const auto& t : tabs_) {
                if (t.name == name) return OL_ERR_CONFLICT;
                if (t.pageId == desc->pageId) return OL_ERR_CONFLICT;
            }
        }
        // The host gets a copy whose strings stay valid for the call.
        ol_stash_tab_desc copy {};
        std::memcpy(&copy, desc, OL_STASH_TAB_DESC_V1_SIZE);
        copy.structSize = OL_STASH_TAB_DESC_V1_SIZE;
        copy.name = name.c_str();
        copy.label = label.c_str();
        uint64_t tabId = 0;
        const int32_t rc = s.be.addTab(&copy, &tabId, s.userData);
        if (rc != OL_OK) return rc;
        if (tabId == 0) return OL_ERR_INTERNAL;

        std::unique_lock lock(mutex_);
        for (const auto& t : tabs_) {
            if (t.name == name || t.pageId == desc->pageId) {
                // Lost a race with a re-entrant registration of the same name.
                lock.unlock();
                if (s.be.removeTab != nullptr) s.be.removeTab(tabId, s.userData);
                return OL_ERR_CONFLICT;
            }
        }
        TabRecord rec;
        rec.handle = nextHandle_++;
        rec.owner = self.value;
        rec.tabId = tabId;
        rec.pageId = desc->pageId;
        rec.flags = desc->flags;
        rec.name = std::move(name);
        rec.label = std::move(label);
        tabs_.push_back(std::move(rec));
        outTab->value = tabs_.back().handle;
        return OL_OK;
    });
}

ol_result StashUiService::RemoveTab(ol_plugin self, ol_stash_tab tab) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        uint64_t tabId = 0;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const TabRecord& t) { return t.handle == tab.value; });
            if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            tabId = it->tabId;
            tabs_.erase(it);
        }
        // The record is gone either way: items on the page stay where they are.
        if (s.bound && s.be.removeTab != nullptr) s.be.removeTab(tabId, s.userData);
        return OL_OK;
    });
}

ol_result StashUiService::SetTabLabel(ol_plugin self, ol_stash_tab tab, const char* label) noexcept {
    if (label == nullptr) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        uint64_t tabId = 0;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const TabRecord& t) { return t.handle == tab.value; });
            if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            tabId = it->tabId;
        }
        if (s.be.setTabLabel == nullptr) return OL_ERR_UNSUPPORTED;
        std::string text = label;
        const int32_t rc = s.be.setTabLabel(tabId, text.c_str(), s.userData);
        if (rc != OL_OK) return rc;
        std::lock_guard lock(mutex_);
        for (auto& t : tabs_) {
            if (t.handle == tab.value) t.label = std::move(text);
        }
        return OL_OK;
    });
}

ol_result StashUiService::SetTabHidden(ol_plugin self, ol_stash_tab tab, int32_t hidden) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        uint64_t tabId = 0;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const TabRecord& t) { return t.handle == tab.value; });
            if (it == tabs_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            tabId = it->tabId;
        }
        if (s.be.setTabHidden == nullptr) return OL_ERR_UNSUPPORTED;
        const int32_t rc = s.be.setTabHidden(tabId, hidden != 0 ? 1 : 0, s.userData);
        if (rc != OL_OK) return rc;
        std::lock_guard lock(mutex_);
        for (auto& t : tabs_) {
            if (t.handle != tab.value) continue;
            if (hidden != 0) t.flags |= OL_STASH_TAB_FLAG_HIDDEN;
            else t.flags &= ~OL_STASH_TAB_FLAG_HIDDEN;
        }
        return OL_OK;
    });
}

// ---- navigation [SH-06] ------------------------------------------------------------

ol_result StashUiService::EnumTabs(ol_plugin /*self*/, ol_stash_tab_info* out, uint32_t capacity,
                                   uint32_t* outCount) noexcept {
    if (const ol_result rc = checkArrayOut(out, capacity, outCount); rc != OL_OK) return rc;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.enumTabs == nullptr) return OL_ERR_UNSUPPORTED;
        std::vector<ol_stash_ui_be_tab> raw;
        if (const ol_result rc = FetchTabs(s, raw); rc != OL_OK) return rc;
        std::vector<ol_stash_tab_info> infos(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) ConvertTab(raw[i], infos[i]);
        return copyArrayOut(out, capacity, outCount, infos);
    });
}

ol_result StashUiService::GetActiveTab(ol_plugin /*self*/, ol_stash_tab_info* out) noexcept {
    if (const ol_result rc = checkStructOut(out); rc != OL_OK) return rc;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.getActiveTab == nullptr) return OL_ERR_UNSUPPORTED;
        ol_stash_ui_be_tab raw {};
        raw.structSize = sizeof(raw);
        const int32_t rc = s.be.getActiveTab(&raw, s.userData);
        if (rc != OL_OK) return rc;
        ol_stash_tab_info info {};
        ConvertTab(raw, info);
        return copyStructOut(out, info);
    });
}

ol_result StashUiService::SelectTab(ol_plugin /*self*/, uint32_t kind, uint32_t index) noexcept {
    if (!validTabKind(kind)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.selectTab == nullptr) return OL_ERR_UNSUPPORTED;
    return s.be.selectTab(kind, index, s.userData);
}

ol_result StashUiService::FlashTab(ol_plugin /*self*/, uint32_t kind, uint32_t index, ol_color color,
                                   uint32_t durationMs) noexcept {
    if (!validTabKind(kind)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.flashTab == nullptr) return OL_ERR_UNSUPPORTED;
    return s.be.flashTab(kind, index, color, durationMs, s.userData);
}

// ---- grid binding [SH-05] ----------------------------------------------------------

ol_result StashUiService::BindGrid(ol_plugin self, const ol_grid_binding_desc* desc,
                                   ol_grid_binding* outBinding) noexcept {
    if (desc == nullptr || outBinding == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_GRID_BINDING_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (!validItemLocation(desc->location)) return OL_ERR_INVALID_ARG;
    if (desc->stockPanel == 0) {
        if (desc->widget.value == 0 || desc->gridPath != nullptr) return OL_ERR_INVALID_ARG;
    } else {
        if (desc->stockPanel < kStockPanelFirst || desc->stockPanel > kStockPanelLast) return OL_ERR_INVALID_ARG;
        if (desc->gridPath == nullptr || desc->gridPath[0] == '\0' || desc->widget.value != 0) return OL_ERR_INVALID_ARG;
    }
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.bindGrid == nullptr) return OL_ERR_UNSUPPORTED;
        uint64_t widgetId = 0;
        if (desc->stockPanel == 0) {
            if (s.widgets == nullptr) return OL_ERR_UNAVAILABLE;
            if (!s.widgets->widgetHostId(desc->widget.value, widgetId) || widgetId == 0) return OL_ERR_STALE_HANDLE;
        }
        std::string gridPath = desc->gridPath != nullptr ? desc->gridPath : "";
        ol_stash_ui_be_binding be {};
        be.structSize = sizeof(be);
        be.location = desc->location;
        be.page = desc->page;
        be.stockPanel = desc->stockPanel;
        be.widgetId = widgetId;
        be.gridPath = desc->gridPath != nullptr ? gridPath.c_str() : nullptr;
        be.cellX = desc->cellX;
        be.cellY = desc->cellY;
        be.cellWidth = desc->cellWidth;
        be.cellHeight = desc->cellHeight;
        be.pageOffsetX = desc->pageOffsetX;
        be.pageOffsetY = desc->pageOffsetY;
        uint64_t bindingId = 0;
        const int32_t rc = s.be.bindGrid(&be, &bindingId, s.userData);
        if (rc != OL_OK) return rc;
        std::lock_guard lock(mutex_);
        BindingRecord rec;
        rec.handle = nextHandle_++;
        rec.owner = self.value;
        rec.bindingId = bindingId;
        bindings_.push_back(rec);
        outBinding->value = rec.handle;
        return OL_OK;
    });
}

ol_result StashUiService::UnbindGrid(ol_plugin self, ol_grid_binding binding) noexcept {
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        uint64_t bindingId = 0;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(bindings_.begin(), bindings_.end(),
                                   [&](const BindingRecord& b) { return b.handle == binding.value; });
            if (it == bindings_.end()) return OL_ERR_STALE_HANDLE;
            if (it->owner != self.value) return OL_ERR_DENIED;
            bindingId = it->bindingId;
            bindings_.erase(it);
        }
        if (s.bound && s.be.unbindGrid != nullptr) s.be.unbindGrid(bindingId, s.userData);
        return OL_OK;
    });
}

// ---- all pages [SH-12] -------------------------------------------------------------

ol_result StashUiService::EnumPages(ol_plugin /*self*/, uint32_t location, uint32_t* out, uint32_t capacity,
                                    uint32_t* outCount) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (!pageLocation(location)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.enumPages == nullptr) return OL_ERR_UNSUPPORTED;
        // Through a buffer of the service's own, so a host that reports a
        // larger count than it wrote never leaves the caller half-filled.
        std::vector<uint32_t> pages;
        uint32_t want = 0;
        int32_t rc = s.be.enumPages(location, nullptr, 0, &want, s.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        bool done = false;
        for (int attempt = 0; attempt < kEnumAttempts && !done; ++attempt) {
            pages.assign(want, 0);
            uint32_t got = 0;
            rc = s.be.enumPages(location, pages.empty() ? nullptr : pages.data(), want, &got, s.userData);
            if (rc == OL_OK) {
                pages.resize(std::min(got, want));
                done = true;
            } else if (rc == OL_ERR_BUFFER_TOO_SMALL) {
                want = got;
            } else {
                return rc;
            }
        }
        if (!done) return OL_ERR_BUSY;
        const uint32_t total = static_cast<uint32_t>(pages.size());
        const uint32_t n = std::min(total, capacity);
        if (n > 0) std::memcpy(out, pages.data(), n * sizeof(uint32_t));
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    });
}

ol_result StashUiService::EnumPageItems(ol_plugin /*self*/, uint32_t location, uint32_t page, ol_unit* out,
                                        uint32_t capacity, uint32_t* outCount) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (!pageLocation(location)) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.enumPageItems == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.mapper == nullptr) return OL_ERR_UNAVAILABLE;
        std::vector<ol_unit_ref> refs;
        uint32_t want = 0;
        int32_t rc = s.be.enumPageItems(location, page, nullptr, 0, &want, s.userData);
        if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) return rc;
        bool done = false;
        for (int attempt = 0; attempt < kEnumAttempts && !done; ++attempt) {
            refs.assign(want, ol_unit_ref {});
            uint32_t got = 0;
            rc = s.be.enumPageItems(location, page, refs.empty() ? nullptr : refs.data(), want, &got, s.userData);
            if (rc == OL_OK) {
                refs.resize(std::min(got, want));
                done = true;
            } else if (rc == OL_ERR_BUFFER_TOO_SMALL) {
                want = got;
            } else {
                return rc;
            }
        }
        if (!done) return OL_ERR_BUSY;
        std::vector<ol_unit> units;
        units.reserve(refs.size());
        for (const auto& r : refs) {
            const uint64_t h = s.mapper->toHandle(r);
            if (h != 0) units.push_back(ol_unit {h});
        }
        const uint32_t total = static_cast<uint32_t>(units.size());
        const uint32_t n = std::min(total, capacity);
        if (n > 0) std::memcpy(out, units.data(), n * sizeof(ol_unit));
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    });
}

// ---- belt [IT-20] ------------------------------------------------------------------

ol_result StashUiService::GetBeltLayout(ol_plugin /*self*/, ol_belt_layout* out) noexcept {
    if (const ol_result rc = checkStructOut(out); rc != OL_OK) return rc;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    return guarded([&]() -> ol_result {
        const Snapshot s = Take();
        if (!s.bound) return OL_ERR_UNAVAILABLE;
        if (s.be.getBelt == nullptr) return OL_ERR_UNSUPPORTED;
        if (s.mapper == nullptr) return OL_ERR_UNAVAILABLE;
        uint32_t columns = 0;
        uint32_t rows = 0;
        ol_unit_ref slots[OL_BELT_MAX_SLOTS] {};
        const int32_t rc = s.be.getBelt(&columns, &rows, slots, OL_BELT_MAX_SLOTS, s.userData);
        if (rc != OL_OK) return rc;
        if (columns == 0 || rows == 0 || static_cast<uint64_t>(columns) * rows > OL_BELT_MAX_SLOTS) {
            return OL_ERR_INTERNAL;
        }
        ol_belt_layout layout {};
        layout.structSize = sizeof(layout);
        layout.columns = columns;
        layout.rows = rows;
        for (uint32_t i = 0; i < columns * rows; ++i) {
            if (slots[i].type == 0 && slots[i].id == 0) continue;
            layout.slots[i].value = s.mapper->toHandle(slots[i]);
        }
        return copyStructOut(out, layout);
    });
}

ol_result StashUiService::RouteToBelt(ol_plugin /*self*/, ol_unit item, uint32_t* outColumn,
                                      uint32_t* outRow) noexcept {
    if (outColumn == nullptr || outRow == nullptr || item.value == 0) return OL_ERR_INVALID_ARG;
    if (!OnUiThread()) return OL_ERR_WRONG_THREAD;
    const Snapshot s = Take();
    if (!s.bound) return OL_ERR_UNAVAILABLE;
    if (s.be.routeToBelt == nullptr) return OL_ERR_UNSUPPORTED;
    if (s.mapper == nullptr) return OL_ERR_UNAVAILABLE;
    ol_unit_ref ref {};
    if (!s.mapper->fromHandle(item.value, ref)) return OL_ERR_STALE_HANDLE;
    uint32_t column = 0;
    uint32_t row = 0;
    const int32_t rc = s.be.routeToBelt(ref, &column, &row, s.userData);
    if (rc != OL_OK) return rc;
    *outColumn = column;
    *outRow = row;
    return OL_OK;
}

// ---- unload -------------------------------------------------------------------------

void StashUiService::OnPluginUnload(ol_plugin plugin) noexcept {
    try {
        const Snapshot s = Take();
        std::vector<uint64_t> tabIds;
        std::vector<uint64_t> bindingIds;
        {
            std::lock_guard lock(mutex_);
            // Newest first: reverse registration order.
            for (auto it = bindings_.rbegin(); it != bindings_.rend(); ++it) {
                if (it->owner == plugin.value) bindingIds.push_back(it->bindingId);
            }
            for (auto it = tabs_.rbegin(); it != tabs_.rend(); ++it) {
                if (it->owner == plugin.value) tabIds.push_back(it->tabId);
            }
            std::erase_if(bindings_, [&](const BindingRecord& b) { return b.owner == plugin.value; });
            std::erase_if(tabs_, [&](const TabRecord& t) { return t.owner == plugin.value; });
        }
        if (!s.bound) return;
        for (const uint64_t id : bindingIds) {
            if (s.be.unbindGrid != nullptr) s.be.unbindGrid(id, s.userData);
        }
        for (const uint64_t id : tabIds) {
            if (s.be.removeTab != nullptr) s.be.removeTab(id, s.userData);
        }
    } catch (...) {
        // Allocation failure while unloading: records the host still holds
        // go with the session.
    }
}

// ---- core hooks ----------------------------------------------------------------------

void StashUiService::OnTabSelected(uint32_t kind, uint32_t index, uint64_t tabId) noexcept {
    try {
        const Snapshot s = Take();
        if (s.events == nullptr) return;
        ol_event_stash_tab ev {};
        ev.header.structSize = sizeof(ev);
        ev.header.eventId = OL_EVENT_STASH_TAB_SELECTED;
        ev.kind = kind;
        ev.index = index;
        ev.tab.value = kind == OL_STASH_TAB_PLUGIN ? HandleForTabId(tabId) : 0;
        s.events->raise(&ev.header);
    } catch (...) {
    }
}

void StashUiService::OnPageChanged(uint32_t location, uint32_t page) noexcept {
    try {
        const Snapshot s = Take();
        if (s.events == nullptr) return;
        ol_event_stash_tab ev {};
        ev.header.structSize = sizeof(ev);
        ev.header.eventId = OL_EVENT_STASH_PAGE_CHANGED;
        ev.index = page;
        switch (location) {
        case OL_ITEM_LOC_STASH:
            ev.kind = OL_STASH_TAB_PERSONAL;
            ev.index = 0;
            break;
        case OL_ITEM_LOC_SHARED_STASH:
            ev.kind = OL_STASH_TAB_SHARED;
            break;
        case OL_ITEM_LOC_CUSTOM: {
            ev.kind = OL_STASH_TAB_PLUGIN;
            std::lock_guard lock(mutex_);
            for (const auto& t : tabs_) {
                if (t.pageId == page) ev.tab.value = t.handle;
            }
            break;
        }
        default:
            return; // not a stash page
        }
        s.events->raise(&ev.header);
    } catch (...) {
    }
}

void StashUiService::OnBeltChanged(uint32_t change, uint32_t column, uint32_t row, ol_unit_ref item) noexcept {
    try {
        const Snapshot s = Take();
        if (s.events == nullptr) return;
        if (change < OL_BELT_ITEM_ADDED || change > OL_BELT_LAYOUT) return;
        ol_event_belt ev {};
        ev.header.structSize = sizeof(ev);
        ev.header.eventId = OL_EVENT_BELT_CHANGED;
        ev.change = change;
        ev.column = column;
        ev.row = row;
        if (change != OL_BELT_LAYOUT && (item.type != 0 || item.id != 0) && s.mapper != nullptr) {
            ev.item.value = s.mapper->toHandle(item);
        }
        s.events->raise(&ev.header);
    } catch (...) {
    }
}

} // namespace openloader::stash_ui
