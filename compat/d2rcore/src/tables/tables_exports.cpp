/*
 * tables_exports.cpp - All 33 Group 06 export implementations + registration.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "tables_internal.h"
#include "openloader/compat/d2rcore_charstats.hpp"
#include "openloader/compat/d2rcore_record.hpp"
#include <atomic>
#include <new>
#include <cmath>

using namespace ol::cr::tables;

namespace ol::cr::tables {
void ApplyDisplayItemLevels();
void ResetDisplayItemLevels();
} // namespace ol::cr::tables

// =====================================================================
// Section 2: Excel entry points (compiler entry points at contract depth)
// =====================================================================

// 2.1 InitializeDataTables (1025)
static void Exp_InitializeDataTables(bool quiet) {
    auto& ts = tls();
    bool base = g_tcs.BaseSnapshotRequested ? g_tcs.BaseSnapshotRequested() : false;
    auto get_lp = bfn<void*()>("game.fn.get_launch_parameters");
    void* params = get_lp ? get_lp() : nullptr;

    if (base && !params) {
        TablesLog("WARN", "launch parameters are unavailable for base TXT compilation");
        if (g_tcs.EndBaseSession) g_tcs.EndBaseSession();
        base = false;
    }

    int passes = base ? 2 : 1;
    auto orig = bfn<void(bool)>("game.fn.InitializeDataTables.original");
    auto unload = bfn<void(uint32_t)>("game.fn.unload_data_tables");
    auto txt_mode_off = bfld("game.field.launch_params.txt_mode");

    for (int pass = 0; pass < passes; ++pass) {
        bool is_base = (pass == 0 && base);
        bool overlay_removed = false;

        if (is_base) {
            ++ts.base_pass_counter;
            if (g_tcs.DetachModOverlay) overlay_removed = g_tcs.DetachModOverlay();
        }

        // Only txt_mode: txt_force would make the game write a .bin for every table into the game folder.
        bool saved_txt_mode = false;
        if (params && (is_base || ts.startup_trace_active)) {
            saved_txt_mode = fr<bool>(params, txt_mode_off);
            fw(params, txt_mode_off, true);
            ++ts.forced_txt_counter;
        }

        if (g_tcs.BeginBank) g_tcs.BeginBank();
        if (orig) orig(quiet);
        if (g_tcs.ApplyBankFixups) g_tcs.ApplyBankFixups();
        if (g_tcs.ValidateBank) g_tcs.ValidateBank();

        if (!quiet && ts.forced_txt_counter > 0) {
            if (g_tcs.WriteDataVersionBuild) g_tcs.WriteDataVersionBuild();
        }

        if (is_base) {
            if (g_tcs.EndBaseSession) g_tcs.EndBaseSession();
        } else {
            if (g_tcs.CommitBank) g_tcs.CommitBank();
        }

        if (params && (is_base || ts.startup_trace_active)) {
            fw(params, txt_mode_off, saved_txt_mode);
            --ts.forced_txt_counter;
        }

        if (overlay_removed) {
            if (!g_tcs.ReattachModOverlay || !g_tcs.ReattachModOverlay()) {
                TablesLog("ERROR",
                    "Unable to restore the active mod archive overlay "
                    "after base snapshot preparation.");
            }
        }

        if (is_base) --ts.base_pass_counter;
        if (pass == 0 && base && unload) unload(0);
    }

    if (g_tcs.FinishLoad) g_tcs.FinishLoad();
    if (g_tcs.ReleaseScratch) g_tcs.ReleaseScratch();
    if (g_tcs.PublishCompilePlan) g_tcs.PublishCompilePlan();
    ResetDisplayItemLevels();
    ApplyDisplayItemLevels();
}

// 2.2 LoadExcelTable (1038)
// Turns txt_mode on for one call and restores it on every exit; txt_force would make the game write .bin files.
class ForcedTxtScope {
public:
    explicit ForcedTxtScope(const char* table) {
        static constexpr const char* kGetLp = "game.fn.get_launch_parameters";
        static constexpr const char* kMode = "game.field.launch_params.txt_mode";
        const char* missing = nullptr;
        auto get_lp = bfn<void*()>(kGetLp);
        if (!get_lp) missing = kGetLp;
        else if (!ol_cr_bindings_is_bound(g_bind, kMode, OL_CR_BIND_FIELD)) missing = kMode;
        if (!missing && !(params_ = get_lp())) missing = "launch parameters (null)";
        if (missing) {
            params_ = nullptr;
            char msg[320];
            std::snprintf(msg, sizeof(msg),
                "Excel table %s is loaded without forcing TXT: %s is not bound.",
                table ? table : "(null)", missing);
            TablesLog("ERROR", msg);
            return;
        }
        mode_off_ = bfld(kMode);
        saved_mode_ = fr<bool>(params_, mode_off_);
        fw(params_, mode_off_, true);
    }
    ~ForcedTxtScope() {
        if (params_) fw(params_, mode_off_, saved_mode_);
    }
    bool forced() const { return params_ != nullptr; }
    ForcedTxtScope(const ForcedTxtScope&) = delete;
    ForcedTxtScope& operator=(const ForcedTxtScope&) = delete;

private:
    void* params_ = nullptr;
    intptr_t mode_off_ = 0;
    bool saved_mode_ = false;
};

namespace {

namespace charstats = ol::cr::charstats;

// The loader's row sink: slot 0 releases it, slot 1 returns storage for `*count` rows.
struct CharStatsSink {
    struct Vtbl {
        void (*release)(CharStatsSink*, int);
        void* (*allocate)(CharStatsSink*, const uint32_t*);
    };
    const Vtbl* vtbl;
    std::vector<charstats::TwoHanded> rows;
};

void ReleaseCharStatsSink(CharStatsSink*, int) {}

void* AllocateCharStatsRows(CharStatsSink* sink, const uint32_t* count) {
    sink->rows.assign(*count, {});
    return sink->rows.data();
}

constexpr CharStatsSink::Vtbl kCharStatsSinkVtbl = {&ReleaseCharStatsSink, &AllocateCharStatsRows};

using LoadExcelFn = void(uint32_t, const char*, const char*, const char*, void*, size_t, void*);

// Compiles only the two columns from the same TXT into our own rows; the game's rows are left as they are.
void CaptureCharStats(LoadExcelFn* load, uint32_t ds, const char* name, const char* bin_name,
                      bool txt_forced) {
    charstats::publish(ds, {});
    static constexpr ol_cr_required_binding_t kNeeded[] = {
        {"game.const.excel_field_stride", OL_CR_BIND_CONST},
        {"game.const.excel_field_end", OL_CR_BIND_CONST},
        {"game.const.excel_field_code", OL_CR_BIND_CONST},
        {"game.const.excel_field_byte", OL_CR_BIND_CONST},
        {"game.field.excel_field.name", OL_CR_BIND_FIELD},
        {"game.field.excel_field.type", OL_CR_BIND_FIELD},
        {"game.field.excel_field.offset", OL_CR_BIND_FIELD},
    };
    const char* missing = txt_forced ? nullptr : "forced TXT loading";
    for (const auto& need : kNeeded)
        if (!missing && !ol_cr_bindings_is_bound(g_bind, need.name, need.kind)) missing = need.name;
    char msg[256];
    if (missing) {
        std::snprintf(msg, sizeof(msg),
            "CharStats two-handed columns are not captured for game version %u: %s is missing.",
            ds, missing);
        TablesLog("ERROR", msg);
        return;
    }

    const auto stride = static_cast<size_t>(bcon("game.const.excel_field_stride"));
    std::vector<uint8_t> fields(3 * stride, 0);
    auto describe = [&](size_t i, const char* column, intptr_t type, size_t offset) {
        uint8_t* f = fields.data() + i * stride;
        fw(f, bfld("game.field.excel_field.name"), column);
        fw(f, bfld("game.field.excel_field.type"), static_cast<uint32_t>(type));
        fw(f, bfld("game.field.excel_field.offset"), static_cast<uint64_t>(offset));
    };
    describe(0, "TwoHandedOffHandRestrictItemType", bcon("game.const.excel_field_code"),
             offsetof(charstats::TwoHanded, restrict_item_type_code));
    describe(1, "TwoHandedDamageAsOneHanded", bcon("game.const.excel_field_byte"),
             offsetof(charstats::TwoHanded, damage_as_one_handed));
    describe(2, "end", bcon("game.const.excel_field_end"), 0);

    CharStatsSink sink{&kCharStatsSinkVtbl, {}};
    // An empty output name keeps a `-txt` run from writing these rows over the compiled table.
    load(ds, name, bin_name, "", fields.data(), sizeof(charstats::TwoHanded), &sink);

    if (sink.rows.empty()) {
        std::snprintf(msg, sizeof(msg),
            "CharStats two-handed columns are not captured for game version %u: no rows.", ds);
        TablesLog("ERROR", msg);
        return;
    }
    std::snprintf(msg, sizeof(msg),
        "CharStats two-handed columns captured for game version %u: %zu rows.", ds, sink.rows.size());
    TablesLog("INFO", msg);
    charstats::publish(ds, std::move(sink.rows));
}

} // namespace

static void Exp_LoadExcelTable(uint32_t ds, const char* name, void* a3,
    void* a4, void* fields, size_t rowSz, void* a7) {
    bool is_cube = name && (iequals(name, "cubemain") || iequals(name, "cubeserver"));
    void* use_fields = fields;
    size_t use_sz = rowSz;

    std::vector<uint8_t> field_copy;
    if (is_cube) {
        auto orig_sz = static_cast<size_t>(bcon("game.const.cube_row_size_original"));
        if (rowSz != orig_sz) TableFatal(name, kNoRow, "row size does not match the original cube row size");
        auto fld_max = static_cast<size_t>(bcon("game.const.excel_field_max"));
        auto type_off = bfld("game.field.excel_field.type");
        auto off_off  = bfld("game.field.excel_field.offset");
        auto end_val  = bcon("game.const.excel_field_end");
        auto ci_val   = bcon("game.const.excel_field_cube_input");
        auto ob_orig  = bcon("game.const.cube_output_base_original");
        auto os_orig  = bcon("game.const.cube_output_stride_original");
        auto ob_wide  = bcon("game.const.cube_output_base_widened");
        auto os_wide  = bcon("game.const.cube_output_stride_widened");
        auto fld_stride = static_cast<size_t>(bcon("game.const.excel_field_stride"));

        bool found_end = false;
        size_t count = 0;
        for (size_t i = 0; i < fld_max; ++i) {
            void* f = static_cast<char*>(fields) + i * fld_stride;
            if (fr<int32_t>(f, type_off) == end_val) { found_end = true; count = i + 1; break; }
        }
        if (!found_end) TableFatal(name, kNoRow, "field list has no end entry");

        field_copy.resize(count * fld_stride);
        std::memcpy(field_copy.data(), fields, count * fld_stride);

        for (size_t i = 0; i < count - 1; ++i) {
            void* f = field_copy.data() + i * fld_stride;
            if (fr<int32_t>(f, type_off) == ci_val) continue;
            auto off = fr<intptr_t>(f, off_off);
            if (off >= ob_orig) {
                intptr_t d = off - ob_orig;
                intptr_t noff = (d % os_orig) + (d / os_orig) * os_wide + ob_wide;
                fw(f, off_off, noff);
            }
        }
        use_fields = field_copy.data();
        use_sz = static_cast<size_t>(bcon("game.const.cube_row_size_widened"));
    }

    if (g_tcs.LoadTable) {
        g_tcs.LoadTable(ds, name, a3, a4, use_fields, use_sz, a7);
        return;
    }
    auto orig = bfn<void(uint32_t, const char*, void*, void*, void*, size_t, void*)>(
        "game.fn.LoadExcelTable.original");
    if (!orig) {
        TableFatal(name ? name : "(null)", kNoRow,
            "the game's table loader is not bound (game.fn.LoadExcelTable.original)");
    }
    // The image's field lists need not match the shipped compiled tables, so compile from TXT instead.
    ForcedTxtScope txt(name);
    if (name && iequals(name, "monpet")) tls().monpet_txt_forced = txt.forced();
    orig(ds, name, a3, a4, use_fields, use_sz, a7);
    if (name && iequals(name, "charstats"))
        CaptureCharStats(reinterpret_cast<LoadExcelFn*>(orig), ds, name,
                         static_cast<const char*>(a3), txt.forced());
}

// 2.3 CompileExcelFile (1039)
static uint32_t StringIdFieldLookup(const char* text);

static constexpr const char* kStringIdLookup = "game.fn.excel_string_id_lookup";

// A copy of the field list that routes the game's string id lookup to ours; empty when there is nothing to replace.
static std::vector<uint8_t> WithOwnStringIdLookup(const char* table, const void* fields) {
    static constexpr const char* kLookupField = "game.field.excel_field.lookup";
    static constexpr const char* kDefaultId = "game.var.default_string_id";
    if (!fields) return {};
    void* game_lookup = reinterpret_cast<void*>(bfn<uint32_t(const char*)>(kStringIdLookup));
    const char* missing = nullptr;
    if (!game_lookup) missing = kStringIdLookup;
    else if (!ol_cr_bindings_is_bound(g_bind, kLookupField, OL_CR_BIND_FIELD)) missing = kLookupField;
    else if (!bvar(kDefaultId)) missing = kDefaultId;
    if (missing) {
        char msg[320];
        std::snprintf(msg, sizeof(msg),
            "Excel table %s compiles unknown string keys with the game's own fallback id: %s is not bound.",
            table ? table : "(null)", missing);
        TablesLog("ERROR", msg);
        return {};
    }

    // excel_field_max bounds only the cube field-list buffer; other tables (missiles) have longer lists.
    // The game's lists always end, so this bound only stops a scan of a corrupt list.
    static constexpr size_t kFieldListScanLimit = 4096;
    const auto max = kFieldListScanLimit;
    const auto stride = static_cast<size_t>(bcon("game.const.excel_field_stride"));
    const auto type_off = bfld("game.field.excel_field.type");
    const auto end_val = bcon("game.const.excel_field_end");
    const auto lookup_off = bfld(kLookupField);
    const auto* first = static_cast<const uint8_t*>(fields);

    size_t count = 0;
    bool replace = false;
    while (count < max && fr<int32_t>(first + count * stride, type_off) != end_val) {
        replace |= fr<void*>(first + count * stride, lookup_off) == game_lookup;
        ++count;
    }
    if (count == max) TableFatal(table ? table : "(null)", kNoRow, "field list has no end entry");
    if (!replace) return {};

    std::vector<uint8_t> copy(first, first + (count + 1) * stride);
    for (size_t i = 0; i < count; ++i) {
        void* field = copy.data() + i * stride;
        if (fr<void*>(field, lookup_off) == game_lookup)
            fw(field, lookup_off, reinterpret_cast<void*>(&StringIdFieldLookup));
    }
    return copy;
}

static void Exp_CompileExcelFile(uint8_t ds, void* src, const char* name,
    void* fields, size_t rowSz, void* a6, bool a7) {
    auto& ts = tls();
    bool prev_diag = ts.string_diag_active;
    bool prev_err  = ts.string_diag_error;
    const char* prev_table = ts.string_diag_table;
    ts.string_diag_active = true;
    ts.string_diag_error  = false;
    ts.string_diag_table  = name;

    TcsTablePaths tp{};
    if (g_tcs.ResolveTablePaths) tp = g_tcs.ResolveTablePaths(ds, name);

    int rows = -1;
    auto src_rc = bfn<int(void*)>("game.fn.source_row_count");
    if (src && src_rc) {
        void* sd = fr<void*>(src, bfld("game.field.source.data"));
        if (sd) rows = src_rc(sd);
    }

    if (name) {
        if (iequals(name, "monpet") && g_tcs.PrepareMonPet)
            g_tcs.PrepareMonPet(ds, src, fields, a6);
        else if (iequals(name, "charstats") && g_tcs.PrepareCharStats)
            g_tcs.PrepareCharStats(ds, src, fields, a6);
        else if (iequals(name, "levels")) {
            if (g_tcs.CheckLevels) {
                const char* r = g_tcs.CheckLevels(src);
                if (r) ExcelDialogFatal(1, tp.path, r);
            }
            if (g_tcs.PrepareLevels) g_tcs.PrepareLevels(ds, src, fields, a6);
        }
    }

    auto orig = bfn<void(uint8_t, void*, const char*, void*, size_t, void*, bool)>(
        "game.fn.CompileExcelFile.original");
    std::vector<uint8_t> field_copy = WithOwnStringIdLookup(name, fields);
    if (orig) orig(ds, src, name, field_copy.empty() ? fields : field_copy.data(), rowSz, a6, a7);

    if (ts.string_diag_error)
        ExcelDialogFatal(1, tp.path && *tp.path ? tp.path : name,
            "a localization key is missing or the string reference pool is full; see the log");

    if (g_tcs.CaptureCompiledTable)
        g_tcs.CaptureCompiledTable(ds, name, fields, rowSz, rows);

    ts.string_diag_active = prev_diag;
    ts.string_diag_error  = prev_err;
    ts.string_diag_table  = prev_table;
}

// 2.4 LoadOrWriteExcelCodePage (1040)
static void Exp_LoadOrWriteExcelCodePage(uint8_t ds, const char* name,
                                         void* page) {
    auto orig = bfn<void(uint8_t, const char*, void*)>(
        "game.fn.LoadOrWriteExcelCodePage.original");
    if (!name || name[0] == '\0' || !page) {
        if (orig) orig(ds, name, page);
        return;
    }

    TcsPendingPage pending{};
    if (g_tcs.FindPendingPage) pending = g_tcs.FindPendingPage(ds, name);

    const uint8_t* resolved_bytes = nullptr;
    size_t resolved_size = 0;
    int r = 0;
    if (g_tcs.ResolveSharedPage)
        r = g_tcs.ResolveSharedPage(ds, name, page, &pending,
                                     &resolved_bytes, &resolved_size);

    if (r == 1) {
        if (!resolved_bytes || resolved_size == 0 ||
            resolved_size > 0xFFFFFFFFULL)
            ExcelDialogFatal(0, name,
                "the newly compiled page is empty or too large");
        auto vr = bfn<void(void*, int64_t)>("game.fn.vector_reserve");
        if (vr) vr(page, static_cast<int64_t>(resolved_size));
        auto dd = bfld("game.field.vector.data");
        auto cc = bfld("game.field.vector.count");
        void* d = fr<void*>(page, dd);
        if (!d)
            ExcelDialogFatal(0, name,
                "the resolved compiled page could not be copied into game memory");
        std::memcpy(d, resolved_bytes, resolved_size);
        fw(page, cc, static_cast<int64_t>(resolved_size));
        return;
    }
    if (r == 2)
        ExcelDialogFatal(0, name,
            "newly compiled formulas conflict with the shared page "
            "selected by another table");

    if (orig) orig(ds, name, page);
}

// 2.5 CreateExcelFile (1184)
// Returns the game's parsed Excel file; the game uses it straight after the call.
static void* Exp_CreateExcelFile(void* text) {
    auto orig = bfn<void*(void*)>("game.fn.CreateExcelFile.original");
    if (!orig) {
        TablesLog("ERROR", "CreateExcelFile: game.fn.CreateExcelFile.original is not bound");
        return nullptr;
    }
    auto dd = bfld("game.field.vector.data");
    auto cc = bfld("game.field.vector.count");

    char* data = static_cast<char*>(fr<void*>(text, dd));
    int64_t cnt = fr<int64_t>(text, cc);

    int64_t n = 0;
    for (int64_t i = 0; i < cnt; ++i) {
        if (data[i] == '\n' && (i == 0 || data[i-1] != '\r')) ++n;
    }

    if (n == 0 || cnt == 0) return orig(text);

    if (cnt < 0 || cnt + n < cnt)
        TableFatalHard("Excel text", kNoRow, "line endings exceed the buffer size limit");

    int64_t newlen = cnt + n;
    int64_t cap_val = VecCapacity(text);
    bool ext_val = VecExternal(text);

    if (cap_val >= newlen && !ext_val) {
        for (int64_t r = cnt - 1, w = newlen - 1; r >= 0; --r) {
            if (data[r] == '\n' && (r == 0 || data[r-1] != '\r')) {
                data[w--] = '\n';
                data[w--] = '\r';
            } else {
                data[w--] = data[r];
            }
        }
        fw(text, cc, newlen);
        return orig(text);
    }

    auto ff = mem_free_fn();
    char* nb = static_cast<char*>(mem_alloc_fn()(static_cast<size_t>(newlen), kTableAlign));
    if (!nb)
        TableFatalHard("Excel text", kNoRow, "line-ending buffer allocation failed");

    int64_t w = 0;
    for (int64_t i = 0; i < cnt; ++i) {
        if (data[i] == '\n' && (i == 0 || data[i-1] != '\r'))
            nb[w++] = '\r';
        nb[w++] = data[i];
    }

    if (ext_val) {
        uint8_t tmp_buf[128];
        std::memset(tmp_buf, 0, sizeof(tmp_buf));
        fw(tmp_buf, dd, static_cast<void*>(nb));
        fw(tmp_buf, cc, newlen);
        VecSetCapacity(tmp_buf, newlen, false);
        void* file = orig(tmp_buf);
        ff(nb);
        return file;
    }
    ff(data);
    fw(text, dd, static_cast<void*>(nb));
    fw(text, cc, newlen);
    VecSetCapacity(text, newlen, false);
    return orig(text);
}

// =====================================================================
// Section 3: Loaders and validators
// =====================================================================

// 3.1 LoadMonPetTable (1075)
static void Exp_LoadMonPetTable(uint32_t ds) {
    auto orig = bfn<void(uint32_t)>("game.fn.LoadMonPetTable.original");
    auto& ts = tls();
    ts.monpet_txt_forced = false;
    if (orig) orig(ds);
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    void* T = gt ? gt(ds) : nullptr;

    auto mp_rows_off = bfld("game.field.tables.monpet_rows");
    auto mp_cnt_off  = bfld("game.field.tables.monpet_count");

    // The original loads MonPet through 1038; the rows are kept only if 1038 forced txt_mode for that load.
    const bool no_tcs = !g_tcs.TakeMonPetCapture && !g_tcs.ReadView;
    if (no_tcs && ts.monpet_txt_forced) {
        void* rows = T ? fr<void*>(T, mp_rows_off) : nullptr;
        int32_t n = T ? fr<int32_t>(T, mp_cnt_off) : 0;
        char msg[192];
        if (rows && n > 0) {
            std::snprintf(msg, sizeof(msg),
                "MonPet keeps the %d rows the game loaded for game version %u; "
                "no table compiler is installed.", n, ds);
            TablesLog("INFO", msg);
        } else {
            std::snprintf(msg, sizeof(msg),
                "MonPet has no rows for game version %u: the game's loader produced none "
                "and no table compiler is installed.", ds);
            TablesLog("WARN", msg);
        }
        return;
    }
    auto row_stride  = static_cast<size_t>(bcon("game.const.monpet_row_stride"));
    auto alloc_fn    = mem_alloc_fn();
    auto free_fn     = mem_free_fn();

    const char* reason = nullptr;
    bool ok = false;

    do {
        if (!T) { reason = "the data-table bank is unavailable"; break; }
        void* tmp_rows = fr<void*>(T, mp_rows_off);
        int32_t tmp_cnt = fr<int32_t>(T, mp_cnt_off);
        if (!tmp_rows || tmp_cnt <= 0) {
            reason = "the retained target loader produced no temporary rows";
            break;
        }
        if (no_tcs) {
            reason = "the game's rows were not compiled from TXT and no table compiler is installed";
            break;
        }
        if (static_cast<uint32_t>(tmp_cnt) > 0xFFFFFFFFu) {
            reason = "the temporary target row count exceeds the supported range";
            break;
        }

        TcsMonPetCapture cap{};
        if (g_tcs.TakeMonPetCapture) cap = g_tcs.TakeMonPetCapture(ds);

        if (cap.found) {
            if (cap.count != tmp_cnt) {
                reason = "the compiled canonical rows do not match the temporary target rows";
                break;
            }
            void* mem = alloc_fn(static_cast<size_t>(tmp_cnt) * row_stride, kTableAlign);
            if (!mem) { reason = "canonical row storage allocation failed"; break; }
            std::memcpy(mem, cap.rows, static_cast<size_t>(tmp_cnt) * row_stride);

            void* old = fr<void*>(T, mp_rows_off);
            fw(T, mp_rows_off, mem);
            fw(T, mp_cnt_off, tmp_cnt);
            if (old && free_fn) free_fn(old);
            ok = true;
            break;
        }

        TcsViewResult view{};
        if (g_tcs.ReadView) view = g_tcs.ReadView(ds, "MonPet");
        if (!view.found) {
            reason = "no canonical runtime view was published by the controlled Excel loader";
            break;
        }
        if (view.row_size != row_stride) {
            reason = "the published canonical runtime view has the wrong row size";
            break;
        }
        if (view.count != tmp_cnt) {
            reason = "the published canonical runtime view does not match the temporary target row count";
            break;
        }

        void* mem = alloc_fn(static_cast<size_t>(tmp_cnt) * row_stride, kTableAlign);
        if (!mem) { reason = "canonical row storage allocation failed"; break; }
        std::memcpy(mem, view.rows, static_cast<size_t>(tmp_cnt) * row_stride);

        void* old = fr<void*>(T, mp_rows_off);
        fw(T, mp_rows_off, mem);
        fw(T, mp_cnt_off, tmp_cnt);
        if (old && free_fn) free_fn(old);
        ok = true;
    } while (false);

    if (!ok) {
        if (!reason) reason = "the canonical handoff failed for an unknown reason";
        char msg[512];
        std::snprintf(msg, sizeof(msg),
            "MonPet canonical rows were not installed for game version %u: %s.",
            ds, reason);
        TablesLog("REJECTED", msg);
        if (g_tcs.UnpublishView) g_tcs.UnpublishView(ds, "MonPet");
        if (T) {
            void* old = fr<void*>(T, mp_rows_off);
            if (old && free_fn) free_fn(old);
            fw(T, mp_rows_off, static_cast<void*>(nullptr));
            fw(T, mp_cnt_off, static_cast<int32_t>(0));
        }
    }
}

[[noreturn]] static void LevelCountFatal(const char* table, int32_t levels) {
    char msg[128];
    std::snprintf(msg, sizeof(msg),
        "Levels requires 1-65536 rows, including reserved row 0 (Levels has %d)", levels);
    TableFatalHard(table, kNoRow, msg);
}

// 3.2 LoadLevelsValidated (1162)
static void Exp_LoadLevelsValidated(uint8_t ds) {
    auto load = bfn<void(uint8_t)>("game.fn.load_levels");
    if (load) load(ds);
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    void* T = gt ? gt(static_cast<uint32_t>(ds)) : nullptr;

    auto lr_off = bfld("game.field.tables.levels.rows");
    auto lc_off = bfld("game.field.tables.levels.count");

    if (!T) TableFatal("Levels", kNoRow, "row storage is unavailable");
    void* rows = fr<void*>(T, lr_off);
    int32_t n = fr<int32_t>(T, lc_off);
    if (!rows || n == 0) TableFatal("Levels", kNoRow, "row storage is unavailable");
    if (n < 1 || n > 65536) LevelCountFatal("Levels", n);

    TableRows tr("Levels", "game.const.level_row_stride");
    auto id_off = bfld("game.field.level_row.id");
    auto act_off = bfld("game.field.level_row.act");
    char msg[128];
    for (int32_t i = 0; i < n; ++i) {
        void* row = tr(rows, i);
        int32_t id = fr<uint16_t>(row, id_off);
        int32_t act = fr<uint8_t>(row, act_off);
        if (id != i) {
            std::snprintf(msg, sizeof(msg),
                "Levels.Id must equal its zero-based row index (Id is %d)", id);
            TableFatalHard("Levels", i, msg);
        }
        if (act > 4) {
            std::snprintf(msg, sizeof(msg), "Levels.Act must be 0-4 (Act is %d)", act);
            TableFatalHard("Levels", i, msg);
        }
    }
}

// 3.3 LoadLevelDefsValidated (1163)
static void Exp_LoadLevelDefsValidated(uint8_t ds) {
    auto load = bfn<void(uint8_t)>("game.fn.load_level_defs");
    if (load) load(ds);
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    void* T = gt ? gt(static_cast<uint32_t>(ds)) : nullptr;

    if (!T) TableFatal("LevelDefs", kNoRow, "row storage is unavailable");
    auto ldr = bfld("game.field.tables.level_defs.rows");
    auto ldc = bfld("game.field.tables.level_defs.count");
    void* rows = fr<void*>(T, ldr);
    int32_t nld = fr<int32_t>(T, ldc);
    if (!rows || nld == 0) TableFatal("LevelDefs", kNoRow, "row storage is unavailable");

    auto lc = bfld("game.field.tables.levels.count");
    int32_t nl = fr<int32_t>(T, lc);
    if (nl < 1 || nl > 65536) LevelCountFatal("LevelDefs", nl);
    if (nl != nld) {
        char msg[160];
        std::snprintf(msg, sizeof(msg),
            "Levels and LevelDefs must have matching row counts (Levels %d, LevelDefs %d)", nl, nld);
        TableFatalHard("LevelDefs", kNoRow, msg);
    }
}

// 3.4 helpers
// Walks every chain of the game's name -> id hash index; the first node seen for an id wins.
static std::unordered_map<int32_t, const char*> name_index_first_names(
    const void* names, size_t count) {
    auto bucket_count = static_cast<size_t>(fr<uint64_t>(names, bfld("game.field.name_index.bucket_count")));
    auto* buckets = fr<char* const*>(names, bfld("game.field.name_index.buckets"));
    auto next_off = bfld("game.field.name_node.next");
    auto name_off = bfld("game.field.name_node.name");
    auto id_off   = bfld("game.field.name_node.id");

    std::unordered_map<int32_t, const char*> first_name;
    for (size_t b = 0; buckets && b < bucket_count; ++b) {
        for (const void* node = buckets[b]; node; node = fr<const void*>(node, next_off)) {
            int32_t id = fr<int32_t>(node, id_off);
            if (id >= 0 && static_cast<size_t>(id) < count && !first_name.count(id))
                first_name[id] = fr<const char*>(node, name_off);
        }
    }
    return first_name;
}

static void validate_table_common(const char* id_field_name, const char* stride_const,
    const char* tn, const void* rowspan, const void* names) {
    auto rs_first = bfld("game.field.row_span.first");
    auto rs_count = bfld("game.field.row_span.count");
    void* first = fr<void*>(rowspan, rs_first);
    auto count = static_cast<size_t>(fr<int64_t>(rowspan, rs_count));
    auto id_off = bfld(id_field_name);
    TableRows tr(tn, stride_const);

    std::unordered_set<int32_t> seen;
    for (size_t r = 0; r < count; ++r) {
        void* row = tr(first, static_cast<int64_t>(r));
        int32_t id = fr<uint16_t>(row, id_off);
        if (seen.count(id)) {
            char msg[64];
            std::snprintf(msg, sizeof(msg), "repeats ID %d", id);
            TableFatal(tn, static_cast<int64_t>(r), msg);
        }
        seen.insert(id);
    }

    if (!names) return;
    auto nc = static_cast<size_t>(fr<uint64_t>(names, bfld("game.field.name_index.count")));
    if (nc == 0) return;

    if (nc != count) {
        char msg[128];
        std::snprintf(msg, sizeof(msg),
            "%zu rows have %zu distinct names; the counts must match", count, nc);
        TableFatal(tn, kNoRow, msg);
    }

    auto first_name = name_index_first_names(names, count);
    for (size_t id = 0; id < count; ++id) {
        auto it = first_name.find(static_cast<int32_t>(id));
        if (it == first_name.end() || !it->second || it->second[0] == '\0') {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "ID %zu has a missing or empty name", id);
            TableFatal(tn, kNoRow, msg);
        }
    }
}

[[noreturn]] static void ValidationIncompleteFatal(const char* tn) {
    TableFatal(tn, kNoRow, "table validation could not complete");
}

static void Exp_ValidateSkillsTable(const char* tn, const void* rows,
                                    const void* names) {
    try {
        validate_table_common("game.field.skill_row.id", "game.const.skill_row_stride",
                              tn, rows, names);
    } catch (const ol::cr::record::Recover&) { throw;
    } catch (...) { ValidationIncompleteFatal(tn); }
}
static void Exp_ValidateMissileTable(const char* tn, const void* rows,
                                     const void* names) {
    try {
        validate_table_common("game.field.missile_row.id", "game.const.missile_row_stride",
                              tn, rows, names);
    } catch (const ol::cr::record::Recover&) { throw;
    } catch (...) { ValidationIncompleteFatal(tn); }
}

// 3.5 BuildItemTypeRelationships (1182)
[[noreturn]] static void ItemTypeRelationsFatal(int32_t rows, int64_t words) {
    char msg[160];
    std::snprintf(msg, sizeof(msg),
        "relationship storage does not match the loaded row count (%d rows, %lld words)",
        rows, static_cast<long long>(words));
    TableFatalHard("itemtypes", kNoRow, msg);
}

[[noreturn]] static void ItemTypeParentFatal(int32_t row, int32_t parent, bool circular) {
    char msg[128];
    std::snprintf(msg, sizeof(msg), circular
        ? "circular inheritance through parent ID %d (zero-based IDs)"
        : "invalid reference to parent ID %d (zero-based IDs)", parent);
    // A parent outside the table is a memory-safety check; a cycle is not.
    if (circular) TableFatal("itemtypes", row, msg);
    TableFatalHard("itemtypes", row, msg);
}

static size_t BuildItemTypeRelationships(void* tbl) {
    auto it_cnt_off = bfld("game.field.tables.item_types.count");
    auto it_rows_off = bfld("game.field.tables.item_types.rows");
    auto rel_off = bfld("game.field.tables.item_type_relations");
    auto rel_wc_off = bfld("game.field.tables.item_type_relations_wc");
    auto eq1_off = bfld("game.field.item_type_row.equiv1");
    auto eq2_off = bfld("game.field.item_type_row.equiv2");
    constexpr int B = 32;  // the game stores relation sets as 32-bit words
    TableRows tr("itemtypes", "game.const.item_type_row_stride");

    int32_t N = fr<int32_t>(tbl, it_cnt_off);
    if (N >= (1 << 30)) ItemTypeRelationsFatal(N, fr<int64_t>(tbl, rel_wc_off));
    int W = (N + B - 1) / B;
    int64_t expected_wc = static_cast<int64_t>(N) * W;
    int64_t actual_wc = fr<int64_t>(tbl, rel_wc_off);
    if (actual_wc != expected_wc) ItemTypeRelationsFatal(N, actual_wc);

    auto* words = static_cast<uint32_t*>(fr<void*>(tbl, rel_off));
    void* rows = fr<void*>(tbl, it_rows_off);

    enum State : uint8_t { UNVISITED, VISITING, DONE };
    std::vector<State> state(static_cast<size_t>(N), UNVISITED);
    std::vector<int32_t> order;
    order.reserve(static_cast<size_t>(N));

    struct Frame { int32_t node; int phase; };
    std::vector<Frame> stack;

    for (int32_t start = 0; start < N; ++start) {
        if (state[start] != UNVISITED) continue;
        stack.push_back({start, 0});
        while (!stack.empty()) {
            auto& f = stack.back();
            void* row = tr(rows, f.node);
            int32_t p1 = (f.node == 0) ? 0 : fr<int16_t>(row, eq1_off);
            int32_t p2 = (f.node == 0 || p1 <= 0) ? 0 : fr<int16_t>(row, eq2_off);

            if (f.phase == 0) {
                state[f.node] = VISITING;
                f.phase = 1;
                if (p1 > 0) {
                    if (p1 < 0 || p1 >= N) {
                        ItemTypeParentFatal(f.node, p1, false);
                    }
                    if (state[p1] == VISITING) {
                        ItemTypeParentFatal(f.node, p1, true);
                    }
                    if (state[p1] == UNVISITED) {
                        stack.push_back({p1, 0});
                        continue;
                    }
                }
            }
            if (f.phase == 1) {
                f.phase = 2;
                if (p2 > 0 && p2 != p1) {
                    if (p2 < 0 || p2 >= N) {
                        ItemTypeParentFatal(f.node, p2, false);
                    }
                    if (state[p2] == VISITING) {
                        ItemTypeParentFatal(f.node, p2, true);
                    }
                    if (state[p2] == UNVISITED) {
                        stack.push_back({p2, 0});
                        continue;
                    }
                }
            }
            state[f.node] = DONE;
            order.push_back(f.node);
            stack.pop_back();
        }
    }

    for (int32_t t : order) {
        uint32_t* dst = words + static_cast<size_t>(t) * static_cast<size_t>(W);
        void* row = tr(rows, t);
        int32_t p1 = (t == 0) ? 0 : fr<int16_t>(row, eq1_off);
        int32_t p2 = (t == 0 || p1 <= 0) ? 0 : fr<int16_t>(row, eq2_off);

        if (p1 > 0 && p1 < N) {
            const uint32_t* src = words + static_cast<size_t>(p1) * static_cast<size_t>(W);
            std::memcpy(dst, src, static_cast<size_t>(W) * sizeof(uint32_t));
        } else {
            std::memset(dst, 0, static_cast<size_t>(W) * sizeof(uint32_t));
        }
        if (p2 > 0 && p2 != p1 && p2 < N) {
            const uint32_t* src = words + static_cast<size_t>(p2) * static_cast<size_t>(W);
            for (int i = 0; i < W; ++i) dst[i] |= src[i];
        }
        dst[0] |= 1U;
        dst[t / B] |= (1U << (t % B));
    }

    return static_cast<size_t>(N);
}

static size_t Exp_BuildItemTypeRelationships(void* tbl) {
    try {
        return BuildItemTypeRelationships(tbl);
    } catch (const ol::cr::record::Recover&) { throw;
    } catch (...) { ValidationIncompleteFatal("itemtypes"); }
}

// 3.6 LinkGemRows (1181)
static void Exp_LinkGemRows(void* tbl) {
    auto gc_off = bfld("game.field.tables.gems.count");
    auto ic_off = bfld("game.field.tables.items.count");
    auto gr_off = bfld("game.field.tables.gems.rows");
    auto ir_off = bfld("game.field.tables.items.rows");
    auto gi_off = bfld("game.field.gem_row.item_index");
    auto ig_off = bfld("game.field.item_record.gem_index");
    TableRows gem_row("gems", "game.const.gem_row_stride");
    TableRows item_row("items", "game.const.item_record_stride");

    int32_t G = fr<int32_t>(tbl, gc_off);
    int32_t I = fr<int32_t>(tbl, ic_off);
    if (G >= (1 << 30) || G > I) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "%d gem rows exceed the %d item rows", G, I);
        TableFatalHard("gems", kNoRow, msg);
    }
    if (G == 0) return;

    void* gems = fr<void*>(tbl, gr_off);
    void* items = fr<void*>(tbl, ir_off);

    for (int32_t g = 0; g < G; ++g) {
        void* gr = gem_row(gems, g);
        int32_t idx = fr<int32_t>(gr, gi_off);
        if (idx >= 0 && idx >= I) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "item index %d is past the %d item rows", idx, I);
            TableFatalHard("gems", g, msg);
        }
    }

    for (int32_t i = 0; i < G; ++i) {
        void* ir = item_row(items, i);
        fw(ir, ig_off, static_cast<int32_t>(-1));
    }

    for (int32_t g = 0; g < G; ++g) {
        void* gr = gem_row(gems, g);
        int32_t idx = fr<int32_t>(gr, gi_off);
        if (idx >= 0) {
            void* ir = item_row(items, idx);
            fw(ir, ig_off, g);
        }
    }
}

// =====================================================================
// Section 4: Container operations
// =====================================================================

// 4.1 ResizeClassicItemIndexes (1173)
static void Exp_ResizeClassicItemIndexes(void* v, size_t n) {
    auto es = static_cast<size_t>(bcon("game.const.classic_index_element_size"));
    VecResize(v, static_cast<int64_t>(n), es);
}

// 4.2 ResizeCubeRows (1174)
static void* Exp_ResizeCubeRows(void* h, const size_t* n) {
    static constexpr const char* kRows = "game.field.cube_rows_holder.rows";
    if (!ol_cr_bindings_is_bound(g_bind, kRows, OL_CR_BIND_FIELD)) {
        TableFatal("cubemain", kNoRow, "cube rows vector is not bound");
    }
    void* v = h ? fr<void*>(h, bfld(kRows)) : nullptr;
    if (!v) {
        TableFatal("cubemain", kNoRow, "cube rows vector is missing");
    }
    auto es = static_cast<size_t>(bcon("game.const.cube_row_size_widened"));
    VecResize(v, static_cast<int64_t>(*n), es);
    return fr<void*>(v, bfld("game.field.vector.data"));
}

// 4.3 MoveCubeRows (1175)
static void* Exp_MoveCubeRows(void* dst, void* src) {
    auto dd = bfld("game.field.vector.data");
    auto cc = bfld("game.field.vector.count");
    auto es = static_cast<size_t>(bcon("game.const.cube_row_size_widened"));

    if (VecExternal(src)) {
        if (!VecExternal(dst)) {
            fw(dst, dd, static_cast<void*>(nullptr));
            fw(dst, cc, static_cast<int64_t>(0));
            VecSetCapacity(dst, 0, false);
        }
        int64_t sc = fr<int64_t>(src, cc);
        VecResize(dst, sc, es);
        void* sd = fr<void*>(src, dd);
        void* dd_p = fr<void*>(dst, dd);
        if (sc > 0 && sd && dd_p)
            std::memcpy(dd_p, sd, static_cast<size_t>(sc) * es);
    } else {
        fw(dst, dd, fr<void*>(src, dd));
        fw(dst, cc, fr<int64_t>(src, cc));
        VecSetCapacity(dst, VecCapacity(src), false);
        fw(src, dd, static_cast<void*>(nullptr));
        fw(src, cc, static_cast<int64_t>(0));
        VecSetCapacity(src, 0, false);
    }
    return dst;
}

// 4.4 CompileCubeInputField (1178) / CompileCubeOutputField (1179)
// Slot `idx` of a widened cube row starts at `row + base + idx * stride`; an unbound layout or parser stops startup.
static void* CubeSlot(void* row, uint32_t idx, const char* base, ol_cr_binding_kind_t base_kind, const char* stride) {
    if (!ol_cr_bindings_is_bound(g_bind, base, base_kind) ||
        !ol_cr_bindings_is_bound(g_bind, stride, OL_CR_BIND_CONST)) {
        char msg[160];
        std::snprintf(msg, sizeof(msg), "cube slot layout is not bound (%s, %s)", base, stride);
        TableFatal("cubemain", kNoRow, msg);
    }
    intptr_t off = base_kind == OL_CR_BIND_FIELD ? bfld(base) : static_cast<intptr_t>(bcon(base));
    return static_cast<char*>(row) + off + static_cast<intptr_t>(idx) * static_cast<intptr_t>(bcon(stride));
}

template <typename Fn>
static Fn* CubeParser(const char* name) {
    auto fn = bfn<Fn>(name);
    if (!fn) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "cube field parser is not bound (%s)", name);
        TableFatal("cubemain", kNoRow, msg);
    }
    return fn;
}

static void Exp_CompileCubeInputField(void* ctx, const char* text, void* row,
    uint32_t idx, void*, int32_t line) {
    if (!text || text[0] == '\0' || !row) return;
    auto mx = static_cast<uint32_t>(bcon("game.const.cube_input_slots"));
    if (idx >= mx) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "input slot %u is out of range (%u slots) on TXT line %d", idx, mx, line);
        TableFatal("cubemain", kNoRow, msg);
    }
    auto fn = CubeParser<void(void*, void*, const char*, int32_t, uint32_t)>("game.fn.cube_parse_input");
    fn(ctx, CubeSlot(row, idx, "game.field.cube_row.input", OL_CR_BIND_FIELD, "game.const.cube_input_stride"),
       text, line, idx);
}

static void Exp_CompileCubeOutputField(void* ctx, const char* text, void* row,
    uint32_t idx, void*, int32_t line) {
    if (!text || text[0] == '\0' || !row) return;
    auto mx = static_cast<uint32_t>(bcon("game.const.cube_output_slots"));
    if (idx >= mx) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "output slot %u is out of range (%u slots) on TXT line %d", idx, mx, line);
        TableFatal("cubemain", kNoRow, msg);
    }
    auto fn = CubeParser<void(void*, void*, const char*, int32_t)>("game.fn.cube_parse_output");
    fn(ctx, CubeSlot(row, idx, "game.const.cube_output_base_widened", OL_CR_BIND_CONST,
                     "game.const.cube_output_stride_widened"),
       text, line);
}

// 4.5 AppendTreasureClassItem (1176)
static void* Exp_AppendTreasureClassItem(void* tc) {
    auto ev = bfld("game.field.tc.entries");
    void* vec = static_cast<char*>(tc) + ev;
    auto es = static_cast<size_t>(bcon("game.const.tc_entry_element_size"));
    auto dd = bfld("game.field.vector.data");
    auto cc = bfld("game.field.vector.count");

    int64_t cnt = fr<int64_t>(vec, cc);
    if (cnt + 1 > VecElemLimit(es)) TableFatal("TreasureClassEx", kNoRow, "entry count exceeds the size limit");
    VecGrow(vec, cnt + 1, es);

    void* data = fr<void*>(vec, dd);
    void* entry = static_cast<char*>(data) + static_cast<size_t>(cnt) * es;
    std::memset(entry, 0, es);

    auto ca_off = bfld("game.field.tc_entry.cum_a");
    auto cb_off = bfld("game.field.tc_entry.cum_b");
    auto lk_off = bfld("game.field.tc_entry.link");
    auto ta_off = bfld("game.field.tc.total_a");
    auto tb_off = bfld("game.field.tc.total_b");

    fw(entry, ca_off, fr<int32_t>(tc, ta_off));
    fw(entry, cb_off, fr<int32_t>(tc, tb_off));
    fw(entry, lk_off, static_cast<int32_t>(-1));
    fw(vec, cc, cnt + 1);
    return entry;
}

// 4.6 SetTreasureClassItemProbability (1177)
static void Exp_SetTreasureClassItemProbability(void* tc, void* e,
    int32_t p, int32_t onlyB) {
    auto ev = bfld("game.field.tc.entries");
    void* vec = static_cast<char*>(tc) + ev;
    auto es = static_cast<size_t>(bcon("game.const.tc_entry_element_size"));
    auto dd = bfld("game.field.vector.data");
    auto cc_off = bfld("game.field.vector.count");
    auto ca_off = bfld("game.field.tc_entry.cum_a");
    auto cb_off = bfld("game.field.tc_entry.cum_b");
    auto ta_off = bfld("game.field.tc.total_a");
    auto tb_off = bfld("game.field.tc.total_b");

    void* data = fr<void*>(vec, dd);
    int64_t cnt = fr<int64_t>(vec, cc_off);
    ptrdiff_t off = static_cast<char*>(e) - static_cast<char*>(data);
    if (off < 0 || off % static_cast<ptrdiff_t>(es) != 0) TableFatal("TreasureClassEx", kNoRow, "entry pointer is not an entry of its class");
    int64_t k = off / static_cast<ptrdiff_t>(es);
    if (k < 0 || k >= cnt) TableFatal("TreasureClassEx", k, "entry pointer is past the entry count");

    auto next_cum = [&](intptr_t cum_off) -> int32_t {
        if (k + 1 < cnt) {
            void* ne = static_cast<char*>(data) + static_cast<size_t>(k + 1) * es;
            return fr<int32_t>(ne, cum_off);
        }
        return (cum_off == ca_off) ? fr<int32_t>(tc, ta_off)
                                   : fr<int32_t>(tc, tb_off);
    };

    if (onlyB == 0) {
        int32_t cur_a = next_cum(ca_off) - fr<int32_t>(e, ca_off);
        int32_t dA = p - cur_a;
        fw(tc, ta_off, fr<int32_t>(tc, ta_off) + dA);
        for (int64_t i = k + 1; i < cnt; ++i) {
            void* ei = static_cast<char*>(data) + static_cast<size_t>(i) * es;
            fw(ei, ca_off, fr<int32_t>(ei, ca_off) + dA);
        }
    }
    {
        int32_t cur_b = next_cum(cb_off) - fr<int32_t>(e, cb_off);
        int32_t dB = p - cur_b;
        fw(tc, tb_off, fr<int32_t>(tc, tb_off) + dB);
        for (int64_t i = k + 1; i < cnt; ++i) {
            void* ei = static_cast<char*>(data) + static_cast<size_t>(i) * es;
            fw(ei, cb_off, fr<int32_t>(ei, cb_off) + dB);
        }
    }
}

// =====================================================================
// Section 5: Random selection
// =====================================================================

// helper: get item data, tables, seed
struct ItemCtx {
    void* item;
    void* data;
    void* T;
    uint32_t ds;
};

// A range bound is a row pointer into the table; -1 when it is not a row boundary in [rows, rows + count].
static int32_t RangeIndex(void* T, const char* bound, void* rows, int32_t count,
                          const TableRows& tr) {
    if (!ol_cr_bindings_is_bound(g_bind, bound, OL_CR_BIND_FIELD)) return -1;
    auto* p = fr<char*>(T, bfld(bound));
    auto* base = static_cast<char*>(rows);
    if (!p || !base || p < base || count < 0) return -1;
    auto off = static_cast<size_t>(p - base);
    if (off % tr.stride != 0 || off / tr.stride > static_cast<size_t>(count)) return -1;
    return static_cast<int32_t>(off / tr.stride);
}

static bool item_ctx(void* item, ItemCtx& c) {
    if (!item) return false;
    c.item = item;
    c.data = fr<void*>(item, bfld("game.field.unit.data"));
    if (!c.data) return false;
    c.ds = fr<uint32_t>(item, bfld("game.field.unit.data_set"));
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    c.T = gt ? gt(c.ds) : nullptr;
    return c.T != nullptr;
}

// 5.1 SelectExpansionMagicAffix (1232)
static int32_t Exp_SelectExpansionMagicAffix(void* item, int32_t sOnly,
    int32_t force, int32_t apply, int32_t suffix, int32_t forcedRow,
    int32_t group) {
    ItemCtx c{};
    if (!item_ctx(item, c)) return 0;
    auto ma_cnt = fr<int32_t>(c.T, bfld("game.field.tables.magic_affixes.count"));
    if (ma_cnt <= 0) return 0;
    auto ma_rows = fr<void*>(c.T, bfld("game.field.tables.magic_affixes.rows"));
    TableRows tr("magic affixes", "game.const.affix_row_stride");
    int32_t pref_b = RangeIndex(c.T, "game.field.tables.magic_affixes.prefix_begin", ma_rows, ma_cnt, tr);
    int32_t suf_b  = RangeIndex(c.T, "game.field.tables.magic_affixes.suffix_begin", ma_rows, ma_cnt, tr);
    int32_t auto_b = RangeIndex(c.T, "game.field.tables.magic_affixes.automagic_begin", ma_rows, ma_cnt, tr);

    int32_t rng_start, rng_end;
    if (group != 0) { rng_start = auto_b; rng_end = ma_cnt; }
    else if (suffix != 0) { rng_start = suf_b; rng_end = auto_b; }
    else { rng_start = pref_b; rng_end = suf_b; }
    if (rng_start <= 0 || rng_start >= rng_end || rng_end > ma_cnt) return 0;
    int32_t base = rng_start;
    int32_t range_sz = rng_end - rng_start;

    void* seed = static_cast<char*>(c.data) + bfld("game.field.item_data.seed");
    uint32_t coin = SeedStep(seed);
    if ((coin & 1) == 0 && force == 0) return 0;

    auto gir = bfn<void*(uint32_t, int32_t)>("game.fn.get_item_record");
    int32_t cls_id = fr<int32_t>(item, bfld("game.field.unit.class_id"));
    void* rec = gir(c.ds, cls_id);
    if (!rec) return 0;

    int32_t ilvl = fr<int32_t>(c.data, bfld("game.field.item_data.level"));
    int32_t qlvl = fr<int32_t>(rec, bfld("game.field.item_record.level"));
    int32_t mlvl = fr<int32_t>(rec, bfld("game.field.item_record.magic_level"));
    if (ilvl < qlvl) ilvl = qlvl;

    int32_t alvl;
    if (mlvl != 0) alvl = ilvl + mlvl;
    else if (ilvl < 99 - qlvl / 2) alvl = ilvl - qlvl / 2;
    else alvl = 2 * ilvl - 99;
    if (alvl < 1) alvl = 1;
    if (alvl > 99) alvl = 99;

    std::vector<int32_t> groups_in_use;
    auto igp = bfn<int32_t(void*, int)>("game.fn.item_get_prefix");
    auto igs = bfn<int32_t(void*, int)>("game.fn.item_get_suffix");
    auto agroup_off = bfld("game.field.affix_row.group");

    auto collect = [&](auto fn) {
        for (int s = 0; s < 3; ++s) {
            int32_t ai = fn(item, s);
            if (ai <= 0 || ai > ma_cnt) break;
            void* ar = tr(ma_rows, ai - 1);
            groups_in_use.push_back(fr<int32_t>(ar, agroup_off));
        }
    };
    if (igp) collect(igp);
    if (igs) collect(igs);

    auto icr = bfn<int32_t(void*)>("game.fn.item_class_restriction");
    int32_t cls = icr ? icr(item)
                      : static_cast<int32_t>(bcon("game.const.item_class_none"));
    auto q_off = bfld("game.field.item_data.quality");
    int32_t quality = fr<int32_t>(c.data, q_off);
    auto roq = bcon("game.const.rare_only_qualities");
    bool rareOnly = (quality >= 0 && quality < 64) &&
                    (((static_cast<uint64_t>(roq) >> quality) & 1ULL) != 0);

    auto aita = bfn<bool(void*, void*)>("game.fn.affix_item_type_allowed");
    auto aspawn = bfld("game.field.affix_row.spawnable");
    auto aver = bfld("game.field.affix_row.version");
    auto alvl_off = bfld("game.field.affix_row.level");
    auto aml_off = bfld("game.field.affix_row.max_level");
    auto afreq = bfld("game.field.affix_row.frequency");
    auto acr_off = bfld("game.field.affix_row.class_restriction");
    auto arare = bfld("game.field.affix_row.rare_allowed");
    auto dver = bfld("game.field.item_data.version");
    int32_t item_ver = fr<int32_t>(c.data, dver);
    int32_t affix_class_none = static_cast<int32_t>(bcon("game.const.affix_class_none"));
    int32_t item_class_none = static_cast<int32_t>(bcon("game.const.item_class_none"));

    struct WE { int32_t idx; uint32_t weight; };
    std::vector<WE> cands;
    uint64_t total = 0;

    for (int32_t i = 0; i < range_sz; ++i) {
        void* a = tr(ma_rows, base + i);
        if (sOnly != 0 && !fr<bool>(a, aspawn)) continue;
        int32_t av = fr<int32_t>(a, aver);
        if (av >= 100 && item_ver < 100) continue;
        bool forced = (forcedRow > 0 && i == forcedRow - 1);
        if (!forced) {
            int32_t al = fr<int32_t>(a, alvl_off);
            int32_t aml = fr<int32_t>(a, aml_off);
            if (al > alvl) continue;
            if (aml != 0 && alvl > aml) continue;
        }
        if (rareOnly && !fr<bool>(a, arare)) continue;
        if (aita && !aita(item, a)) continue;
        if (group != 0) {
            if (group > 0 && fr<int32_t>(a, agroup_off) != group) continue;
        }
        int32_t freq = fr<int32_t>(a, afreq);
        if (freq == 0) continue;
        int32_t acr = fr<int32_t>(a, acr_off);
        if (acr != affix_class_none && cls != item_class_none) {
            if (cls != acr) continue;
            int32_t ag = fr<int32_t>(a, agroup_off);
            if (std::find(groups_in_use.begin(), groups_in_use.end(), ag) !=
                groups_in_use.end()) continue;
        }
        if (forced) {
            if (apply != 0) {
                auto aaf = bfn<void(int32_t, void*, void*, const void*, int32_t, int32_t)>(
                    "game.fn.apply_affix");
                if (aaf) aaf(0, nullptr, item, tr(ma_rows, base + i), 0, 0);
            }
            return base + i + 1;
        }
        uint32_t w = static_cast<uint32_t>(freq) *
                     static_cast<uint32_t>(mlvl != 0 ? fr<int32_t>(a, alvl_off) : 1);
        if (static_cast<int32_t>(w) < 0) return 0;
        if (total + w > 0xFFFFFFFFULL) return 0;
        total += w;
        cands.push_back({i, w});
    }

    if (cands.empty() || total == 0xFFFFFFFFULL) return 0;
    uint32_t r = SeedStep(seed) % static_cast<uint32_t>(total + 1);
    int32_t pick = cands.back().idx;
    for (auto& e : cands) {
        if (r < e.weight) { pick = e.idx; break; }
        r -= e.weight;
    }
    if (apply != 0) {
        auto aaf = bfn<void(int32_t, void*, void*, const void*, int32_t, int32_t)>(
            "game.fn.apply_affix");
        if (aaf) aaf(0, nullptr, item, tr(ma_rows, base + pick), 0, 0);
    }
    return base + pick + 1;
}

// 5.2 SelectClassicMagicAffix (1233)
static uint32_t Exp_SelectClassicMagicAffix(void* item, int32_t sOnly,
    int32_t force, int32_t apply, int32_t suffix, int32_t forcedRow) {
    ItemCtx c{};
    if (!item_ctx(item, c)) return 0;
    auto ma_cnt = fr<int32_t>(c.T, bfld("game.field.tables.magic_affixes.count"));
    if (ma_cnt <= 0) return 0;
    auto ma_rows = fr<void*>(c.T, bfld("game.field.tables.magic_affixes.rows"));
    TableRows tr("magic affixes", "game.const.affix_row_stride");
    int32_t pref_b = RangeIndex(c.T, "game.field.tables.magic_affixes.prefix_begin", ma_rows, ma_cnt, tr);
    int32_t suf_b  = RangeIndex(c.T, "game.field.tables.magic_affixes.suffix_begin", ma_rows, ma_cnt, tr);
    int32_t auto_b = RangeIndex(c.T, "game.field.tables.magic_affixes.automagic_begin", ma_rows, ma_cnt, tr);

    int32_t rng_start = suffix ? suf_b : pref_b;
    int32_t rng_end   = suffix ? auto_b : suf_b;
    if (rng_start <= 0 || rng_start >= rng_end || rng_end > ma_cnt) return 0;
    int32_t base = rng_start;
    int32_t range_sz = rng_end - rng_start;

    void* seed = static_cast<char*>(c.data) + bfld("game.field.item_data.seed");
    uint32_t coin = SeedStep(seed);
    if ((coin & 1) == 0 && force == 0) return 0;

    int32_t lvl = fr<int32_t>(c.data, bfld("game.field.item_data.level")) + 2;
    if (lvl < 1) lvl = 1;
    if (lvl > 99) lvl = 99;

    auto aita = bfn<bool(void*, void*)>("game.fn.affix_item_type_allowed");
    auto aspawn = bfld("game.field.affix_row.spawnable");
    auto aver = bfld("game.field.affix_row.version");
    auto alvl_off = bfld("game.field.affix_row.level");
    auto dver = bfld("game.field.item_data.version");
    int32_t item_ver = fr<int32_t>(c.data, dver);

    std::vector<int32_t> cands;
    for (int32_t i = 0; i < range_sz; ++i) {
        void* a = tr(ma_rows, base + i);
        if (sOnly != 0 && !fr<bool>(a, aspawn)) continue;
        int32_t av = fr<int32_t>(a, aver);
        if (av >= 100 && item_ver < 100) continue;
        if (fr<int32_t>(a, alvl_off) > lvl) continue;
        if (aita && !aita(item, a)) continue;
        cands.push_back(i);
    }

    if (cands.empty()) return 0;
    uint32_t pick_idx = SeedStep(seed) % static_cast<uint32_t>(cands.size());
    int32_t pick = cands[pick_idx];

    if (forcedRow > 0) {
        bool found = false;
        for (auto ci : cands) {
            if (ci == forcedRow - 1) { pick = ci; found = true; break; }
        }
        if (!found) {
            if (apply != 0) {
                auto aaf = bfn<void(int32_t, void*, void*, const void*, int32_t, int32_t)>(
                    "game.fn.apply_affix");
                if (aaf) aaf(0, nullptr, item, tr(ma_rows, base + cands[pick_idx]), 0, 0);
            }
            return 0;
        }
    }

    if (apply != 0) {
        auto aaf = bfn<void(int32_t, void*, void*, const void*, int32_t, int32_t)>(
            "game.fn.apply_affix");
        if (aaf) aaf(0, nullptr, item, tr(ma_rows, base + pick), 0, 0);
    }
    return static_cast<uint32_t>(base + pick + 1);
}

// 5.3 SelectRareName (1234)
static uint32_t Exp_SelectRareName(void* item, int32_t second) {
    ItemCtx c{};
    if (!item_ctx(item, c)) return 0;
    auto rn_cnt = fr<int32_t>(c.T, bfld("game.field.tables.rare_names.count"));
    if (rn_cnt <= 0) return 0;
    auto rn_rows = fr<void*>(c.T, bfld("game.field.tables.rare_names.rows"));
    TableRows tr("rare names", "game.const.rare_name_row_stride");
    int32_t r0b = RangeIndex(c.T, "game.field.tables.rare_names.range0_begin", rn_rows, rn_cnt, tr);
    int32_t r1b = RangeIndex(c.T, "game.field.tables.rare_names.range1_begin", rn_rows, rn_cnt, tr);

    int32_t rng_start = second == 0 ? r0b : r1b;
    int32_t rng_end   = second == 0 ? r1b : rn_cnt;
    if (rng_start < 0 || rng_start >= rng_end || rng_end > rn_cnt) return 0;

    auto rna = bfn<bool(void*, void*)>("game.fn.rare_name_item_type_allowed");

    std::vector<uint32_t> cands;
    for (int32_t i = rng_start; i < rng_end; ++i) {
        void* row = tr(rn_rows, i);
        if (rna && rna(item, row)) cands.push_back(static_cast<uint32_t>(i + 1));
    }
    if (cands.empty()) return 0;
    void* seed = static_cast<char*>(c.data) + bfld("game.field.item_data.seed");
    return cands[SeedStep(seed) % static_cast<uint32_t>(cands.size())];
}

// 5.4 helpers for drop row selection
static int32_t select_drop_common(void* gm, void* seed, int32_t a3,
    int32_t a4, int32_t a5, int32_t rng_start, int32_t rng_end,
    bool is_misc, int32_t allowQ) {
    if (!gm || !seed) return -1;
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    uint32_t ds = fr<uint32_t>(gm, bfld("game.field.game.data_set"));
    void* T = gt ? gt(ds) : nullptr;
    if (!T) return -1;

    int32_t total = fr<int32_t>(T, bfld("game.field.tables.items.count"));
    if (rng_start < 0 || rng_end <= rng_start || rng_end > total) return -1;
    if (rng_start >= (1 << 30) || rng_end > (1 << 30)) return -1;
    int32_t rows = rng_end - rng_start;
    if (rows <= 0) return -1;

    auto items = fr<void*>(T, bfld("game.field.tables.items.rows"));
    TableRows tr("items", "game.const.item_record_stride");
    auto icd = bfn<bool(uint32_t, void*, void*, int32_t, int32_t, int32_t)>(
        "game.fn.item_can_drop");
    auto type_off = bfld("game.field.item_record.type");
    auto ver_off  = bfld("game.field.item_record.version");
    auto ds_classic = static_cast<uint32_t>(bcon("game.const.data_set_classic"));
    auto quest_type = static_cast<int32_t>(bcon("game.const.itemtype_quest"));

    int32_t cap = rows < 32768 ? rows : 32768;
    std::vector<int32_t> cands;

    for (int32_t i = 0; i < rows; ++i) {
        void* rec = tr(items, rng_start + i);
        if (is_misc && allowQ == 0 && fr<int32_t>(rec, type_off) == quest_type)
            continue;
        if (!icd || !icd(ds, seed, rec, a3, a4, a5)) continue;
        if (ds == ds_classic && fr<int32_t>(rec, ver_off) >= 100) continue;
        if (static_cast<int32_t>(cands.size()) >= cap) return -1;
        cands.push_back(rng_start + i);
    }

    if (cands.empty()) return -1;
    uint32_t r = SeedStep(seed);
    auto n = static_cast<uint32_t>(cands.size());
    if (r >= n) r = r % n;
    return cands[r];
}

static void get_item_ranges(void* T, int32_t& wb, int32_t& ab, int32_t& mb,
                            int32_t& total) {
    total = fr<int32_t>(T, bfld("game.field.tables.items.count"));
    auto rows = fr<void*>(T, bfld("game.field.tables.items.rows"));
    TableRows tr("items", "game.const.item_record_stride");
    wb = RangeIndex(T, "game.field.tables.items.weapons_begin", rows, total, tr);
    ab = RangeIndex(T, "game.field.tables.items.armor_begin", rows, total, tr);
    mb = RangeIndex(T, "game.field.tables.items.misc_begin", rows, total, tr);
}

// 5.4 SelectArmorDropRow (1170)
static int32_t Exp_SelectArmorDropRow(void* gm, void* seed, int32_t a3,
    int32_t a4, int32_t a5) {
    if (!gm || !seed) return -1;
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    uint32_t ds = fr<uint32_t>(gm, bfld("game.field.game.data_set"));
    void* T = gt ? gt(ds) : nullptr;
    if (!T) return -1;
    int32_t wb, ab, mb, total;
    get_item_ranges(T, wb, ab, mb, total);
    return select_drop_common(gm, seed, a3, a4, a5, ab, mb, false, 1);
}

// 5.4 SelectWeaponDropRow (1171)
static int32_t Exp_SelectWeaponDropRow(void* gm, void* seed, int32_t a3,
    int32_t a4, int32_t a5) {
    if (!gm || !seed) return -1;
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    uint32_t ds = fr<uint32_t>(gm, bfld("game.field.game.data_set"));
    void* T = gt ? gt(ds) : nullptr;
    if (!T) return -1;
    int32_t wb, ab, mb, total;
    get_item_ranges(T, wb, ab, mb, total);
    return select_drop_common(gm, seed, a3, a4, a5, wb, ab, false, 1);
}

// 5.4 SelectMiscDropRow (1172)
static int32_t Exp_SelectMiscDropRow(void* gm, void* seed, int32_t a3,
    int32_t a4, int32_t a5, int32_t allowQ) {
    if (!gm || !seed) return -1;
    auto gt = bfn<void*(uint32_t)>("game.fn.get_data_tables");
    uint32_t ds = fr<uint32_t>(gm, bfld("game.field.game.data_set"));
    void* T = gt ? gt(ds) : nullptr;
    if (!T) return -1;
    int32_t wb, ab, mb, total;
    get_item_ranges(T, wb, ab, mb, total);
    return select_drop_common(gm, seed, a3, a4, a5, mb, total, true, allowQ);
}

// 5.5 SelectCubeItemOfType (1180)
static int32_t Exp_SelectCubeItemOfType(void* gm, int32_t maxLvl,
                                        int32_t type) {
    uint32_t ds = fr<uint32_t>(gm, bfld("game.field.game.data_set"));
    int32_t N = 0;
    void* rows = nullptr;
    {
        auto fn = bfn<void*(uint32_t)>("game.fn.get_item_records");
        if (!fn) return 0;
        rows = fn(ds);
    }
    if (!rows) return 0;
    N = fr<int32_t>(rows, bfld("game.field.item_records.count"));
    void* base = fr<void*>(rows, bfld("game.field.item_records.rows"));
    if (!base || N < 1 || N > (1 << 30)) return 0;

    TableRows tr("items", "game.const.item_record_stride");
    auto irit = bfn<bool(uint32_t, int32_t, int32_t)>("game.fn.item_record_is_type");
    auto spn_off = bfld("game.field.item_record.spawnable");
    auto ver_off = bfld("game.field.item_record.version");
    auto lvl_off = bfld("game.field.item_record.level");
    auto gdv_off = bfld("game.field.game.data_version");
    int32_t game_ver = fr<int32_t>(gm, gdv_off);

    void* gseed = static_cast<char*>(gm) + bfld("game.field.game.seed");
    uint32_t s_val = SeedStep(gseed) % static_cast<uint32_t>(N);
    int32_t s = static_cast<int32_t>(s_val);
    int32_t stop = (s == 0) ? N : s;

    std::vector<int32_t> cands;
    int32_t i = s;
    for (;;) {
        if (i == stop - 1) break;
        void* rec = tr(base, i);
        if (irit && irit(ds, i, type) && fr<bool>(rec, spn_off)) {
            int32_t rv = fr<int32_t>(rec, ver_off);
            if (rv < 100 || game_ver >= 100) {
                if (maxLvl >= 0 && fr<int32_t>(rec, lvl_off) <= maxLvl) {
                    cands.push_back(i);
                    if (cands.size() >= 256) break;
                }
            }
        }
        ++i;
        if (i >= N) i = 0;
        if (i == stop - 1) break;
    }

    if (cands.empty()) return 0;
    return cands[SeedStep(gseed) % static_cast<uint32_t>(cands.size())];
}

// =====================================================================
// Section 6: Namespaced strings
// =====================================================================

// 6.2 step 3: set 0 merges loader, plugin and mod strings over the imported game strings.
static bool RebuildAfterStringImport(uint8_t set) {
    if (set == 0 && g_tcs.RebuildStringStore)
        return g_tcs.RebuildStringStore() != 0;
    return true;
}

// 6.2 LoadNamespacedStringTableSet (1200)
static bool Exp_LoadNamespacedStringTableSet(uint8_t set) {
    auto orig = bfn<bool(uint8_t)>("game.fn.LoadNamespacedStringTableSet.original");
    if (!orig || !orig(set)) return false;

    static constexpr const char* kLayout[] = {
        "game.field.string_set.bucket_count", "game.field.string_set.buckets",
        "game.field.string_set_node.next", "game.field.string_set_node.key",
        "game.field.string_set_node.id", "game.field.string_set_node.text",
        "game.field.str_view.data", "game.field.str_view.length",
    };
    const char* set_var = (set == 0) ? "game.var.string_set_main" : "game.var.string_set_alt";
    const void* ss = bvar(set_var);
    const char* missing = ss ? nullptr : set_var;
    for (const char* f : kLayout)
        if (!missing && !ol_cr_bindings_is_bound(g_bind, f, OL_CR_BIND_FIELD)) missing = f;
    if (missing) {
        char msg[256];
        std::snprintf(msg, sizeof(msg),
            "Game string set %u is not imported: %s is not bound.", static_cast<unsigned>(set), missing);
        TablesLog("ERROR", msg);
        return RebuildAfterStringImport(set);
    }

    auto bucket_count = static_cast<size_t>(fr<uint64_t>(ss, bfld("game.field.string_set.bucket_count")));
    auto* buckets = fr<char* const*>(ss, bfld("game.field.string_set.buckets"));
    auto next_off = bfld("game.field.string_set_node.next");
    auto key_off  = bfld("game.field.string_set_node.key");
    auto id_off   = bfld("game.field.string_set_node.id");
    auto text_off = bfld("game.field.string_set_node.text");
    auto sv_data  = bfld("game.field.str_view.data");
    auto sv_len   = bfld("game.field.str_view.length");
    auto view = [&](const void* node, intptr_t off) {
        const char* base = static_cast<const char*>(node) + off;
        const char* d = fr<const char*>(base, sv_data);
        auto n = fr<size_t>(base, sv_len);
        return d ? std::string(d, n) : std::string();
    };

    auto& st = get_store();
    {
        std::lock_guard lk(st.mtx);
        for (size_t b = 0; buckets && b < bucket_count; ++b) {
            for (const void* node = buckets[b]; node; node = fr<const void*>(node, next_off)) {
                std::string key = view(node, key_off);
                if (key.empty()) continue;
                uint32_t id = fr<uint16_t>(node, id_off);
                std::string qk = "d2r:" + key;
                StringEntry& se = st.by_key[qk];
                se.text = view(node, text_off);
                se.has_text = true;
                se.id = id;
                se.has_id = true;
                st.native_by_key[qk] = se;
                st.id_to_key[id] = qk;
                st.id_text_cache[id] = se.text;
            }
        }
        st.loaded = true;
    }

    return RebuildAfterStringImport(set);
}

// 6.3 ResolveNamespacedStringKey (1201)
static const char* Exp_ResolveNamespacedStringKey(const void* key) {
    static constexpr const char* kData = "game.field.str_view.data";
    static constexpr const char* kLength = "game.field.str_view.length";
    if (!key) return missing_text();
    for (const char* f : {kData, kLength}) {
        if (!ol_cr_bindings_is_bound(g_bind, f, OL_CR_BIND_FIELD)) {
            char msg[160];
            std::snprintf(msg, sizeof(msg), "ResolveNamespacedStringKey: %s is not bound.", f);
            TablesLog("ERROR", msg);
            return missing_text();
        }
    }
    const char* kd = fr<const char*>(key, bfld(kData));
    auto kl = fr<size_t>(key, bfld(kLength));
    if (!kd || std::memchr(kd, '\0', kl)) return missing_text();
    const char* r = text_lookup("d2r", std::string(kd, kl).c_str(), true);
    return r ? r : missing_text();
}

// 6.4 GetNamespacedStringById (1202)
static const char* Exp_GetNamespacedStringById(uint32_t id_in) {
    // The id is 16 bits wide; a few game sites leave the upper bits of the register stale.
    const uint32_t id = static_cast<uint16_t>(id_in);
    auto& st = get_store();
    std::lock_guard lk(st.mtx);
    auto ci = st.id_text_cache.find(id);
    if (ci != st.id_text_cache.end()) return ci->second.c_str();
    auto ki = st.id_to_key.find(id);
    if (ki != st.id_to_key.end()) {
        auto bi = st.by_key.find(ki->second);
        if (bi != st.by_key.end() && bi->second.has_text) {
            // The first and every later call return the cache's copy, so an id keeps one pointer.
            return (st.id_text_cache[id] = bi->second.text).c_str();
        }
    }
    return missing_text();
}

// 6.1 Diagnostics: a failed key→id resolution names the key and the reason, then flags the 2.3 scope.
static void StringRefError(const char* kd, size_t kl, const char* reason) {
    auto& ts = tls();
    std::string key;
    for (size_t i = 0; i < kl && kd; ++i) {
        auto c = static_cast<unsigned char>(kd[i]);
        if (c == '\\' || c == '"') { key += '\\'; key += static_cast<char>(c); }
        else if (c < 0x20 || c == 0x7f) {
            char hx[5];
            std::snprintf(hx, sizeof(hx), "\\x%02X", c);
            key += hx;
        } else key += static_cast<char>(c);
    }
    std::string msg = "String reference error";
    if (ts.string_diag_active && ts.string_diag_table) msg += std::string(" in ") + ts.string_diag_table;
    msg += ": key=\"" + key + "\". " + reason;
    TablesLog("WARN", msg.c_str());
    if (ts.string_diag_active) ts.string_diag_error = true;
}

// 6.5 GetNamespacedStringId (1203) / GetNamespacedStringIdOrDefault (1204)
static uint32_t str_id_for(const char* kd, size_t kl, uint32_t def) {
    if (!kd || kl == 0) return def;

    std::string ks(kd, kl);
    std::string err;
    std::string qk = qualify_key("d2r", ks.c_str(), &err);
    if (qk.empty()) {
        if (!err.empty()) StringRefError(kd, kl, err.c_str());
        return def;
    }

    bool starts_d2r = (qk.size() > 4 && qk.compare(0, 4, "d2r:") == 0);
    auto& st = get_store();
    {
        std::lock_guard lk(st.mtx);
        auto it = st.by_key.find(qk);
        if (it != st.by_key.end()) {
            if (it->second.has_id) return it->second.id;
            uint32_t mx = static_cast<uint32_t>(bcon("game.const.string_id_max"));
            uint32_t cur = st.pool_cursor;
            while (cur < mx && st.id_to_key.count(cur)) ++cur;
            if (cur >= mx) {
                StringRefError(kd, kl, "the game table string pool is full; key-based strings remain available");
                return def;
            }
            it->second.has_id = true;
            it->second.id = cur;
            st.id_to_key[cur] = qk;
            st.pool_cursor = cur + 1;
            return cur;
        }
    }
    if (starts_d2r) return def;
    StringRefError(kd, kl,
        "No loaded string table defines this key. Check its spelling and the package's string JSON files.");
    return def;
}

static uint32_t str_id_impl(const void* key, uint32_t def) {
    if (!key) return def;
    auto kd_off = bfld("game.field.str_view.data");
    auto kl_off = bfld("game.field.str_view.length");
    return str_id_for(fr<const char*>(key, kd_off), fr<size_t>(key, kl_off), def);
}

static uint32_t game_default_string_id() {
    auto* dv = static_cast<const uint16_t*>(bvar("game.var.default_string_id"));
    return dv ? *dv : 0;
}

// The compiler stores the low 16 bits for the NUL-terminated cell; an empty cell keeps the game's own id.
static uint32_t StringIdFieldLookup(const char* text) {
    if (!*text) return bfn<uint32_t(const char*)>(kStringIdLookup)(text);
    return str_id_for(text, std::strlen(text), game_default_string_id());
}

static uint32_t Exp_GetNamespacedStringId(const void* key) {
    return str_id_impl(key, game_default_string_id());
}

static uint32_t Exp_GetNamespacedStringIdOrDefault(const void* key,
                                                   uint32_t def) {
    return str_id_impl(key, def);
}

// 6.6 ResolveFatalErrorText (1205)
static const char* Exp_ResolveFatalErrorText(uint32_t stringId) {
    auto* rv = static_cast<int32_t*>(bvar("game.var.final_error_reason"));
    int32_t r = rv ? *rv : 0;
    const char* result = nullptr;
    if (r == 36)
        result = text_lookup("d2rloader",
            "d2rloader:D2RLoaderEnvironmentMismatch", true);
    else if (r == 37)
        result = text_lookup("d2rloader",
            "d2rloader:D2RLoaderLevelDifferenceMismatch", true);
    else
        result = Exp_GetNamespacedStringById(stringId);
    return result ? result : missing_text();
}

// 6.7 SetNamespacedFieldElementFromString (1206)
static void Exp_SetNamespacedFieldElementFromString(void* fld, void* rec,
    const char* text, int32_t elem) {
    auto ft_off = bfld("game.field.excel_field.type");
    auto fstr = bcon("game.const.excel_field_string");
    auto orig = bfn<void(void*, void*, const char*, int32_t)>(
        "game.fn.SetNamespacedFieldElementFromString.original");
    if (fr<int32_t>(fld, ft_off) != fstr) {
        if (orig) orig(fld, rec, text, elem);
        return;
    }

    if (!text) { if (orig) orig(fld, rec, text, elem); return; }

    bool has_ns_token = false;
    for (const char* p = text; *p; ++p) {
        if (*p == '@') {
            const char* s = p + 1;
            if (!*s) continue;
            const char* q = s;
            while (*q && *q != ' ' && *q != '\t' && *q != '@') ++q;
            std::string tok(s, static_cast<size_t>(q - s));
            if (tok.find(':') != std::string::npos) { has_ns_token = true; break; }
        }
    }

    if (!has_ns_token) {
        if (orig) orig(fld, rec, text, elem);
        return;
    }

    std::string result;
    bool did_at_prefix = false;
    if (text[0] == '@' && text[1] != '\0') {
        const char* r = text_lookup("d2r", text + 1, true);
        if (r) {
            result = r;
            did_at_prefix = true;
        } else {
            auto& st = get_store();
            std::lock_guard lk(st.mtx);
            std::string qk = qualify_key("d2r", text + 1);
            if (!qk.empty() && st.by_key.count(qk)) {
                result = missing_text();
                did_at_prefix = true;
            }
        }
    }
    if (!did_at_prefix) {
        const char* p = text;
        while (*p) {
            if (*p == '@') {
                const char* s = p + 1;
                if (!*s) { result += *p++; continue; }
                const char* q = s;
                bool is_token = false;
                if ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') ||
                    (*q >= '0' && *q <= '9') || *q == '_') {
                    while (*q && ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') ||
                           (*q >= '0' && *q <= '9') || *q == '_' || *q == ':' ||
                           *q == '.' || *q == '-' || *q == '%'))
                        ++q;
                    is_token = (q > s);
                }
                if (is_token) {
                    std::string tok(s, static_cast<size_t>(q - s));
                    const char* r = text_lookup("d2r", tok.c_str(), true);
                    result += r ? r : missing_text();
                    p = q;
                } else {
                    result += *p++;
                }
            } else {
                result += *p++;
            }
        }
    }

    auto sa = bfn<void(void*, const char*, size_t)>("game.fn.string_assign");
    auto ess = bfn<void*(void*, void*, int32_t)>("game.fn.excel_string_slot");
    if (sa && ess) {
        void* slot = ess(fld, rec, elem);
        if (slot) {
            sa(slot, result.c_str(), result.size());
        }
    } else {
        static std::atomic<bool> logged_unbound{false};
        if (!logged_unbound.exchange(true, std::memory_order_relaxed)) {
            const char* missing = (!sa && !ess)
                ? "game.fn.string_assign and game.fn.excel_string_slot are"
                : (!sa ? "game.fn.string_assign is" : "game.fn.excel_string_slot is");
            char msg[256];
            std::snprintf(msg, sizeof(msg),
                "SetNamespacedFieldElementFromString: %s not bound", missing);
            TablesLog("ERROR", msg);
        }
    }
}

// =====================================================================
// Registration
// =====================================================================

extern "C"
void ol_cr_register_tables(ol_cr_export_table_t* exports,
                           const ol_cr_bindings_t* bindings) {
    ol::cr::tables::g_bind = bindings;
    ol::cr::tables::g_tcs.RebuildStringStore = &ol::cr::tables::RebuildStringStore;
    ol::cr::tables::ResetDisplayItemLevels();

#define R(ord, name, fn) \
    ol_cr_export_table_register(exports, ord, name, ol::cr::record::export_fn<fn>())

    R(1025, "InitializeDataTables",       &Exp_InitializeDataTables);
    R(1038, "LoadExcelTable",             &Exp_LoadExcelTable);
    R(1039, "CompileExcelFile",           &Exp_CompileExcelFile);
    R(1040, "LoadOrWriteExcelCodePage",   &Exp_LoadOrWriteExcelCodePage);
    R(1184, "CreateExcelFile",            &Exp_CreateExcelFile);
    R(1075, "LoadMonPetTable",            &Exp_LoadMonPetTable);
    R(1162, "LoadLevelsValidated",        &Exp_LoadLevelsValidated);
    R(1163, "LoadLevelDefsValidated",     &Exp_LoadLevelDefsValidated);
    R(1239, "ValidateSkillsTable",        &Exp_ValidateSkillsTable);
    R(1183, "ValidateMissileTable",       &Exp_ValidateMissileTable);
    R(1182, "BuildItemTypeRelationships", &Exp_BuildItemTypeRelationships);
    R(1181, "LinkGemRows",               &Exp_LinkGemRows);
    R(1173, "ResizeClassicItemIndexes",   &Exp_ResizeClassicItemIndexes);
    R(1174, "ResizeCubeRows",            &Exp_ResizeCubeRows);
    R(1175, "MoveCubeRows",             &Exp_MoveCubeRows);
    R(1178, "CompileCubeInputField",      &Exp_CompileCubeInputField);
    R(1179, "CompileCubeOutputField",     &Exp_CompileCubeOutputField);
    R(1176, "AppendTreasureClassItem",    &Exp_AppendTreasureClassItem);
    R(1177, "SetTreasureClassItemProbability", &Exp_SetTreasureClassItemProbability);
    R(1232, "SelectExpansionMagicAffix",  &Exp_SelectExpansionMagicAffix);
    R(1233, "SelectClassicMagicAffix",    &Exp_SelectClassicMagicAffix);
    R(1234, "SelectRareName",            &Exp_SelectRareName);
    R(1170, "SelectArmorDropRow",         &Exp_SelectArmorDropRow);
    R(1171, "SelectWeaponDropRow",        &Exp_SelectWeaponDropRow);
    R(1172, "SelectMiscDropRow",          &Exp_SelectMiscDropRow);
    R(1180, "SelectCubeItemOfType",       &Exp_SelectCubeItemOfType);
    R(1200, "LoadNamespacedStringTableSet", &Exp_LoadNamespacedStringTableSet);
    R(1201, "ResolveNamespacedStringKey", &Exp_ResolveNamespacedStringKey);
    R(1202, "GetNamespacedStringById",    &Exp_GetNamespacedStringById);
    R(1203, "GetNamespacedStringId",      &Exp_GetNamespacedStringId);
    R(1204, "GetNamespacedStringIdOrDefault", &Exp_GetNamespacedStringIdOrDefault);
    R(1205, "ResolveFatalErrorText",      &Exp_ResolveFatalErrorText);
    R(1206, "SetNamespacedFieldElementFromString", &Exp_SetNamespacedFieldElementFromString);
#undef R
}
