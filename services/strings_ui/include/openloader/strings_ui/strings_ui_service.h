/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

/*
 * Open API client v1.1 strings UI service (OL_SERVICE_STRINGS_UI, 1200).
 *
 * Implements ol_strings_ui_api (<openloader/client/strings_ui.h>) over the
 * host's ol_strings_ui_backend (<openloader/host/backend/strings_ui.h>):
 *
 *   TT-01  stat description formatters (one per description id)
 *   TT-02  skill tooltip listeners (priority chain over the host's editor)
 *   TT-03  stat range providers and the shared range vote
 *   TT-04  the game's wording of a stat line, item properties, description
 *   TT-05  text out through ol_uix_text_sink only; no fixed buffers
 *   TT-08  missing-string providers (also behind getStringToSink)
 *   TT-11  the loader's one-range-line rule (ApplyLoaderRangeLines)
 *   TT-12  tooltip rectangles and OL_EVENT_TOOLTIP_SHOWN / _HIDDEN
 *   UI-02  character-sheet rows
 *   UI-12, UI-13, DT-06  item art paths, skill icons, row HD asset names
 *   WU-09  final skill levels and skill formula values
 *   IT-16, IT-17, IT-24  stat sources, affix eligibility, prices, collection
 *
 * The core keeps plugin ownership, handles, chains and votes. The host gets
 * (type, id) unit pairs, table names, the merged hook mask and the effective
 * vote. Unbound (no backend), registrations still work and are pushed when a
 * backend binds; every query answers OL_ERR_UNSUPPORTED, as does every query
 * whose backend slot is NULL.
 *
 * Locking: one std::mutex guards the service state. No plugin callback, host
 * backend function, resolver, event sink or log sink is ever called while it
 * is held: chains run on a snapshot and re-check each hook is still
 * registered right before calling it, so a callback may add or remove hooks
 * (its own included) or call back into the table.
 *
 * Re-entrancy: decision points nest at most kMaxDepth deep per thread (a
 * formatter that formats a stat line that runs the same formatter); deeper
 * calls answer OL_DECIDE_PASS.
 */

#include <openloader/host/backend/strings_ui.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct ol_localization_api;

namespace openloader::strings_ui {

/* How the service maps plugin handles to what the host understands. Every
 * function may be NULL; a NULL unitToRef makes every non-null ol_unit
 * argument OL_ERR_STALE_HANDLE, a NULL tableName makes every table
 * OL_ERR_STALE_HANDLE, a NULL refToUnit reports null subjects in events. */
struct Resolvers {
    void* context = nullptr;
    /* false: the handle is stale or unknown. */
    bool (*unitToRef)(void* context, ol_unit unit, ol_unit_ref* out) noexcept = nullptr;
    ol_unit (*refToUnit)(void* context, ol_unit_ref ref) noexcept = nullptr;
    /* Write the table's NUL-terminated name into buffer; false when stale. */
    bool (*tableName)(void* context, ol_table table, char* buffer, size_t capacity) noexcept = nullptr;
};

using EventSinkFn = void (*)(const ol_event* event, void* context) noexcept;
using LogSinkFn = void (*)(ol_plugin plugin, const char* line, void* context) noexcept;

/* A growable UTF-8 sink (ol_uix_text_sink) owned by the core. Bounded by
 * maxBytes (>= 65536): past it, append keeps the longest prefix that ends
 * on a UTF-8 character boundary and returns OL_ERR_LIMIT. */
class TextSink {
public:
    explicit TextSink(uint32_t maxBytes = kDefaultMaxBytes) noexcept;
    TextSink(const TextSink&) = delete;
    TextSink& operator=(const TextSink&) = delete;

    static constexpr uint32_t kDefaultMaxBytes = 65536u;

    const ol_uix_text_sink* Sink() const noexcept { return &sink_; }
    const std::string& Text() const noexcept { return text_; }
    void Reset() noexcept { text_.clear(); }

private:
    static ol_result OL_CALL Append(void* context, const char* text, size_t length) OL_NOEXCEPT_TYPE;
    static ol_result OL_CALL Clear(void* context) OL_NOEXCEPT_TYPE;
    static size_t OL_CALL Length(void* context) OL_NOEXCEPT_TYPE;
    static ol_result OL_CALL Read(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE;

    std::string text_;
    ol_uix_text_sink sink_{};
};

/* true when sink is usable: non-null, structSize >= OL_UIX_TEXT_SINK_V1_SIZE
 * and append set. */
bool SinkUsable(const ol_uix_text_sink* sink) noexcept;

class StringsUiService {
public:
    StringsUiService() noexcept;
    ~StringsUiService();
    StringsUiService(const StringsUiService&) = delete;
    StringsUiService& operator=(const StringsUiService&) = delete;

    static constexpr uint32_t kMaxDepth = 8u;
    static constexpr uint32_t kMaxSheetRows = 32u;

    /* ---- composition (core side) ---------------------------------------- */

    /* Bind the host backend (NULL unbinds). The backend's first structSize
     * bytes are copied; slots past it read as NULL. A non-zero reserved or a
     * structSize below 8 is refused (false, nothing bound). On success the
     * core hooks are handed to bindCore, then setActiveHooks gets the
     * current mask and vote. */
    bool SetBackend(const ol_strings_ui_backend* backend, void* userData) noexcept;
    bool Bound() const noexcept;
    void SetResolvers(const Resolvers& resolvers) noexcept;
    /* The localization table getStringToSink reads first (NULL: none). */
    void SetLocalization(const ol_localization_api* api) noexcept;
    void SetEventSink(EventSinkFn fn, void* context) noexcept;
    void SetLogSink(LogSinkFn fn, void* context) noexcept;
    /* Remove everything the plugin registered (hooks, vote). */
    void OnPluginUnload(ol_plugin plugin) noexcept;

    const ol_strings_ui_api* Table() const noexcept { return &table_; }
    const ol_strings_ui_core_hooks* CoreHooks() const noexcept { return &coreHooks_; }
    void* CoreContext() noexcept { return this; }

    /* [TT-11] The loader's range lines for one item tooltip being built:
     * while ranges show, every stat line gets at most one range line right
     * below it, flagged OL_LINE_FLAG_RANGE | OL_LINE_FLAG_LOADER_RANGE, from
     * the line's own range data run through the range providers. No line is
     * added for a stat that already has a stock base-roll line (RANGE set,
     * STAT, PLUGIN and LOADER_RANGE clear, same statId and layer) or a
     * loader range line. Returns the number of lines added. */
    uint32_t ApplyLoaderRangeLines(const ol_tooltip_editor* editor, ol_unit_ref item) noexcept;

    /* The decision-point mask and effective vote last computed. */
    uint32_t ActiveMask() const noexcept;
    uint32_t EffectiveVote() const noexcept;
    size_t HookCount() const noexcept;

    /* ---- plugin-facing (the table's entries land here) ------------------- */

    ol_result RegisterStatFormatter(ol_plugin self, uint32_t descId, ol_stat_format_fn callback, void* userData,
                                    ol_text_hook* outHook) noexcept;
    ol_result AddSkillTooltipListener(ol_plugin self, int32_t priority, ol_skill_tooltip_fn callback,
                                      void* userData, ol_text_hook* outHook) noexcept;
    ol_result AddStatRangeProvider(ol_plugin self, int32_t priority, ol_stat_range_fn callback, void* userData,
                                   ol_text_hook* outHook) noexcept;
    ol_result AddMissingStringProvider(ol_plugin self, int32_t priority, ol_missing_string_fn callback,
                                       void* userData, ol_text_hook* outHook) noexcept;
    ol_result AddSheetRows(ol_plugin self, const ol_sheet_rows_desc* desc, ol_text_hook* outHook) noexcept;
    ol_result RemoveHook(ol_plugin self, ol_text_hook hook) noexcept;
    ol_result SetRangeVote(ol_plugin self, uint32_t vote) noexcept;
    ol_result GetRangesShown(ol_plugin self, int32_t* outShown) noexcept;

    ol_result FormatStatLine(ol_plugin self, uint32_t statId, uint32_t layer, int32_t value, ol_unit item,
                             const ol_uix_text_sink* text) noexcept;
    ol_result FormatItemProperties(ol_plugin self, ol_unit item, const ol_uix_text_sink* text) noexcept;
    ol_result FormatItemDescription(ol_plugin self, ol_unit item, const ol_uix_text_sink* text) noexcept;
    ol_result FormatSkillDescription(ol_plugin self, uint32_t skillId, ol_unit unit,
                                     const ol_uix_text_sink* text) noexcept;
    ol_result GetStringToSink(ol_plugin self, uint32_t id, const char* key, const char* locale,
                              const ol_uix_text_sink* text) noexcept;
    ol_result SetWidgetLongText(ol_plugin self, ol_widget widget, int32_t tooltip, const char* text,
                                size_t length) noexcept;
    ol_result GetTooltipBounds(ol_plugin self, uint32_t kind, ol_rect* outBounds) noexcept;
    ol_result GetItemArtPath(ol_plugin self, ol_unit item, char* buffer, size_t capacity,
                             size_t* outLength) noexcept;
    ol_result GetSkillIcon(ol_plugin self, uint32_t skillId, ol_skill_icon* out) noexcept;
    ol_result GetRowAssetName(ol_plugin self, ol_table table, uint32_t row, uint32_t assetKind, char* buffer,
                              size_t capacity, size_t* outLength) noexcept;
    ol_result GetSkillLevel(ol_plugin self, ol_unit unit, uint32_t skillId, ol_skill_level* out) noexcept;
    ol_result EvalSkillFormula(ol_plugin self, ol_unit unit, uint32_t skillId, uint32_t level, const char* column,
                               int64_t* outValue) noexcept;
    ol_result EnumItemStatSources(ol_plugin self, ol_unit item, ol_item_stat_source* out, uint32_t capacity,
                                  uint32_t* outCount) noexcept;
    ol_result CanAffixRoll(ol_plugin self, ol_unit item, uint32_t affixId, int32_t* outAllowed) noexcept;
    ol_result GetItemPrice(ol_plugin self, ol_unit item, uint32_t kind, ol_unit vendor, int64_t* outGold) noexcept;
    ol_result GetItemCollection(ol_plugin self, ol_unit item, ol_item_collection* out) noexcept;

    /* ---- decision points (the core hooks land here) ---------------------- */

    uint32_t DecideFormatStat(uint32_t descId, uint32_t statId, uint32_t layer, int32_t value, int32_t value2,
                              uint32_t context, ol_unit_ref item, const ol_uix_text_sink* text) noexcept;
    void DecideSkillTooltip(uint32_t skillId, uint32_t baseLevel, uint32_t finalLevel, uint32_t nextLevel,
                            ol_unit_ref owner, const ol_tooltip_editor* lines) noexcept;
    uint32_t DecideStatRange(ol_unit_ref item, uint32_t statId, uint32_t layer, int32_t value, int32_t hasRange,
                             int32_t* ioMin, int32_t* ioMax) noexcept;
    uint32_t DecideMissingString(uint32_t id, const char* key, const char* locale,
                                 const ol_uix_text_sink* text) noexcept;
    ol_result DecideSheetRows(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows, uint32_t capacity,
                              uint32_t* outCount) noexcept;
    void NotifyTooltipShown(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds,
                            int32_t shown) noexcept;

private:
    enum class Kind : uint32_t { Formatter = 0, SkillTooltip = 1, StatRange = 2, MissingString = 3, SheetRows = 4 };

    struct Hook {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        Kind kind = Kind::Formatter;
        int32_t priority = 0;
        uint64_t order = 0;
        uint32_t descId = 0;   /* Formatter */
        uint32_t section = 0;  /* SheetRows */
        uint32_t maxRows = 0;  /* SheetRows */
        ol_stat_format_fn formatFn = nullptr;
        ol_skill_tooltip_fn skillFn = nullptr;
        ol_stat_range_fn rangeFn = nullptr;
        ol_missing_string_fn missingFn = nullptr;
        ol_sheet_rows_fn rowsFn = nullptr;
        void* userData = nullptr;
    };

    struct Vote {
        uint64_t plugin = 0;
        uint32_t vote = 0;
    };

    struct VisibleTooltip {
        uint32_t kind = 0;
        ol_rect bounds{};
        uint64_t serial = 0;
    };

    struct BackendSnapshot {
        ol_strings_ui_backend be{};
        void* userData = nullptr;
        bool bound = false;
    };

    ol_result AddHook(ol_plugin self, Hook hook, ol_text_hook* outHook) noexcept;
    std::vector<Hook> Chain(Kind kind, uint32_t filter) const;
    bool Live(uint64_t handle) const noexcept;
    BackendSnapshot Backend() const noexcept;
    Resolvers CurrentResolvers() const noexcept;
    /* OL_OK and *out for a null or live handle; OL_ERR_STALE_HANDLE else. */
    ol_result ToRef(ol_unit unit, ol_unit_ref* out) const noexcept;
    uint32_t ComputeMaskLocked() const noexcept;
    uint32_t ComputeVoteLocked() const noexcept;
    void MarkDirtyLocked() noexcept;
    void PushActiveHooks() noexcept;
    void Log(ol_plugin plugin, const char* line) const noexcept;
    void Emit(const ol_event* event) noexcept;
    uint32_t RunRangeChain(ol_unit_ref item, ol_unit itemHandle, uint32_t statId, uint32_t layer, int32_t value,
                           int32_t* ioHasRange, int32_t* ioMin, int32_t* ioMax) noexcept;
    uint32_t RunMissingChain(uint32_t id, const char* key, const char* locale, std::string* outText) noexcept;
    void FillTable() noexcept;
    void FillCoreHooks() noexcept;

    mutable std::mutex mutex_;
    BackendSnapshot backend_{};
    Resolvers resolvers_{};
    const ol_localization_api* localization_ = nullptr;
    EventSinkFn eventFn_ = nullptr;
    void* eventContext_ = nullptr;
    LogSinkFn logFn_ = nullptr;
    void* logContext_ = nullptr;

    std::vector<Hook> hooks_;
    std::vector<Vote> votes_;
    std::vector<VisibleTooltip> visible_;
    uint64_t nextHandle_ = 1;
    uint64_t nextOrder_ = 1;
    uint64_t nextSerial_ = 1;
    uint64_t nextSequence_ = 1;
    uint64_t stateGeneration_ = 1;
    uint64_t pushedGeneration_ = 0;

    ol_strings_ui_api table_{};
    ol_strings_ui_core_hooks coreHooks_{};
};

/* The process-wide service the table's C entries dispatch to (set by
 * register_strings_ui_service, or by a test). NULL: every entry answers
 * OL_ERR_UNAVAILABLE and every core hook passes. */
StringsUiService* CurrentService() noexcept;
void SetCurrentService(StringsUiService* service) noexcept;

} // namespace openloader::strings_ui
