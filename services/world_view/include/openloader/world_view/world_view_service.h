/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Client v1.1 world view service (OL_SERVICE_WORLD_VIEW, 1600) and the
// state it shares with the automap service (OL_SERVICE_AUTOMAP, 1601):
// the ol_world_view_backend binding, the decision chains of all four host
// decision points, the show-items votes and the core-to-plugin events.
//
// Locking: one non-recursive mutex guards the service's own records. It is
// never held while the service calls the host backend, a plugin callback, a
// bind listener, the event sink or the log sink, so every one of those may
// call back into the service (or the automap service) on the same thread.
//
// Degradation: with no backend bound, the queries answer
// OL_ERR_UNAVAILABLE, while plugin records (hooks, votes; automap markers
// and layers) are kept and replayed when a backend binds. With a backend
// bound, a NULL slot or one past the backend's structSize answers
// OL_ERR_UNSUPPORTED.
#pragma once

#include <openloader/host/backend/world_view.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace openloader::world_view {

// The decision points, numbered as the bits of setActiveHooks.
enum class HookKind : uint32_t {
    UnitDisplay = 0,   // [TT-07] world view
    GroundLabel = 1,   // [IT-11] world view
    AutomapHeader = 2, // [LG-04] automap
    TerrorLabel = 3,   // [LG-07] automap
};
inline constexpr uint32_t HookBit(HookKind kind) noexcept { return 1u << static_cast<uint32_t>(kind); }
inline constexpr uint32_t kWorldViewHookKinds = (1u << 0) | (1u << 1);
inline constexpr uint32_t kAutomapHookKinds = (1u << 2) | (1u << 3);

// Hooks per plugin and decision point.
inline constexpr size_t kMaxHooksPerPluginKind = 64;

// ol_unit (plugin handle) <-> ol_unit_ref (host pair). The default uses the
// units service's handle registry (openloader::units).
struct UnitResolver {
    void* context = nullptr;
    bool (*toRef)(void* context, ol_unit unit, ol_unit_ref* out) noexcept = nullptr;
    ol_unit (*toHandle)(void* context, ol_unit_ref ref) noexcept = nullptr;
};

// ol_image (plugin handle) -> host image id. The default passes the
// handle's value through (the frontend's image ids are host ids).
struct ImageResolver {
    void* context = nullptr;
    bool (*toHostId)(void* context, ol_image image, uint64_t* out) noexcept = nullptr;
};

using EventSinkFn = void (*)(void* context, uint32_t eventId) noexcept;
using LogSinkFn = void (*)(void* context, const char* line) noexcept;
using BindListenerFn = void (*)(void* context, bool bound) noexcept;

// A copy of the bound backend, used without the lock.
struct BackendRef {
    const ol_world_view_backend* table = nullptr;
    void* userData = nullptr;
    uint32_t size = 0;
    explicit operator bool() const noexcept { return table != nullptr; }
};

// The slot `name` of a BackendRef, or NULL when the backend is unbound, the
// slot is NULL, or it lies past the backend's structSize.
#define OL_WV_SLOT(ref, name)                                                                         \
    (((ref).table != nullptr &&                                                                       \
      offsetof(ol_world_view_backend, name) + sizeof((ref).table->name) <= (ref).size)                \
         ? (ref).table->name                                                                          \
         : nullptr)

class WorldViewService {
public:
    WorldViewService() noexcept;
    ~WorldViewService();
    WorldViewService(const WorldViewService&) = delete;
    WorldViewService& operator=(const WorldViewService&) = delete;

    // The plugin-facing table. Its functions reach the most recently
    // constructed live service (one per process in the core).
    const ol_world_view_api* Table() const noexcept { return &table_; }
    // The table the core hands the host through bindCore.
    const ol_world_view_core_hooks* CoreHooks() const noexcept { return &coreHooks_; }

    // Bind (non-NULL) or unbind (NULL) the host backend. Binding checks
    // structSize and reserved, calls bindCore when the backend has it and
    // replays the plugin records. OL_ERR_BAD_STRUCT_SIZE, OL_ERR_INVALID_ARG
    // (reserved != 0) or bindCore's failure leave the service unbound.
    ol_result SetBackend(const ol_world_view_backend* backend, void* userData) noexcept;
    BackendRef Backend() const noexcept;
    bool Bound() const noexcept;

    void SetUnitResolver(const UnitResolver* resolver) noexcept; // NULL = default
    void SetImageResolver(const ImageResolver* resolver) noexcept; // NULL = default
    void SetEventSink(EventSinkFn fn, void* context) noexcept;
    void SetLogSink(LogSinkFn fn, void* context) noexcept;
    // UI-thread calls from another thread answer OL_ERR_WRONG_THREAD once a
    // UI thread is set; a default id turns the check off.
    void SetUiThread(std::thread::id id) noexcept;
    bool OnUiThread() const noexcept;

    // Called unlocked: false when a bound backend goes away (an unbind, a
    // direct rebind before the new host binds, or a failed first bind),
    // true after a backend bound.
    void AddBindListener(BindListenerFn fn, void* context) noexcept;
    void RemoveBindListener(BindListenerFn fn, void* context) noexcept;

    // Drop everything the plugin registered here (hooks of every kind,
    // votes), newest first, and resync the host.
    void OnPluginUnload(ol_plugin plugin) noexcept;

    // ---- Shared with the automap service --------------------------------
    ol_result AddHook(ol_plugin self, HookKind kind, int32_t priority, void (*fn)(void), void* userData,
                      ol_view_hook* outHook) noexcept;
    // kindMask: the HookBit()s this table may remove; another kind answers
    // OL_ERR_INVALID_ARG.
    ol_result RemoveHook(ol_plugin self, ol_view_hook hook, uint32_t kindMask) noexcept;
    bool UnitToRef(ol_unit unit, ol_unit_ref* out) const noexcept;
    ol_unit RefToUnit(ol_unit_ref ref) const noexcept;
    bool ImageToHostId(ol_image image, uint64_t* out) const noexcept;
    void Emit(uint32_t eventId) const noexcept;
    void Log(const char* line) const noexcept;
    uint32_t ActiveHookMask() const noexcept;

    // ---- Plugin entry points (the table's functions) --------------------
    ol_result Project(ol_plugin self, uint32_t from, uint32_t to, ol_view_point in, ol_view_point* out) noexcept;
    ol_result GetCursor(ol_plugin self, ol_cursor_info* out) noexcept;
    ol_result GetVisibleArea(ol_plugin self, ol_view_area* out) noexcept;
    ol_result LineOfSight(ol_plugin self, ol_view_point from, ol_view_point to, uint32_t flags,
                          int32_t* outVisible) noexcept;
    ol_result UnitLineOfSight(ol_plugin self, ol_unit from, ol_unit to, uint32_t flags, int32_t* outVisible) noexcept;
    ol_result EnumExits(ol_plugin self, uint32_t areaId, ol_level_exit* out, uint32_t capacity,
                        uint32_t* outCount) noexcept;
    ol_result EnumPresets(ol_plugin self, uint32_t areaId, ol_level_preset* out, uint32_t capacity,
                          uint32_t* outCount) noexcept;
    ol_result GetMapSeed(ol_plugin self, uint32_t* outSeed) noexcept;
    ol_result AddUnitDisplayHook(ol_plugin self, int32_t priority, ol_unit_display_fn callback, void* userData,
                                 ol_view_hook* outHook) noexcept;
    ol_result AddGroundLabelFilter(ol_plugin self, int32_t priority, ol_ground_label_fn callback, void* userData,
                                   ol_view_hook* outHook) noexcept;
    ol_result SetShowItemsVote(ol_plugin self, uint32_t vote) noexcept;
    ol_result GetShowItems(ol_plugin self, int32_t* outShown) noexcept;
    ol_result SetShowHiddenItems(ol_plugin self, int32_t show) noexcept;
    ol_result RemoveWorldHook(ol_plugin self, ol_view_hook hook) noexcept;

    // ---- Host decision points (the core hooks' targets) -----------------
    uint32_t DispatchUnitDisplay(ol_unit_ref unit, ol_color* ioColor, const ol_uix_text_sink* lines) noexcept;
    uint32_t DispatchGroundLabel(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel,
                                 const ol_uix_text_sink* text) noexcept;
    void DispatchAutomapHeader(uint32_t areaId, const ol_uix_text_sink* lines) noexcept;
    uint32_t DispatchTerrorLabel(uint32_t areaId, const ol_uix_text_sink* label) noexcept;
    void HostAutomapChanged() noexcept;
    void HostTerrorZonesChanged() noexcept;
    void HostShowItemsChanged(int32_t shown) noexcept;

    // The merged show-items vote and hidden-items request (for tests and
    // diagnostics).
    uint32_t MergedVote() const noexcept;
    int32_t MergedShowHidden() const noexcept;

private:
    struct Hook {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        HookKind kind = HookKind::UnitDisplay;
        int32_t priority = 0;
        uint64_t seq = 0;
        void (*fn)(void) = nullptr;
        void* userData = nullptr;
        bool consumeLogged = false;
    };
    struct Vote {
        uint64_t plugin = 0;
        uint32_t vote = OL_SHOW_ITEMS_VOTE_NONE;
        int32_t showHidden = 0;
    };
    struct Listener {
        BindListenerFn fn = nullptr;
        void* context = nullptr;
    };

    std::vector<Hook> ChainSnapshot(HookKind kind) const;
    bool HookLive(uint64_t handle) const noexcept;
    // CONSUME where the decision point does not allow it: PASS, one log line
    // per hook.
    void NoteConsumeAsPass(uint64_t handle, const char* point) noexcept;
    void SyncActiveHooks(bool force) noexcept;
    ol_result SyncShowItems(bool force) noexcept;
    uint32_t MergedVoteLocked() const noexcept;
    int32_t MergedShowHiddenLocked() const noexcept;
    ol_result CheckUi() const noexcept;

    ol_world_view_api table_{};
    ol_world_view_core_hooks coreHooks_{};

    mutable std::mutex mutex_;
    const ol_world_view_backend* backend_ = nullptr;
    void* backendUserData_ = nullptr;
    uint32_t backendSize_ = 0;
    uint64_t bindGeneration_ = 0;

    UnitResolver unitResolver_{};
    ImageResolver imageResolver_{};
    EventSinkFn eventSink_ = nullptr;
    void* eventContext_ = nullptr;
    LogSinkFn logSink_ = nullptr;
    void* logContext_ = nullptr;
    std::thread::id uiThread_{};

    std::vector<Hook> hooks_;
    uint64_t nextHook_ = 1;
    uint64_t nextSeq_ = 1;
    std::vector<Vote> votes_;
    std::vector<Listener> listeners_;

    // What the host was last told (valid for bindGeneration_).
    bool maskSent_ = false;
    uint32_t sentMask_ = 0;
    bool showSent_ = false;
    uint32_t sentVote_ = 0;
    int32_t sentShowHidden_ = 0;
};

// The live service the table's functions reach (NULL when none).
WorldViewService* CurrentWorldViewService() noexcept;

// Output-struct copy-out (api.h convention 1): the caller's structSize is
// the size of its buffer and must hold at least structSize itself; at most
// min(callerSize, sizeof(T)) bytes are written and structSize is set to
// that count.
template <class T>
bool OutSizeOk(const T* out) noexcept {
    return out != nullptr && out->structSize >= sizeof(uint32_t);
}
template <class T>
void CopyOut(T* out, const T& full) noexcept {
    uint32_t callerSize = out->structSize;
    const uint32_t n = callerSize < static_cast<uint32_t>(sizeof(T)) ? callerSize : static_cast<uint32_t>(sizeof(T));
    T copy = full;
    copy.structSize = n;
    const auto* src = reinterpret_cast<const unsigned char*>(&copy);
    auto* dst = reinterpret_cast<unsigned char*>(out);
    for (uint32_t i = 0; i < n; ++i) dst[i] = src[i];
}

// Array copy-out (api.h convention 5) of plain values: *outCount = total,
// the first min(capacity, total) entries are written and
// OL_ERR_BUFFER_TOO_SMALL is returned when total > capacity. `out` may be
// NULL when capacity is 0 (a size query).
template <class T>
ol_result CopyOutValues(const std::vector<T>& all, T* out, uint32_t capacity, uint32_t* outCount) noexcept {
    const auto total = static_cast<uint32_t>(all.size());
    *outCount = total;
    if (capacity != 0 && out == nullptr) return OL_ERR_INVALID_ARG;
    const uint32_t n = total < capacity ? total : capacity;
    for (uint32_t i = 0; i < n; ++i) out[i] = all[i];
    return total > capacity ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
}

// Array copy-out of structs (api.h conventions 1 and 5): the caller sets
// structSize of element 0 only and the callee uses it as the stride. Each
// written element is zero-filled to the stride, holds min(stride, sizeof(T))
// bytes and records that count in its structSize.
template <class T>
ol_result CopyOutStructs(const std::vector<T>& all, T* out, uint32_t capacity, uint32_t* outCount) noexcept {
    const auto total = static_cast<uint32_t>(all.size());
    *outCount = total;
    if (capacity == 0) return total > 0 ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    const uint32_t stride = out->structSize;
    if (stride < sizeof(uint32_t)) return OL_ERR_BAD_STRUCT_SIZE;
    const uint32_t written = stride < static_cast<uint32_t>(sizeof(T)) ? stride : static_cast<uint32_t>(sizeof(T));
    const uint32_t n = total < capacity ? total : capacity;
    auto* base = reinterpret_cast<unsigned char*>(out);
    for (uint32_t i = 0; i < n; ++i) {
        unsigned char* dst = base + static_cast<size_t>(i) * stride;
        T copy = all[i];
        copy.structSize = written;
        const auto* src = reinterpret_cast<const unsigned char*>(&copy);
        for (uint32_t b = 0; b < stride; ++b) dst[b] = b < written ? src[b] : 0u;
    }
    return total > capacity ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
}

// Arrays the core fetches from the host grow up to this many entries.
inline constexpr uint32_t kMaxFetch = 65536u;

// Fetch a host array into `out`: call(buffer, capacity, &count) is retried
// with a larger buffer while the host reports more entries than fit. Struct
// elements get structSize = sizeof(T) before each call.
template <class T, class Call>
ol_result FetchArray(Call call, std::vector<T>& out) noexcept {
    try {
        uint32_t capacity = 16;
        for (int attempt = 0; attempt < 8; ++attempt) {
            out.assign(capacity, T{});
            if constexpr (requires(T t) { t.structSize; }) {
                for (auto& e : out) e.structSize = static_cast<uint32_t>(sizeof(T));
            }
            uint32_t count = 0;
            const int32_t rc = call(out.data(), capacity, &count);
            if (rc == OL_OK && count <= capacity) {
                out.resize(count);
                return OL_OK;
            }
            if (rc != OL_OK && rc != OL_ERR_BUFFER_TOO_SMALL) {
                out.clear();
                return rc;
            }
            if (count > kMaxFetch) break;
            capacity = count > capacity ? count : capacity * 2u;
        }
    } catch (...) {
        out.clear();
        return OL_ERR_INTERNAL;
    }
    out.clear();
    return OL_ERR_LIMIT;
}

} // namespace openloader::world_view
