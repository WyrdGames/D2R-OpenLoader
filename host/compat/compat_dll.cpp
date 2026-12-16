// PRIVATE. Shared build of the public clean-room compat core: the D2RCore names and ordinals are
// real PE exports (thunks through olp_slots, KERNEL32 names as PE forwarders). No work in DllMain.

#include "compat_table.hpp"
#include "overrides.hpp"
#include "pinned_integrity.hpp"
#include "olp/bindings.h"
#include "olp/compat_api.h"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_seam.h"
#include <openloader_internal/plugin_strings.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <intrin.h>
#include <memory>
#include <string>
#include <vector>

namespace {

std::atomic<bool> g_bindCalled{false};
ol_cr_bindings_t* g_bindings = nullptr;   // lives for the process: the groups keep this pointer
ol_cr_export_table_t* g_exports = nullptr;

std::vector<std::string> g_standIns;  // names bound to stand-ins, in binding order
void standInFn() noexcept {}
alignas(16) uint8_t g_standInVar[256];

void setError(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

struct TableFree {
    void operator()(olp_bindings_t* t) const noexcept { olp_bindings_free(t); }
};
using TablePtr = std::unique_ptr<olp_bindings_t, TableFree>;

// The table's bytes come from the host, or from tablePath only when the host passed none; either way read once.
int32_t parseTable(const olp_bind_request* req, std::string& bytes, TablePtr& table, char* err, size_t cap) {
    if (req->tableBytes) {
        bytes.assign(req->tableBytes, req->tableByteLength);
    } else if (!olp::integrity::readFileBytes(std::filesystem::path(reinterpret_cast<const char8_t*>(req->tablePath)),
                                              bytes)) {
        setError(err, cap, "binding table: cannot read the file");
        return OLP_COMPAT_ERR_TABLE;
    }
    char terr[512] = {};
    table.reset(olp_bindings_parse(bytes.data(), bytes.size(), terr, sizeof terr));
    if (!table) {
        setError(err, cap, "binding table: %s", terr);
        return OLP_COMPAT_ERR_TABLE;
    }
    return OLP_COMPAT_OK;
}

// A pinned profile key or a pinned table key needs the pinned bytes; the profile key is the one the host trusts.
int32_t checkTablePin(const olp_bind_request* req, const std::string& bytes, const olp_bindings_t* table, char* err,
                      size_t cap) {
    const olp_image_info_t* image = table ? olp_bindings_image(table) : nullptr;
    const char* tableKey = image && image->key ? image->key : nullptr;
    const olp::integrity::PinSet* profilePins =
        req->imageKey ? olp::integrity::findBuiltinPins(req->imageKey) : nullptr;
    const olp::integrity::PinSet* tablePins =
        tableKey ? olp::integrity::findBuiltinPins(tableKey) : nullptr;
    const olp::integrity::PinSet* pins = profilePins ? profilePins : tablePins;
    if (!pins) return OLP_COMPAT_OK;
    if (!table) {
        setError(err, cap, "[OLP-INTEGRITY] image %s needs its pinned binding table", req->imageKey);
        return OLP_COMPAT_ERR_TABLE;
    }
    if (req->imageKey && (!tableKey || std::strcmp(tableKey, req->imageKey) != 0)) {
        setError(err, cap, "[OLP-INTEGRITY] binding table image key %s is not the profile key %s",
                 tableKey ? tableKey : "(none)", req->imageKey);
        return OLP_COMPAT_ERR_TABLE;
    }
    const olp::integrity::Result pin = olp::integrity::verifyBindingsBytes(*pins, bytes);
    if (!pin.ok()) {
        setError(err, cap, "[OLP-INTEGRITY] %s", pin.diagnostic.c_str());
        return OLP_COMPAT_ERR_TABLE;
    }
    return OLP_COMPAT_OK;
}

HMODULE selfModule() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&selfModule), &self);
    return self;
}

}  // namespace

extern "C" [[noreturn]] void olp_report_unbound(uint32_t slot) noexcept {
    char line[200];
    const bool known = slot < olp::compat::kSlotCount;
    std::snprintf(line, sizeof line, "OpenLoaderCompatCore: export ordinal %u (%s) called before olp_set_bindings\n",
                  known ? olp::compat::kSlots[slot].ordinal : 0u, known ? olp::compat::kSlots[slot].name : "?");
    OutputDebugStringA(line);
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
    __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}

extern "C" uint32_t olp_compat_abi_version(void) {
    return OLP_COMPAT_ABI_VERSION;
}

extern "C" const char* olp_compat_stand_in_name(uint32_t index) {
    return index < g_standIns.size() ? g_standIns[index].c_str() : nullptr;
}

extern "C" int32_t olp_handle_debug_mode_command(const char* args, char* outMessage, size_t outSize) {
    return ol_cr_session_handle_debug_mode_command(args, outMessage, outSize);
}

extern "C" uint32_t olp_compat_bindings_state(void) {
    return static_cast<uint32_t>(olp_bindings_state());
}

extern "C" int32_t olp_set_plugin_string_sources(const ol_plugin_string_source* sources, size_t count) {
    return ol_cr_set_plugin_string_sources(sources, count);
}

extern "C" void olp_sync_display_item_levels(void) {
    ol_cr_sync_display_item_levels();
}

extern "C" bool olp_are_saves_idle(void) {
    return !ol_cr_saves_has_inflight_writes() && ol_cr_frontend_save_system_idle();
}

extern "C" int32_t olp_set_bindings(const olp_bind_request* req, olp_compat_report* report, char* err, size_t errCap) {
    const bool hasPath = req && req->tablePath && *req->tablePath;
    if (!req || req->structSize < sizeof(olp_bind_request) || !req->imageBase || (!req->extras && req->extraCount) ||
        (!req->tableBytes && req->tableByteLength) || (req->tableBytes && hasPath) || !report ||
        report->structSize < sizeof(olp_compat_report)) {
        setError(err, errCap, "olp_set_bindings: invalid arguments");
        return OLP_COMPAT_ERR_INVALID_ARG;
    }

    olp_compat_report r{};
    r.structSize = sizeof r;
    r.abiVersion = OLP_COMPAT_ABI_VERSION;
    r.exportsExpected = OL_CR_EXPORT_TOTAL;
    r.thunkSlots = static_cast<uint32_t>(olp::compat::kSlotCount);
    r.forwarders = static_cast<uint32_t>(olp::compat::kForwarderCount);

    std::string bytes;
    TablePtr table;
    if (req->tableBytes || hasPath) {
        if (const int32_t rc = parseTable(req, bytes, table, err, errCap); rc != OLP_COMPAT_OK) {
            *report = r;
            return rc;
        }
    }
    if (const int32_t rc = checkTablePin(req, bytes, table.get(), err, errCap); rc != OLP_COMPAT_OK) {
        *report = r;
        return rc;
    }
    // A stand-in is only ever acceptable for the public fakegame image; every other image must bring real bindings.
    if (req->flags & OLP_BIND_REQUEST_STAND_INS) {
        const olp_image_info_t* image = table ? olp_bindings_image(table.get()) : nullptr;
        if (!image || !image->key || std::strcmp(image->key, OLP_STAND_IN_IMAGE_KEY) != 0) {
            setError(err, errCap, "olp_set_bindings: stand-ins are only for image %s", OLP_STAND_IN_IMAGE_KEY);
            return OLP_COMPAT_ERR_INVALID_ARG;
        }
    }
    if (g_bindCalled.exchange(true)) {
        setError(err, errCap, "olp_set_bindings: bindings were already set");
        return OLP_COMPAT_ERR_ALREADY_BOUND;
    }

    g_bindings = ol_cr_bindings_create();
    g_exports = ol_cr_export_table_create();
    if (!g_bindings || !g_exports) {
        setError(err, errCap, "olp_set_bindings: out of memory");
        return OLP_COMPAT_ERR_NO_MEMORY;
    }

    if (table) {
        char terr[512] = {};
        r.tableStubs = static_cast<uint32_t>(olp_bindings_stub_count(table.get()));
        const size_t applied = olp_bindings_apply(table.get(), req->imageBase, g_bindings, terr, sizeof terr);
        const size_t expected = olp_bindings_count(table.get());
        table.reset();
        if (applied != expected) {
            setError(err, errCap, "binding table: applied %zu of %zu entries: %s", applied, expected, terr);
            *report = r;
            return OLP_COMPAT_ERR_TABLE;
        }
        r.tableBindings = static_cast<uint32_t>(applied);
    }

    for (size_t i = 0; i < req->extraCount; ++i) {
        const olp_binding& b = req->extras[i];
        if (!b.name || !*b.name || b.kind > OLP_BIND_CONST || ol_cr_bindings_get(g_bindings, b.name, nullptr, nullptr)) {
            setError(err, errCap, "olp_set_bindings: host binding #%zu is malformed or already in the table", i);
            *report = r;
            return OLP_COMPAT_ERR_INVALID_ARG;
        }
        ol_cr_binding_value_t v{};
        if (b.kind == OLP_BIND_FN) v.fn = reinterpret_cast<void (*)(void)>(b.value);
        else if (b.kind == OLP_BIND_VAR) v.var = reinterpret_cast<void*>(b.value);
        else v.constant = b.value;
        if (!ol_cr_bindings_set(g_bindings, b.name, static_cast<ol_cr_binding_kind_t>(b.kind), v)) {
            setError(err, errCap, "olp_set_bindings: cannot store %s", b.name);
            *report = r;
            return OLP_COMPAT_ERR_NO_MEMORY;
        }
        ++r.extraBindings;
    }

    if (!ol_cr_bindings_is_bound(g_bindings, "game.fn.string_lookup_by_key", OL_CR_BIND_FN)) {
        ol_cr_binding_value_t v{};
        v.fn = reinterpret_cast<void (*)(void)>(&ol_cr_string_lookup_by_key);
        if (!ol_cr_bindings_set(g_bindings, "game.fn.string_lookup_by_key", OL_CR_BIND_FN, v)) {
            setError(err, errCap, "olp_set_bindings: cannot store game.fn.string_lookup_by_key");
            *report = r;
            return OLP_COMPAT_ERR_NO_MEMORY;
        }
    }

    if (req->flags & OLP_BIND_REQUEST_STAND_INS) {
        size_t groupCount = 0;
        const ol_cr_group_desc_t* groups = ol_cr_groups(&groupCount);
        for (size_t g = 0; g < groupCount; ++g) {
            for (const ol_cr_required_binding_t* need = groups[g].required; need && need->name; ++need) {
                if (ol_cr_bindings_is_bound(g_bindings, need->name, need->kind)) continue;
                ol_cr_binding_value_t v{};
                switch (need->kind) {
                case OL_CR_BIND_FN: v.fn = &standInFn; break;
                case OL_CR_BIND_VAR: v.var = g_standInVar; break;
                case OL_CR_BIND_FIELD: v.field = 1; break;
                case OL_CR_BIND_CONST: v.constant = 1; break;
                }
                if (!ol_cr_bindings_set(g_bindings, need->name, need->kind, v)) {
                    setError(err, errCap, "olp_set_bindings: cannot store stand-in %s", need->name);
                    *report = r;
                    return OLP_COMPAT_ERR_NO_MEMORY;
                }
                g_standIns.emplace_back(need->name);
            }
        }
    }

    if (const char* missing = ol_cr_first_unbound_required(g_bindings)) {
        setError(err, errCap, "olp_set_bindings: required binding %s is unbound", missing);
        *report = r;
        return OLP_COMPAT_ERR_REGISTRATION;
    }

    r.exportsRegistered = static_cast<uint32_t>(ol_cr_register_all(g_exports, g_bindings));
    if (r.exportsRegistered != OL_CR_EXPORT_TOTAL) {
        setError(err, errCap, "olp_set_bindings: registry produced %u exports", r.exportsRegistered);
        *report = r;
        return OLP_COMPAT_ERR_REGISTRATION;
    }

    for (size_t i = 0; i < olp::compat::kSlotCount; ++i) {
        const auto& s = olp::compat::kSlots[i];
        void* byOrdinal = ol_cr_export_table_find_by_ordinal(g_exports, s.ordinal);
        if (!byOrdinal || byOrdinal != ol_cr_export_table_find_by_name(g_exports, s.name)) {
            setError(err, errCap, "olp_set_bindings: export %s (ordinal %u) has no registry entry", s.name, static_cast<unsigned>(s.ordinal));
            *report = r;
            return OLP_COMPAT_ERR_UNFILLED_SLOT;
        }
        olp_slots[i] = reinterpret_cast<olp_slot_fn>(byOrdinal);
        ++r.slotsFilled;
    }

    olp::compat::OverrideCounts overrides;
    if (!olp::compat::installOverrides(g_bindings, overrides, err, errCap)) {
        *report = r;
        return OLP_COMPAT_ERR_OVERRIDE;
    }
    r.stageOverrides = overrides.stages;
    r.widgetOverrides = overrides.widget;
    r.keyOverrides = overrides.keys;

    const HMODULE self = selfModule();
    for (size_t i = 0; i < olp::compat::kForwarderCount; ++i) {
        const auto& f = olp::compat::kForwarders[i];
        const void* viaPe = self ? reinterpret_cast<const void*>(GetProcAddress(self, f.name)) : nullptr;
        if (viaPe != ol_cr_export_table_find_by_name(g_exports, f.name)) ++r.forwarderMismatches;
    }

    *report = r;
    return OLP_COMPAT_OK;
}
