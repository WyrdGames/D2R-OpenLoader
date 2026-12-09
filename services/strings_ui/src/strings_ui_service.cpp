/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/strings_ui/strings_ui_service.h>

#include <openloader/presentation.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

namespace openloader::strings_ui {

namespace {

std::atomic<StringsUiService*> g_current{nullptr};

constexpr uint32_t kHookBitFormat = 1u << 0;
constexpr uint32_t kHookBitSkill = 1u << 1;
constexpr uint32_t kHookBitRange = 1u << 2;
constexpr uint32_t kHookBitMissing = 1u << 3;
constexpr uint32_t kHookBitSheet = 1u << 4;

constexpr size_t kMaxBackendText = size_t{1} << 20;   /* 1 MiB per copy-out */
constexpr uint32_t kMaxBackendEntries = 65536u;        /* per array copy-out */

/* Nesting of decision points on this thread. */
thread_local uint32_t t_depth = 0;

class DepthGuard {
public:
    DepthGuard() noexcept : entered_(t_depth < StringsUiService::kMaxDepth) {
        if (entered_) ++t_depth;
    }
    ~DepthGuard() {
        if (entered_) --t_depth;
    }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    bool Entered() const noexcept { return entered_; }

private:
    bool entered_;
};

constexpr ol_unit_ref kNullRef{OL_UNIT_NONE, 0u};

bool IsNullRef(ol_unit_ref ref) noexcept { return ref.type == OL_UNIT_NONE; }

/* Output-struct copy-out (api.h convention 1): zero-fill the caller's
 * callerSize bytes, write only the whole fields that fit, store the bytes
 * written in structSize. fieldEnds lists each field's end offset, ascending;
 * the first is 4 (structSize itself). */
template <size_t N>
uint32_t CopyOutStruct(void* dst, const void* src, uint32_t callerSize, const uint32_t (&fieldEnds)[N]) noexcept {
    uint32_t fit = 0;
    for (uint32_t end : fieldEnds) {
        if (end <= callerSize) fit = end;
    }
    std::memset(dst, 0, callerSize);
    std::memcpy(dst, src, fit);
    std::memcpy(dst, &fit, sizeof(fit));
    return fit;
}

constexpr uint32_t kSkillIconFields[] = {4u, 8u, 12u, 16u, 272u};
constexpr uint32_t kSkillLevelFields[] = {4u, 8u, 12u, 16u, 20u, 24u};
constexpr uint32_t kStatSourceFields[] = {4u, 8u, 12u, 16u, 20u, 24u, 28u, 32u};
constexpr uint32_t kCollectionFields[] = {4u, 8u, 12u, 16u};
constexpr uint32_t kSheetRowFields[] = {4u, 8u, 12u, 16u, 80u, 144u};
static_assert(sizeof(ol_skill_icon) == 272u && sizeof(ol_skill_level) == 24u && sizeof(ol_item_stat_source) == 32u &&
                  sizeof(ol_item_collection) == 16u && sizeof(ol_sheet_row) == 144u,
              "field tables follow the v1.1 layouts");
static_assert(offsetof(ol_sheet_row, label) == 16u && offsetof(ol_sheet_row, value) == 80u &&
                  offsetof(ol_skill_icon, spritePath) == 16u,
              "field tables follow the v1.1 layouts");

/* Validate an output struct pointer and its caller size. */
ol_result CheckOutStruct(const void* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    uint32_t size = 0;
    std::memcpy(&size, out, sizeof(size));
    return size < 4u ? OL_ERR_BAD_STRUCT_SIZE : OL_OK;
}

uint32_t CallerSize(const void* out) noexcept {
    uint32_t size = 0;
    std::memcpy(&size, out, sizeof(size));
    return size;
}

/* Text copy-out (api.h convention 4). */
ol_result CopyOutText(const std::string& text, char* buffer, size_t capacity, size_t* outLength) noexcept {
    *outLength = text.size();
    if (buffer == nullptr || capacity <= text.size()) {
        if (buffer != nullptr && capacity > 0) buffer[0] = '\0';
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(buffer, text.data(), text.size());
    buffer[text.size()] = '\0';
    return OL_OK;
}

ol_result CheckTextOut(const char* buffer, size_t capacity, const size_t* outLength) noexcept {
    if (outLength == nullptr) return OL_ERR_INVALID_ARG;
    if (buffer == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    return OL_OK;
}

/* Run a backend text copy-out into a core string, growing as asked. */
template <class Fn>
ol_result BackendText(Fn&& call, std::string& out) {
    std::vector<char> buf(256);
    for (int attempt = 0; attempt < 4; ++attempt) {
        size_t len = 0;
        std::fill(buf.begin(), buf.end(), '\0');
        const ol_result rc = call(buf.data(), buf.size(), &len);
        if (rc == OL_OK) {
            const size_t held = ::strnlen(buf.data(), buf.size() - 1);
            out.assign(buf.data(), std::min(len, held));
            return OL_OK;
        }
        if (rc != OL_ERR_BUFFER_TOO_SMALL || len < buf.size() || len >= kMaxBackendText) {
            return rc == OL_ERR_BUFFER_TOO_SMALL ? OL_ERR_INTERNAL : rc;
        }
        buf.assign(len + 1, '\0');
    }
    return OL_ERR_INTERNAL;
}

void TerminateRow(ol_sheet_row& row) noexcept {
    row.label[sizeof(row.label) - 1] = '\0';
    row.value[sizeof(row.value) - 1] = '\0';
}

size_t Utf8PrefixLength(const char* text, size_t length, size_t room) noexcept {
    if (length <= room) return length;
    size_t cut = room;
    /* Step back over continuation bytes so a character is never split. */
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0u) == 0x80u) --cut;
    return cut;
}

ol_result AppendToSink(const ol_uix_text_sink* sink, const std::string& text) noexcept {
    if (text.empty()) return OL_OK;
    return sink->append(sink->context, text.data(), text.size());
}

void CopyBounded(char* dst, size_t capacity, const char* src) noexcept {
    if (capacity == 0) return;
    size_t n = 0;
    if (src != nullptr) {
        n = Utf8PrefixLength(src, std::strlen(src), capacity - 1);
        std::memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

} // namespace

/* ---- TextSink ------------------------------------------------------------ */

TextSink::TextSink(uint32_t maxBytes) noexcept {
    sink_.structSize = static_cast<uint32_t>(sizeof(ol_uix_text_sink));
    sink_.maxBytes = maxBytes < kDefaultMaxBytes ? kDefaultMaxBytes : maxBytes;
    sink_.context = this;
    sink_.append = &TextSink::Append;
    sink_.clear = &TextSink::Clear;
    sink_.length = &TextSink::Length;
    sink_.read = &TextSink::Read;
}

ol_result OL_CALL TextSink::Append(void* context, const char* text, size_t length) OL_NOEXCEPT_TYPE {
    auto* self = static_cast<TextSink*>(context);
    if (self == nullptr) return OL_ERR_INVALID_ARG;
    if (text == nullptr) return length == 0 ? OL_OK : OL_ERR_INVALID_ARG;
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    const size_t room = self->sink_.maxBytes - std::min<size_t>(self->text_.size(), self->sink_.maxBytes);
    const size_t take = Utf8PrefixLength(text, length, room);
    try {
        self->text_.append(text, take);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return take == length ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_LIMIT);
}

ol_result OL_CALL TextSink::Clear(void* context) OL_NOEXCEPT_TYPE {
    auto* self = static_cast<TextSink*>(context);
    if (self == nullptr) return OL_ERR_INVALID_ARG;
    self->text_.clear();
    return OL_OK;
}

size_t OL_CALL TextSink::Length(void* context) OL_NOEXCEPT_TYPE {
    auto* self = static_cast<TextSink*>(context);
    return self == nullptr ? 0 : self->text_.size();
}

ol_result OL_CALL TextSink::Read(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT_TYPE {
    auto* self = static_cast<TextSink*>(context);
    if (self == nullptr) return OL_ERR_INVALID_ARG;
    const ol_result rc = CheckTextOut(buffer, capacity, outLength);
    if (rc != OL_OK) return rc;
    return CopyOutText(self->text_, buffer, capacity, outLength);
}

bool SinkUsable(const ol_uix_text_sink* sink) noexcept {
    return sink != nullptr && sink->structSize >= OL_UIX_TEXT_SINK_V1_SIZE && sink->append != nullptr;
}

/* ---- Global ---------------------------------------------------------------- */

StringsUiService* CurrentService() noexcept { return g_current.load(std::memory_order_acquire); }
void SetCurrentService(StringsUiService* service) noexcept { g_current.store(service, std::memory_order_release); }

/* ---- Construction ---------------------------------------------------------- */

StringsUiService::StringsUiService() noexcept {
    FillTable();
    FillCoreHooks();
    StringsUiService* expected = nullptr;
    g_current.compare_exchange_strong(expected, this);
}

StringsUiService::~StringsUiService() {
    StringsUiService* expected = this;
    g_current.compare_exchange_strong(expected, nullptr);
}

/* ---- Composition ------------------------------------------------------------ */

bool StringsUiService::SetBackend(const ol_strings_ui_backend* backend, void* userData) noexcept {
    if (backend == nullptr) {
        std::lock_guard lock(mutex_);
        backend_ = BackendSnapshot{};
        return true;
    }
    if (backend->structSize < 8u || backend->reserved != 0u) return false;
    BackendSnapshot snap;
    std::memcpy(&snap.be, backend, std::min<size_t>(backend->structSize, sizeof(snap.be)));
    snap.be.structSize = static_cast<uint32_t>(std::min<size_t>(backend->structSize, sizeof(snap.be)));
    snap.userData = userData;
    snap.bound = true;
    if (snap.be.bindCore != nullptr && snap.be.bindCore(&coreHooks_, this, userData) < 0) {
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        backend_ = snap;
        pushedGeneration_ = 0;
    }
    PushActiveHooks();
    return true;
}

bool StringsUiService::Bound() const noexcept {
    std::lock_guard lock(mutex_);
    return backend_.bound;
}

void StringsUiService::SetResolvers(const Resolvers& resolvers) noexcept {
    std::lock_guard lock(mutex_);
    resolvers_ = resolvers;
}

void StringsUiService::SetLocalization(const ol_localization_api* api) noexcept {
    std::lock_guard lock(mutex_);
    localization_ = api;
}

void StringsUiService::SetEventSink(EventSinkFn fn, void* context) noexcept {
    std::lock_guard lock(mutex_);
    eventFn_ = fn;
    eventContext_ = context;
}

void StringsUiService::SetLogSink(LogSinkFn fn, void* context) noexcept {
    std::lock_guard lock(mutex_);
    logFn_ = fn;
    logContext_ = context;
}

void StringsUiService::OnPluginUnload(ol_plugin plugin) noexcept {
    {
        std::lock_guard lock(mutex_);
        /* Reverse registration order (api.h convention 8). */
        for (size_t i = hooks_.size(); i > 0; --i) {
            if (hooks_[i - 1].plugin == plugin.value) hooks_.erase(hooks_.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
        std::erase_if(votes_, [&](const Vote& v) { return v.plugin == plugin.value; });
        MarkDirtyLocked();
    }
    PushActiveHooks();
}

uint32_t StringsUiService::ActiveMask() const noexcept {
    std::lock_guard lock(mutex_);
    return ComputeMaskLocked();
}

uint32_t StringsUiService::EffectiveVote() const noexcept {
    std::lock_guard lock(mutex_);
    return ComputeVoteLocked();
}

size_t StringsUiService::HookCount() const noexcept {
    std::lock_guard lock(mutex_);
    return hooks_.size();
}

/* ---- Internals -------------------------------------------------------------- */

StringsUiService::BackendSnapshot StringsUiService::Backend() const noexcept {
    std::lock_guard lock(mutex_);
    return backend_;
}

Resolvers StringsUiService::CurrentResolvers() const noexcept {
    std::lock_guard lock(mutex_);
    return resolvers_;
}

ol_result StringsUiService::ToRef(ol_unit unit, ol_unit_ref* out) const noexcept {
    if (unit.value == 0) {
        *out = kNullRef;
        return OL_OK;
    }
    const Resolvers r = CurrentResolvers();
    if (r.unitToRef == nullptr || !r.unitToRef(r.context, unit, out)) return OL_ERR_STALE_HANDLE;
    return OL_OK;
}

uint32_t StringsUiService::ComputeMaskLocked() const noexcept {
    uint32_t mask = 0;
    for (const Hook& h : hooks_) {
        switch (h.kind) {
        case Kind::Formatter: mask |= kHookBitFormat; break;
        case Kind::SkillTooltip: mask |= kHookBitSkill; break;
        case Kind::StatRange: mask |= kHookBitRange; break;
        case Kind::MissingString: mask |= kHookBitMissing; break;
        case Kind::SheetRows: mask |= kHookBitSheet; break;
        }
    }
    return mask;
}

uint32_t StringsUiService::ComputeVoteLocked() const noexcept {
    uint32_t vote = OL_RANGE_VOTE_NONE;
    for (const Vote& v : votes_) {
        if (v.vote == OL_RANGE_VOTE_HIDE) return OL_RANGE_VOTE_HIDE;
        if (v.vote == OL_RANGE_VOTE_SHOW) vote = OL_RANGE_VOTE_SHOW;
    }
    return vote;
}

void StringsUiService::MarkDirtyLocked() noexcept { ++stateGeneration_; }

void StringsUiService::PushActiveHooks() noexcept {
    /* The backend is called without the lock; a change made meanwhile (by
     * another thread or by the backend itself, through a nested push that
     * finished first) is pushed on the next turn. pushedGeneration_ is what
     * the last completed call carried, so the host ends on the newest. */
    for (int turn = 0; turn < 8; ++turn) {
        BackendSnapshot snap;
        uint32_t mask = 0;
        uint32_t vote = 0;
        uint64_t generation = 0;
        {
            std::lock_guard lock(mutex_);
            if (!backend_.bound || pushedGeneration_ == stateGeneration_) return;
            snap = backend_;
            mask = ComputeMaskLocked();
            vote = ComputeVoteLocked();
            generation = stateGeneration_;
        }
        if (snap.be.setActiveHooks != nullptr) snap.be.setActiveHooks(mask, vote, snap.userData);
        std::lock_guard lock(mutex_);
        pushedGeneration_ = generation;
        if (stateGeneration_ == generation) return;
    }
}

void StringsUiService::Log(ol_plugin plugin, const char* line) const noexcept {
    LogSinkFn fn = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard lock(mutex_);
        fn = logFn_;
        ctx = logContext_;
    }
    if (fn != nullptr) fn(plugin, line, ctx);
}

void StringsUiService::Emit(const ol_event* event) noexcept {
    EventSinkFn fn = nullptr;
    void* ctx = nullptr;
    {
        std::lock_guard lock(mutex_);
        fn = eventFn_;
        ctx = eventContext_;
    }
    if (fn != nullptr) fn(event, ctx);
}

std::vector<StringsUiService::Hook> StringsUiService::Chain(Kind kind, uint32_t filter) const {
    std::vector<Hook> out;
    {
        std::lock_guard lock(mutex_);
        for (const Hook& h : hooks_) {
            if (h.kind != kind) continue;
            if (kind == Kind::Formatter && h.descId != filter) continue;
            if (kind == Kind::SheetRows && h.section != filter) continue;
            out.push_back(h);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Hook& a, const Hook& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.order < b.order;
    });
    return out;
}

bool StringsUiService::Live(uint64_t handle) const noexcept {
    std::lock_guard lock(mutex_);
    return std::any_of(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == handle; });
}

ol_result StringsUiService::AddHook(ol_plugin self, Hook hook, ol_text_hook* outHook) noexcept {
    try {
        std::lock_guard lock(mutex_);
        if (hook.kind == Kind::Formatter) {
            for (const Hook& h : hooks_) {
                if (h.kind == Kind::Formatter && h.descId == hook.descId) return OL_ERR_CONFLICT;
            }
        }
        hook.handle = nextHandle_++;
        hook.plugin = self.value;
        hook.order = nextOrder_++;
        hooks_.push_back(hook);
        MarkDirtyLocked();
        if (outHook != nullptr) outHook->value = hook.handle;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    PushActiveHooks();
    return OL_OK;
}

/* ---- Registration ------------------------------------------------------------ */

ol_result StringsUiService::RegisterStatFormatter(ol_plugin self, uint32_t descId, ol_stat_format_fn callback,
                                                  void* userData, ol_text_hook* outHook) noexcept {
    if (self.value == 0 || callback == nullptr || descId == 0) return OL_ERR_INVALID_ARG;
    Hook h;
    h.kind = Kind::Formatter;
    h.descId = descId;
    h.formatFn = callback;
    h.userData = userData;
    return AddHook(self, h, outHook);
}

ol_result StringsUiService::AddSkillTooltipListener(ol_plugin self, int32_t priority, ol_skill_tooltip_fn callback,
                                                    void* userData, ol_text_hook* outHook) noexcept {
    if (self.value == 0 || callback == nullptr) return OL_ERR_INVALID_ARG;
    Hook h;
    h.kind = Kind::SkillTooltip;
    h.priority = priority;
    h.skillFn = callback;
    h.userData = userData;
    return AddHook(self, h, outHook);
}

ol_result StringsUiService::AddStatRangeProvider(ol_plugin self, int32_t priority, ol_stat_range_fn callback,
                                                 void* userData, ol_text_hook* outHook) noexcept {
    if (self.value == 0 || callback == nullptr) return OL_ERR_INVALID_ARG;
    Hook h;
    h.kind = Kind::StatRange;
    h.priority = priority;
    h.rangeFn = callback;
    h.userData = userData;
    return AddHook(self, h, outHook);
}

ol_result StringsUiService::AddMissingStringProvider(ol_plugin self, int32_t priority,
                                                     ol_missing_string_fn callback, void* userData,
                                                     ol_text_hook* outHook) noexcept {
    if (self.value == 0 || callback == nullptr) return OL_ERR_INVALID_ARG;
    Hook h;
    h.kind = Kind::MissingString;
    h.priority = priority;
    h.missingFn = callback;
    h.userData = userData;
    return AddHook(self, h, outHook);
}

ol_result StringsUiService::AddSheetRows(ol_plugin self, const ol_sheet_rows_desc* desc,
                                         ol_text_hook* outHook) noexcept {
    if (self.value == 0 || desc == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_SHEET_ROWS_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->callback == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->section < OL_SHEET_SECTION_ATTRIBUTES || desc->section > OL_SHEET_SECTION_EXTRA) {
        return OL_ERR_INVALID_ARG;
    }
    if (desc->maxRows == 0) return OL_ERR_INVALID_ARG;
    if (desc->maxRows > kMaxSheetRows) return OL_ERR_LIMIT;
    Hook h;
    h.kind = Kind::SheetRows;
    h.priority = desc->priority;
    h.section = desc->section;
    h.maxRows = desc->maxRows;
    h.rowsFn = desc->callback;
    h.userData = desc->userData;
    return AddHook(self, h, outHook);
}

ol_result StringsUiService::RemoveHook(ol_plugin self, ol_text_hook hook) noexcept {
    if (self.value == 0 || hook.value == 0) return OL_ERR_INVALID_ARG;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(hooks_.begin(), hooks_.end(), [&](const Hook& h) { return h.handle == hook.value; });
        if (it == hooks_.end()) return hook.value < nextHandle_ ? static_cast<ol_result>(OL_ERR_STALE_HANDLE) : static_cast<ol_result>(OL_ERR_NOT_FOUND);
        if (it->plugin != self.value) return OL_ERR_DENIED;
        hooks_.erase(it);
        MarkDirtyLocked();
    }
    PushActiveHooks();
    return OL_OK;
}

ol_result StringsUiService::SetRangeVote(ol_plugin self, uint32_t vote) noexcept {
    if (self.value == 0 || vote > OL_RANGE_VOTE_HIDE) return OL_ERR_INVALID_ARG;
    try {
        std::lock_guard lock(mutex_);
        std::erase_if(votes_, [&](const Vote& v) { return v.plugin == self.value; });
        if (vote != OL_RANGE_VOTE_NONE) votes_.push_back(Vote{self.value, vote});
        MarkDirtyLocked();
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    PushActiveHooks();
    return OL_OK;
}

ol_result StringsUiService::GetRangesShown(ol_plugin self, int32_t* outShown) noexcept {
    if (self.value == 0 || outShown == nullptr) return OL_ERR_INVALID_ARG;
    const BackendSnapshot snap = Backend();
    if (!snap.bound) return OL_ERR_UNSUPPORTED;
    if (snap.be.getRangesShown != nullptr) {
        int32_t shown = 0;
        const ol_result rc = snap.be.getRangesShown(&shown, snap.userData);
        if (rc != OL_OK) return rc;
        *outShown = shown != 0 ? 1 : 0;
        return OL_OK;
    }
    /* No live modifier-key state from the host: the votes decide. */
    *outShown = EffectiveVote() == OL_RANGE_VOTE_SHOW ? 1 : 0;
    return OL_OK;
}

/* ---- Formatting [TT-04, TT-05] ------------------------------------------------ */

ol_result StringsUiService::FormatStatLine(ol_plugin self, uint32_t statId, uint32_t layer, int32_t value,
                                           ol_unit item, const ol_uix_text_sink* text) noexcept {
    if (self.value == 0 || !SinkUsable(text)) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.formatStatLine == nullptr) return OL_ERR_UNSUPPORTED;
    return snap.be.formatStatLine(statId, layer, value, ref, text, snap.userData);
}

ol_result StringsUiService::FormatItemProperties(ol_plugin self, ol_unit item,
                                                 const ol_uix_text_sink* text) noexcept {
    if (self.value == 0 || item.value == 0 || !SinkUsable(text)) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.formatItemProperties == nullptr) return OL_ERR_UNSUPPORTED;
    return snap.be.formatItemProperties(ref, text, snap.userData);
}

ol_result StringsUiService::FormatItemDescription(ol_plugin self, ol_unit item,
                                                  const ol_uix_text_sink* text) noexcept {
    if (self.value == 0 || item.value == 0 || !SinkUsable(text)) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.formatItemDescription == nullptr) return OL_ERR_UNSUPPORTED;
    return snap.be.formatItemDescription(ref, text, snap.userData);
}

ol_result StringsUiService::FormatSkillDescription(ol_plugin self, uint32_t skillId, ol_unit unit,
                                                   const ol_uix_text_sink* text) noexcept {
    if (self.value == 0 || !SinkUsable(text)) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(unit, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.formatSkillDescription == nullptr) return OL_ERR_UNSUPPORTED;
    return snap.be.formatSkillDescription(skillId, ref, text, snap.userData);
}

ol_result StringsUiService::GetStringToSink(ol_plugin self, uint32_t id, const char* key, const char* locale,
                                            const ol_uix_text_sink* text) noexcept {
    if (self.value == 0 || !SinkUsable(text)) return OL_ERR_INVALID_ARG;
    const bool byKey = id == 0;
    if (byKey && (key == nullptr || key[0] == '\0')) return OL_ERR_INVALID_ARG;
    try {
        const ol_localization_api* loc = nullptr;
        {
            std::lock_guard lock(mutex_);
            loc = localization_;
        }
        std::string found;
        bool have = false;
        if (loc != nullptr) {
            ol_result rc = OL_ERR_NOT_FOUND;
            if (byKey) {
                uint32_t keyId = 0;
                if (loc->lookupKey != nullptr && loc->getStringByKey != nullptr &&
                    loc->lookupKey(self, key, &keyId) == OL_OK) {
                    rc = BackendText(
                        [&](char* b, size_t c, size_t* l) { return loc->getStringByKey(self, key, locale, b, c, l); },
                        found);
                }
            } else if (loc->getString != nullptr) {
                rc = BackendText([&](char* b, size_t c, size_t* l) { return loc->getString(self, id, locale, b, c, l); },
                                 found);
            }
            if (rc == OL_OK) {
                have = true;
            } else if (rc != OL_ERR_NOT_FOUND) {
                return rc;
            }
        }
        if (!have) {
            std::string effectiveLocale = locale != nullptr ? locale : "";
            if (effectiveLocale.empty() && loc != nullptr && loc->getLocale != nullptr) {
                BackendText([&](char* b, size_t c, size_t* l) { return loc->getLocale(self, b, c, l); },
                            effectiveLocale);
            }
            if (RunMissingChain(id, byKey ? key : "", effectiveLocale.c_str(), &found) != OL_DECIDE_HANDLED) {
                return OL_ERR_NOT_FOUND;
            }
        }
        return AppendToSink(text, found);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result StringsUiService::SetWidgetLongText(ol_plugin self, ol_widget widget, int32_t tooltip, const char* text,
                                              size_t length) noexcept {
    if (self.value == 0 || widget.value == 0) return OL_ERR_INVALID_ARG;
    if (text == nullptr && length != 0) return OL_ERR_INVALID_ARG;
    if (text == nullptr) text = "";
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.setWidgetLongText == nullptr) return OL_ERR_UNSUPPORTED;
    return snap.be.setWidgetLongText(widget.value, tooltip != 0 ? 1 : 0, text, length, snap.userData);
}

/* ---- Tooltip geometry [TT-12] -------------------------------------------------- */

ol_result StringsUiService::GetTooltipBounds(ol_plugin self, uint32_t kind, ol_rect* outBounds) noexcept {
    if (self.value == 0 || outBounds == nullptr || kind > OL_TOOLTIP_UNIT) return OL_ERR_INVALID_ARG;
    const BackendSnapshot snap = Backend();
    if (!snap.bound) return OL_ERR_UNSUPPORTED;
    if (snap.be.getTooltipBounds != nullptr) {
        ol_rect r{};
        const ol_result rc = snap.be.getTooltipBounds(kind, &r, snap.userData);
        if (rc == OL_OK) *outBounds = r;
        return rc;
    }
    /* The host reports tooltips through tooltipShown only: answer from that. */
    std::lock_guard lock(mutex_);
    const VisibleTooltip* best = nullptr;
    for (const VisibleTooltip& v : visible_) {
        if (kind != 0 && v.kind != kind) continue;
        if (best == nullptr || v.serial > best->serial) best = &v;
    }
    if (best == nullptr) return OL_ERR_NOT_FOUND;
    *outBounds = best->bounds;
    return OL_OK;
}

/* ---- Assets [UI-12, UI-13, DT-06] ------------------------------------------------ */

ol_result StringsUiService::GetItemArtPath(ol_plugin self, ol_unit item, char* buffer, size_t capacity,
                                           size_t* outLength) noexcept {
    if (self.value == 0 || item.value == 0) return OL_ERR_INVALID_ARG;
    ol_result rc = CheckTextOut(buffer, capacity, outLength);
    if (rc != OL_OK) return rc;
    ol_unit_ref ref{};
    rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getItemArtPath == nullptr) return OL_ERR_UNSUPPORTED;
    try {
        std::string path;
        rc = BackendText([&](char* b, size_t c, size_t* l) { return snap.be.getItemArtPath(ref, b, c, l, snap.userData); },
                         path);
        if (rc != OL_OK) return rc;
        return CopyOutText(path, buffer, capacity, outLength);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result StringsUiService::GetSkillIcon(ol_plugin self, uint32_t skillId, ol_skill_icon* out) noexcept {
    if (self.value == 0) return OL_ERR_INVALID_ARG;
    ol_result rc = CheckOutStruct(out);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getSkillIcon == nullptr) return OL_ERR_UNSUPPORTED;
    ol_skill_icon full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    rc = snap.be.getSkillIcon(skillId, &full, snap.userData);
    if (rc != OL_OK) return rc;
    full.spritePath[sizeof(full.spritePath) - 1] = '\0';
    CopyOutStruct(out, &full, CallerSize(out), kSkillIconFields);
    return OL_OK;
}

ol_result StringsUiService::GetRowAssetName(ol_plugin self, ol_table table, uint32_t row, uint32_t assetKind,
                                            char* buffer, size_t capacity, size_t* outLength) noexcept {
    if (self.value == 0 || table.value == 0) return OL_ERR_INVALID_ARG;
    if (assetKind < OL_ASSET_ICON || assetKind > OL_ASSET_EFFECT) return OL_ERR_INVALID_ARG;
    ol_result rc = CheckTextOut(buffer, capacity, outLength);
    if (rc != OL_OK) return rc;
    const Resolvers r = CurrentResolvers();
    char name[128] = {};
    if (r.tableName == nullptr || !r.tableName(r.context, table, name, sizeof(name))) return OL_ERR_STALE_HANDLE;
    name[sizeof(name) - 1] = '\0';
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getRowAssetName == nullptr) return OL_ERR_UNSUPPORTED;
    try {
        std::string asset;
        rc = BackendText(
            [&](char* b, size_t c, size_t* l) { return snap.be.getRowAssetName(name, row, assetKind, b, c, l, snap.userData); },
            asset);
        if (rc != OL_OK) return rc;
        return CopyOutText(asset, buffer, capacity, outLength);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

/* ---- Skills [WU-09] ------------------------------------------------------------ */

ol_result StringsUiService::GetSkillLevel(ol_plugin self, ol_unit unit, uint32_t skillId,
                                          ol_skill_level* out) noexcept {
    if (self.value == 0 || unit.value == 0) return OL_ERR_INVALID_ARG;
    ol_result rc = CheckOutStruct(out);
    if (rc != OL_OK) return rc;
    ol_unit_ref ref{};
    rc = ToRef(unit, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getSkillLevel == nullptr) return OL_ERR_UNSUPPORTED;
    ol_skill_level full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    rc = snap.be.getSkillLevel(ref, skillId, &full, snap.userData);
    if (rc != OL_OK) return rc;
    full.skillId = skillId;
    CopyOutStruct(out, &full, CallerSize(out), kSkillLevelFields);
    return OL_OK;
}

ol_result StringsUiService::EvalSkillFormula(ol_plugin self, ol_unit unit, uint32_t skillId, uint32_t level,
                                             const char* column, int64_t* outValue) noexcept {
    if (self.value == 0 || unit.value == 0 || outValue == nullptr) return OL_ERR_INVALID_ARG;
    if (column == nullptr || column[0] == '\0' || ::strnlen(column, 64) >= 64) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(unit, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.evalSkillFormula == nullptr) return OL_ERR_UNSUPPORTED;
    int64_t v = 0;
    const ol_result brc = snap.be.evalSkillFormula(ref, skillId, level, column, &v, snap.userData);
    if (brc == OL_OK) *outValue = v;
    return brc;
}

/* ---- Item facts [IT-16, IT-17, IT-24] -------------------------------------------- */

ol_result StringsUiService::EnumItemStatSources(ol_plugin self, ol_unit item, ol_item_stat_source* out,
                                                uint32_t capacity, uint32_t* outCount) noexcept {
    if (self.value == 0 || item.value == 0 || outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (out == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    const uint32_t stride = capacity > 0 ? out->structSize : 0u;
    if (capacity > 0 && stride < 4u) return OL_ERR_BAD_STRUCT_SIZE;
    ol_unit_ref ref{};
    ol_result rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.enumItemStatSources == nullptr) return OL_ERR_UNSUPPORTED;
    try {
        std::vector<ol_item_stat_source> all(64);
        uint32_t total = 0;
        for (int attempt = 0; attempt < 4; ++attempt) {
            for (auto& e : all) {
                e = ol_item_stat_source{};
                e.structSize = static_cast<uint32_t>(sizeof(e));
            }
            total = 0;
            rc = snap.be.enumItemStatSources(ref, all.data(), static_cast<uint32_t>(all.size()), &total,
                                             snap.userData);
            if (rc == OL_ERR_BUFFER_TOO_SMALL && total > all.size() && total <= kMaxBackendEntries) {
                all.resize(total);
                continue;
            }
            break;
        }
        if (rc != OL_OK) return rc == OL_ERR_BUFFER_TOO_SMALL ? OL_ERR_INTERNAL : rc;
        total = std::min<uint32_t>(total, static_cast<uint32_t>(all.size()));
        const uint32_t n = std::min(capacity, total);
        auto* base = reinterpret_cast<unsigned char*>(out);
        for (uint32_t i = 0; i < n; ++i) {
            CopyOutStruct(base + static_cast<size_t>(i) * stride, &all[i], stride, kStatSourceFields);
        }
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result StringsUiService::CanAffixRoll(ol_plugin self, ol_unit item, uint32_t affixId,
                                         int32_t* outAllowed) noexcept {
    if (self.value == 0 || item.value == 0 || outAllowed == nullptr) return OL_ERR_INVALID_ARG;
    ol_unit_ref ref{};
    const ol_result rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.canAffixRoll == nullptr) return OL_ERR_UNSUPPORTED;
    int32_t allowed = 0;
    const ol_result brc = snap.be.canAffixRoll(ref, affixId, &allowed, snap.userData);
    if (brc == OL_OK) *outAllowed = allowed != 0 ? 1 : 0;
    return brc;
}

ol_result StringsUiService::GetItemPrice(ol_plugin self, ol_unit item, uint32_t kind, ol_unit vendor,
                                         int64_t* outGold) noexcept {
    if (self.value == 0 || item.value == 0 || outGold == nullptr) return OL_ERR_INVALID_ARG;
    if (kind < OL_PRICE_SELL || kind > OL_PRICE_REPAIR) return OL_ERR_INVALID_ARG;
    ol_unit_ref itemRef{};
    ol_unit_ref vendorRef{};
    ol_result rc = ToRef(item, &itemRef);
    if (rc == OL_OK) rc = ToRef(vendor, &vendorRef);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getItemPrice == nullptr) return OL_ERR_UNSUPPORTED;
    int64_t gold = 0;
    const ol_result brc = snap.be.getItemPrice(itemRef, kind, vendorRef, &gold, snap.userData);
    if (brc == OL_OK) *outGold = gold;
    return brc;
}

ol_result StringsUiService::GetItemCollection(ol_plugin self, ol_unit item, ol_item_collection* out) noexcept {
    if (self.value == 0 || item.value == 0) return OL_ERR_INVALID_ARG;
    ol_result rc = CheckOutStruct(out);
    if (rc != OL_OK) return rc;
    ol_unit_ref ref{};
    rc = ToRef(item, &ref);
    if (rc != OL_OK) return rc;
    const BackendSnapshot snap = Backend();
    if (!snap.bound || snap.be.getItemCollection == nullptr) return OL_ERR_UNSUPPORTED;
    ol_item_collection full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    rc = snap.be.getItemCollection(ref, &full, snap.userData);
    if (rc != OL_OK) return rc;
    CopyOutStruct(out, &full, CallerSize(out), kCollectionFields);
    return OL_OK;
}

/* ---- Decision points --------------------------------------------------------------- */

uint32_t StringsUiService::DecideFormatStat(uint32_t descId, uint32_t statId, uint32_t layer, int32_t value,
                                            int32_t value2, uint32_t context, ol_unit_ref item,
                                            const ol_uix_text_sink* text) noexcept {
    DepthGuard depth;
    if (!depth.Entered() || !SinkUsable(text)) return OL_DECIDE_PASS;
    try {
        const std::vector<Hook> chain = Chain(Kind::Formatter, descId);
        if (chain.empty()) return OL_DECIDE_PASS;
        const Resolvers r = CurrentResolvers();
        ol_stat_format_query q{};
        q.structSize = static_cast<uint32_t>(sizeof(q));
        q.descId = descId;
        q.statId = statId;
        q.layer = layer;
        q.value = value;
        q.value2 = value2;
        q.context = context;
        q.item = (IsNullRef(item) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, item);
        for (const Hook& h : chain) {
            if (!Live(h.handle)) continue;
            /* A staging sink: what a formatter writes reaches the host only
             * when it answers HANDLED. */
            TextSink staging(text->maxBytes);
            const uint32_t d = h.formatFn(&q, staging.Sink(), h.userData);
            if (d == OL_DECIDE_HANDLED) {
                AppendToSink(text, staging.Text());
                return OL_DECIDE_HANDLED;
            }
            if (d == OL_DECIDE_CONSUME) {
                Log(ol_plugin{h.plugin}, "strings_ui: a stat formatter cannot CONSUME; counted as PASS");
            }
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

void StringsUiService::DecideSkillTooltip(uint32_t skillId, uint32_t baseLevel, uint32_t finalLevel,
                                          uint32_t nextLevel, ol_unit_ref owner,
                                          const ol_tooltip_editor* lines) noexcept {
    DepthGuard depth;
    if (!depth.Entered() || lines == nullptr || lines->structSize < sizeof(ol_tooltip_editor)) return;
    try {
        const std::vector<Hook> chain = Chain(Kind::SkillTooltip, 0);
        if (chain.empty()) return;
        const Resolvers r = CurrentResolvers();
        ol_skill_tooltip_query q{};
        q.structSize = static_cast<uint32_t>(sizeof(q));
        q.skillId = skillId;
        q.baseLevel = baseLevel;
        q.finalLevel = finalLevel;
        q.nextLevel = nextLevel;
        q.unit = (IsNullRef(owner) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, owner);
        for (const Hook& h : chain) {
            if (!Live(h.handle)) continue;
            const uint32_t d = h.skillFn(&q, lines, h.userData);
            if (d == OL_DECIDE_HANDLED) return;
            if (d == OL_DECIDE_CONSUME) {
                Log(ol_plugin{h.plugin}, "strings_ui: a skill tooltip listener cannot CONSUME; counted as PASS");
            }
        }
    } catch (...) {
    }
}

uint32_t StringsUiService::RunRangeChain(ol_unit_ref /*item*/, ol_unit itemHandle, uint32_t statId,
                                         uint32_t layer, int32_t value, int32_t* ioHasRange, int32_t* ioMin,
                                         int32_t* ioMax) noexcept {
    try {
        const std::vector<Hook> chain = Chain(Kind::StatRange, 0);
        uint32_t result = OL_DECIDE_PASS;
        for (const Hook& h : chain) {
            if (!Live(h.handle)) continue;
            ol_stat_range_query q{};
            q.structSize = static_cast<uint32_t>(sizeof(q));
            q.statId = statId;
            q.layer = layer;
            q.value = value;
            q.rangeMin = *ioMin;
            q.rangeMax = *ioMax;
            q.hasRange = *ioHasRange != 0 ? 1u : 0u;
            q.item = itemHandle;
            int32_t mn = *ioMin;
            int32_t mx = *ioMax;
            const uint32_t d = h.rangeFn(&q, &mn, &mx, h.userData);
            if (d == OL_DECIDE_CONSUME) return OL_DECIDE_CONSUME;
            if (d == OL_DECIDE_HANDLED || mn != *ioMin || mx != *ioMax) {
                /* HANDLED (or a PASS that wrote an answer) becomes the next
                 * provider's rangeMin/rangeMax. */
                *ioMin = std::min(mn, mx);
                *ioMax = std::max(mn, mx);
                *ioHasRange = 1;
                result = OL_DECIDE_HANDLED;
            }
            if (d == OL_DECIDE_HANDLED) break;
        }
        return result;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

uint32_t StringsUiService::DecideStatRange(ol_unit_ref item, uint32_t statId, uint32_t layer, int32_t value,
                                           int32_t hasRange, int32_t* ioMin, int32_t* ioMax) noexcept {
    DepthGuard depth;
    if (!depth.Entered() || ioMin == nullptr || ioMax == nullptr) return OL_DECIDE_PASS;
    const Resolvers r = CurrentResolvers();
    const ol_unit handle = (IsNullRef(item) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, item);
    int32_t has = hasRange;
    int32_t mn = *ioMin;
    int32_t mx = *ioMax;
    const uint32_t d = RunRangeChain(item, handle, statId, layer, value, &has, &mn, &mx);
    if (d == OL_DECIDE_HANDLED) {
        *ioMin = mn;
        *ioMax = mx;
    }
    return d;
}

uint32_t StringsUiService::RunMissingChain(uint32_t id, const char* key, const char* locale,
                                           std::string* outText) noexcept {
    try {
        const std::vector<Hook> chain = Chain(Kind::MissingString, 0);
        if (chain.empty()) return OL_DECIDE_PASS;
        ol_missing_string_query q{};
        q.structSize = static_cast<uint32_t>(sizeof(q));
        q.id = id;
        CopyBounded(q.key, sizeof(q.key), id == 0 ? key : "");
        CopyBounded(q.locale, sizeof(q.locale), locale);
        for (const Hook& h : chain) {
            if (!Live(h.handle)) continue;
            TextSink staging;
            const uint32_t d = h.missingFn(&q, staging.Sink(), h.userData);
            if (d == OL_DECIDE_HANDLED) {
                *outText = staging.Text();
                return OL_DECIDE_HANDLED;
            }
            if (d == OL_DECIDE_CONSUME) {
                Log(ol_plugin{h.plugin}, "strings_ui: a missing-string provider cannot CONSUME; counted as PASS");
            }
        }
    } catch (...) {
    }
    return OL_DECIDE_PASS;
}

uint32_t StringsUiService::DecideMissingString(uint32_t id, const char* key, const char* locale,
                                               const ol_uix_text_sink* text) noexcept {
    DepthGuard depth;
    if (!depth.Entered() || !SinkUsable(text)) return OL_DECIDE_PASS;
    if (id == 0 && (key == nullptr || key[0] == '\0')) return OL_DECIDE_PASS;
    try {
        std::string found;
        if (RunMissingChain(id, key, locale != nullptr ? locale : "", &found) != OL_DECIDE_HANDLED) {
            return OL_DECIDE_PASS;
        }
        AppendToSink(text, found);
        return OL_DECIDE_HANDLED;
    } catch (...) {
        return OL_DECIDE_PASS;
    }
}

ol_result StringsUiService::DecideSheetRows(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows,
                                            uint32_t capacity, uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (rows == nullptr && capacity > 0) return OL_ERR_INVALID_ARG;
    const uint32_t stride = capacity > 0 ? rows->structSize : 0u;
    if (capacity > 0 && stride < 4u) return OL_ERR_BAD_STRUCT_SIZE;
    DepthGuard depth;
    if (!depth.Entered()) {
        *outCount = 0;
        return OL_OK;
    }
    try {
        const std::vector<Hook> chain = Chain(Kind::SheetRows, section);
        const Resolvers r = CurrentResolvers();
        const ol_unit handle = (IsNullRef(unit) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, unit);
        std::vector<ol_sheet_row> all;
        for (const Hook& h : chain) {
            if (!Live(h.handle)) continue;
            std::vector<ol_sheet_row> local(h.maxRows);
            for (auto& row : local) {
                row = ol_sheet_row{};
                row.structSize = static_cast<uint32_t>(sizeof(row));
            }
            uint32_t n = 0;
            const ol_result rc = h.rowsFn(handle, local.data(), h.maxRows, &n, h.userData);
            if (rc != OL_OK) {
                Log(ol_plugin{h.plugin}, "strings_ui: a sheet-rows callback failed; its rows are skipped");
                continue;
            }
            n = std::min(n, h.maxRows);
            for (uint32_t i = 0; i < n; ++i) {
                TerminateRow(local[i]);
                local[i].structSize = static_cast<uint32_t>(sizeof(ol_sheet_row));
                all.push_back(local[i]);
            }
        }
        const uint32_t total = static_cast<uint32_t>(all.size());
        const uint32_t n = std::min(capacity, total);
        auto* base = reinterpret_cast<unsigned char*>(rows);
        for (uint32_t i = 0; i < n; ++i) {
            CopyOutStruct(base + static_cast<size_t>(i) * stride, &all[i], stride, kSheetRowFields);
        }
        *outCount = total;
        return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

void StringsUiService::NotifyTooltipShown(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds,
                                          int32_t shown) noexcept {
    if (kind < OL_TOOLTIP_ITEM || kind > OL_TOOLTIP_UNIT) return;
    try {
        std::lock_guard lock(mutex_);
        std::erase_if(visible_, [&](const VisibleTooltip& v) { return v.kind == kind; });
        if (shown != 0) visible_.push_back(VisibleTooltip{kind, bounds, nextSerial_++});
    } catch (...) {
        return;
    }
    const Resolvers r = CurrentResolvers();
    ol_event_tooltip ev{};
    ev.header.structSize = static_cast<uint32_t>(sizeof(ev));
    ev.header.eventId = shown != 0 ? OL_EVENT_TOOLTIP_SHOWN : OL_EVENT_TOOLTIP_HIDDEN;
    ev.header.source = ol_plugin{0};
    {
        std::lock_guard lock(mutex_);
        ev.header.sequence = nextSequence_++;
    }
    ev.kind = kind;
    ev.id = kind == OL_TOOLTIP_SKILL ? id : 0u;
    ev.subject = (IsNullRef(subject) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, subject);
    ev.bounds = bounds;
    Emit(&ev.header);
}

/* ---- TT-11 ----------------------------------------------------------------------- */

uint32_t StringsUiService::ApplyLoaderRangeLines(const ol_tooltip_editor* editor, ol_unit_ref item) noexcept {
    if (editor == nullptr || editor->structSize < sizeof(ol_tooltip_editor) || editor->count == nullptr ||
        editor->getLine == nullptr || editor->insertLine == nullptr) {
        return 0;
    }
    int32_t shown = 0;
    {
        const BackendSnapshot snap = Backend();
        if (snap.bound && snap.be.getRangesShown != nullptr) {
            if (snap.be.getRangesShown(&shown, snap.userData) != OL_OK) shown = 0;
        } else {
            shown = EffectiveVote() == OL_RANGE_VOTE_SHOW ? 1 : 0;
        }
    }
    if (shown == 0) return 0;
    DepthGuard depth;
    if (!depth.Entered()) return 0;
    try {
        const uint32_t count = editor->count(editor->context);
        std::vector<ol_tooltip_line> infos(count);
        for (uint32_t i = 0; i < count; ++i) {
            infos[i] = ol_tooltip_line{};
            infos[i].structSize = static_cast<uint32_t>(sizeof(ol_tooltip_line));
            TextSink scratch;
            if (editor->getLine(editor->context, i, &infos[i], scratch.Sink()) != OL_OK) {
                infos[i] = ol_tooltip_line{};
            }
        }
        auto covered = [&](const ol_tooltip_line& stat) {
            for (const ol_tooltip_line& l : infos) {
                if (l.statId != stat.statId || l.layer != stat.layer) continue;
                const bool loaderRange = (l.flags & OL_LINE_FLAG_LOADER_RANGE) != 0;
                const bool stockRange = (l.flags & OL_LINE_FLAG_RANGE) != 0 &&
                                        (l.flags & (OL_LINE_FLAG_STAT | OL_LINE_FLAG_PLUGIN)) == 0;
                if (loaderRange || stockRange) return true;
            }
            return false;
        };
        const Resolvers r = CurrentResolvers();
        const ol_unit handle = (IsNullRef(item) || r.refToUnit == nullptr) ? ol_unit{0} : r.refToUnit(r.context, item);
        struct Pending {
            uint32_t after;
            ol_tooltip_line info;
        };
        std::vector<Pending> pending;
        for (uint32_t i = 0; i < count; ++i) {
            const ol_tooltip_line& l = infos[i];
            if ((l.flags & OL_LINE_FLAG_STAT) == 0 || (l.flags & OL_LINE_FLAG_LOADER_RANGE) != 0) continue;
            if (covered(l)) continue;
            int32_t has = (l.flags & OL_LINE_FLAG_RANGE) != 0 ? 1 : 0;
            int32_t mn = l.rangeMin;
            int32_t mx = l.rangeMax;
            if (RunRangeChain(item, handle, l.statId, l.layer, l.value, &has, &mn, &mx) == OL_DECIDE_CONSUME) continue;
            if (has == 0) continue;
            ol_tooltip_line add{};
            add.structSize = static_cast<uint32_t>(sizeof(add));
            add.flags = OL_LINE_FLAG_RANGE | OL_LINE_FLAG_LOADER_RANGE;
            add.statId = l.statId;
            add.layer = l.layer;
            add.value = l.value;
            add.rangeMin = mn;
            add.rangeMax = mx;
            pending.push_back(Pending{i, add});
        }
        uint32_t added = 0;
        for (size_t k = pending.size(); k > 0; --k) {
            const Pending& p = pending[k - 1];
            char text[64];
            std::snprintf(text, sizeof(text), "(%d-%d)", static_cast<int>(p.info.rangeMin),
                          static_cast<int>(p.info.rangeMax));
            if (editor->insertLine(editor->context, p.after + 1u, text, &p.info) == OL_OK) ++added;
        }
        return added;
    } catch (...) {
        return 0;
    }
}

/* ---- C entries ---------------------------------------------------------------------- */

namespace {

template <class Fn>
ol_result Guarded(Fn&& fn) noexcept {
    StringsUiService* s = CurrentService();
    if (s == nullptr) return OL_ERR_UNAVAILABLE;
    try {
        return fn(*s);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
}

ol_result OL_CALL eRegisterStatFormatter(ol_plugin p, uint32_t d, ol_stat_format_fn cb, void* ud,
                                         ol_text_hook* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.RegisterStatFormatter(p, d, cb, ud, out); });
}
ol_result OL_CALL eAddSkillTooltipListener(ol_plugin p, int32_t pr, ol_skill_tooltip_fn cb, void* ud,
                                           ol_text_hook* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.AddSkillTooltipListener(p, pr, cb, ud, out); });
}
ol_result OL_CALL eAddStatRangeProvider(ol_plugin p, int32_t pr, ol_stat_range_fn cb, void* ud,
                                        ol_text_hook* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.AddStatRangeProvider(p, pr, cb, ud, out); });
}
ol_result OL_CALL eAddMissingStringProvider(ol_plugin p, int32_t pr, ol_missing_string_fn cb, void* ud,
                                            ol_text_hook* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.AddMissingStringProvider(p, pr, cb, ud, out); });
}
ol_result OL_CALL eAddSheetRows(ol_plugin p, const ol_sheet_rows_desc* d, ol_text_hook* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.AddSheetRows(p, d, out); });
}
ol_result OL_CALL eRemoveHook(ol_plugin p, ol_text_hook h) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.RemoveHook(p, h); });
}
ol_result OL_CALL eSetRangeVote(ol_plugin p, uint32_t v) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.SetRangeVote(p, v); });
}
ol_result OL_CALL eGetRangesShown(ol_plugin p, int32_t* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetRangesShown(p, out); });
}
ol_result OL_CALL eFormatStatLine(ol_plugin p, uint32_t st, uint32_t l, int32_t v, ol_unit it,
                                  const ol_uix_text_sink* t) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.FormatStatLine(p, st, l, v, it, t); });
}
ol_result OL_CALL eFormatItemProperties(ol_plugin p, ol_unit it, const ol_uix_text_sink* t) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.FormatItemProperties(p, it, t); });
}
ol_result OL_CALL eFormatItemDescription(ol_plugin p, ol_unit it, const ol_uix_text_sink* t) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.FormatItemDescription(p, it, t); });
}
ol_result OL_CALL eFormatSkillDescription(ol_plugin p, uint32_t sk, ol_unit u,
                                          const ol_uix_text_sink* t) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.FormatSkillDescription(p, sk, u, t); });
}
ol_result OL_CALL eGetStringToSink(ol_plugin p, uint32_t id, const char* k, const char* loc,
                                   const ol_uix_text_sink* t) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetStringToSink(p, id, k, loc, t); });
}
ol_result OL_CALL eSetWidgetLongText(ol_plugin p, ol_widget w, const char* t, size_t n) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.SetWidgetLongText(p, w, 0, t, n); });
}
ol_result OL_CALL eSetWidgetLongTooltip(ol_plugin p, ol_widget w, const char* t, size_t n) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.SetWidgetLongText(p, w, 1, t, n); });
}
ol_result OL_CALL eGetTooltipBounds(ol_plugin p, uint32_t k, ol_rect* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetTooltipBounds(p, k, out); });
}
ol_result OL_CALL eGetItemArtPath(ol_plugin p, ol_unit it, char* b, size_t c, size_t* l) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetItemArtPath(p, it, b, c, l); });
}
ol_result OL_CALL eGetSkillIcon(ol_plugin p, uint32_t sk, ol_skill_icon* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetSkillIcon(p, sk, out); });
}
ol_result OL_CALL eGetRowAssetName(ol_plugin p, ol_table t, uint32_t r, uint32_t k, char* b, size_t c,
                                   size_t* l) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetRowAssetName(p, t, r, k, b, c, l); });
}
ol_result OL_CALL eGetSkillLevel(ol_plugin p, ol_unit u, uint32_t sk, ol_skill_level* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetSkillLevel(p, u, sk, out); });
}
ol_result OL_CALL eEvalSkillFormula(ol_plugin p, ol_unit u, uint32_t sk, uint32_t lv, const char* col,
                                    int64_t* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.EvalSkillFormula(p, u, sk, lv, col, out); });
}
ol_result OL_CALL eEnumItemStatSources(ol_plugin p, ol_unit it, ol_item_stat_source* out, uint32_t c,
                                       uint32_t* n) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.EnumItemStatSources(p, it, out, c, n); });
}
ol_result OL_CALL eCanAffixRoll(ol_plugin p, ol_unit it, uint32_t a, int32_t* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.CanAffixRoll(p, it, a, out); });
}
ol_result OL_CALL eGetItemPrice(ol_plugin p, ol_unit it, uint32_t k, ol_unit v, int64_t* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetItemPrice(p, it, k, v, out); });
}
ol_result OL_CALL eGetItemCollection(ol_plugin p, ol_unit it, ol_item_collection* out) OL_NOEXCEPT_TYPE {
    return Guarded([&](StringsUiService& s) { return s.GetItemCollection(p, it, out); });
}

/* Core hooks: coreContext is the service. */
StringsUiService* Svc(void* ctx) noexcept { return static_cast<StringsUiService*>(ctx); }

uint32_t OL_CALL hFormatStat(uint32_t descId, uint32_t statId, uint32_t layer, int32_t value, int32_t value2,
                             uint32_t context, ol_unit_ref item, const ol_uix_text_sink* text,
                             void* ctx) OL_NOEXCEPT_TYPE {
    return ctx == nullptr ? OL_DECIDE_PASS
                          : Svc(ctx)->DecideFormatStat(descId, statId, layer, value, value2, context, item, text);
}
void OL_CALL hSkillTooltip(uint32_t skillId, uint32_t base, uint32_t fin, uint32_t next, ol_unit_ref owner,
                           const ol_tooltip_editor* lines, void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx != nullptr) Svc(ctx)->DecideSkillTooltip(skillId, base, fin, next, owner, lines);
}
uint32_t OL_CALL hStatRange(ol_unit_ref item, uint32_t statId, uint32_t layer, int32_t value, int32_t hasRange,
                            int32_t* ioMin, int32_t* ioMax, void* ctx) OL_NOEXCEPT_TYPE {
    return ctx == nullptr ? OL_DECIDE_PASS
                          : Svc(ctx)->DecideStatRange(item, statId, layer, value, hasRange, ioMin, ioMax);
}
uint32_t OL_CALL hMissingString(uint32_t id, const char* key, const char* locale, const ol_uix_text_sink* text,
                                void* ctx) OL_NOEXCEPT_TYPE {
    return ctx == nullptr ? OL_DECIDE_PASS : Svc(ctx)->DecideMissingString(id, key, locale, text);
}
ol_result OL_CALL hSheetRows(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows, uint32_t capacity,
                             uint32_t* outCount, void* ctx) OL_NOEXCEPT_TYPE {
    return ctx == nullptr ? OL_ERR_UNAVAILABLE : Svc(ctx)->DecideSheetRows(section, unit, rows, capacity, outCount);
}
void OL_CALL hTooltipShown(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds, int32_t shown,
                           void* ctx) OL_NOEXCEPT_TYPE {
    if (ctx != nullptr) Svc(ctx)->NotifyTooltipShown(kind, id, subject, bounds, shown);
}

} // namespace

void StringsUiService::FillTable() noexcept {
    std::memset(&table_, 0, sizeof(table_));
    table_.structSize = OL_STRINGS_UI_API_V1_SIZE;
    table_.version = OL_STRINGS_UI_VERSION;
    table_.registerStatFormatter = eRegisterStatFormatter;
    table_.addSkillTooltipListener = eAddSkillTooltipListener;
    table_.addStatRangeProvider = eAddStatRangeProvider;
    table_.addMissingStringProvider = eAddMissingStringProvider;
    table_.addSheetRows = eAddSheetRows;
    table_.removeHook = eRemoveHook;
    table_.setRangeVote = eSetRangeVote;
    table_.getRangesShown = eGetRangesShown;
    table_.formatStatLine = eFormatStatLine;
    table_.formatItemProperties = eFormatItemProperties;
    table_.formatItemDescription = eFormatItemDescription;
    table_.formatSkillDescription = eFormatSkillDescription;
    table_.getStringToSink = eGetStringToSink;
    table_.setWidgetLongText = eSetWidgetLongText;
    table_.setWidgetLongTooltip = eSetWidgetLongTooltip;
    table_.getTooltipBounds = eGetTooltipBounds;
    table_.getItemArtPath = eGetItemArtPath;
    table_.getSkillIcon = eGetSkillIcon;
    table_.getRowAssetName = eGetRowAssetName;
    table_.getSkillLevel = eGetSkillLevel;
    table_.evalSkillFormula = eEvalSkillFormula;
    table_.enumItemStatSources = eEnumItemStatSources;
    table_.canAffixRoll = eCanAffixRoll;
    table_.getItemPrice = eGetItemPrice;
    table_.getItemCollection = eGetItemCollection;
}

void StringsUiService::FillCoreHooks() noexcept {
    std::memset(&coreHooks_, 0, sizeof(coreHooks_));
    coreHooks_.structSize = OL_STRINGS_UI_CORE_HOOKS_V1_SIZE;
    coreHooks_.formatStat = hFormatStat;
    coreHooks_.skillTooltip = hSkillTooltip;
    coreHooks_.statRange = hStatRange;
    coreHooks_.missingString = hMissingString;
    coreHooks_.sheetRows = hSheetRows;
    coreHooks_.tooltipShown = hTooltipShown;
}

} // namespace openloader::strings_ui
