// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "handoff.hpp"

#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstring>
#include <optional>
#include <vector>

extern "C" void ol_cr_register_pluginsdk(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

namespace handoff_drive {

using ol::cr::Bindings;
using ol::cr::ExportTable;
using namespace ol::cr::handoff;

using HasActiveModFn = bool(*)();

inline HasActiveModFn get_has_active_mod(ExportTable& t) {
    return reinterpret_cast<HasActiveModFn>(ol_cr_export_table_find_by_ordinal(t.get(), 2));
}

/* ── Function-pointer typedefs for the three exports ─────────────────── */

using PrepareFn  = int32_t(*)(void*, uint64_t, const wchar_t*, uint32_t);
using InitGameFn = int32_t(*)();
using InitNgxFn  = int32_t(*)(void*, void*, void*, void*, int32_t);

inline PrepareFn get_prepare(ExportTable& t) {
    return reinterpret_cast<PrepareFn>(
        ol_cr_export_table_find_by_name(t.get(), "D2RCore_PrepareGame"));
}
inline InitGameFn get_init_game(ExportTable& t) {
    return reinterpret_cast<InitGameFn>(
        ol_cr_export_table_find_by_name(t.get(), "D2RCore_InitializeGame"));
}
inline InitNgxFn get_init_ngx(ExportTable& t) {
    return reinterpret_cast<InitNgxFn>(
        ol_cr_export_table_find_by_name(t.get(),
                                        "D2RCore_InitializeNgxD3D12"));
}

/* ── Synthetic PE64 builder ──────────────────────────────────────────── */

struct SyntheticPe {
    std::vector<uint8_t> data;
    uint32_t tls_rva    = 0;
    uint32_t idx_offset = 0;

    void*    base() { return data.data(); }
    uint64_t size() { return data.size(); }

    uint32_t* tls_index_ptr() {
        return reinterpret_cast<uint32_t*>(data.data() + idx_offset);
    }
};

inline SyntheticPe make_pe64(
    uint16_t dos_magic  = DOS_MAGIC,
    uint32_t nt_sig     = NT_SIGNATURE,
    uint16_t opt_magic  = OPT_MAGIC_PE32P,
    uint32_t num_dirs   = NUM_DATA_DIRS,
    uint32_t tls_rva    = 0x200,
    bool     idx_inside = true,
    uint32_t total_size = 0x1000)
{
    SyntheticPe pe;
    pe.tls_rva    = tls_rva;
    pe.idx_offset = tls_rva + static_cast<uint32_t>(sizeof(PeTlsDirectory64));
    pe.data.resize(total_size, 0);

    auto* buf = pe.data.data();

    std::memcpy(buf, &dos_magic, 2);
    uint32_t lfanew = sizeof(DosHeader);
    std::memcpy(buf + offsetof(DosHeader, e_lfanew), &lfanew, 4);

    std::memcpy(buf + lfanew, &nt_sig, 4);

    size_t opt_off = lfanew + 4 + sizeof(PeFileHeader);
    std::memcpy(buf + opt_off, &opt_magic, 2);

    size_t numrva_off =
        opt_off + offsetof(PeOptionalHeader64, NumberOfRvaAndSizes);
    std::memcpy(buf + numrva_off, &num_dirs, 4);

    if (num_dirs > TLS_DIR_INDEX && tls_rva != 0) {
        size_t dirs_off     = numrva_off + 4;
        size_t tls_ent_off  = dirs_off + TLS_DIR_INDEX * sizeof(PeDataDirectory);
        uint32_t tls_sz     = static_cast<uint32_t>(sizeof(PeTlsDirectory64));
        PeDataDirectory ent = {tls_rva, tls_sz};
        std::memcpy(buf + tls_ent_off, &ent, sizeof(ent));
    }

    if (tls_rva != 0 &&
        tls_rva + sizeof(PeTlsDirectory64) <= total_size) {
        PeTlsDirectory64 tls_dir{};
        if (idx_inside) {
            tls_dir.AddressOfIndex =
                reinterpret_cast<uint64_t>(buf + pe.idx_offset);
        }
        std::memcpy(buf + tls_rva, &tls_dir, sizeof(tls_dir));
    }

    return pe;
}

/* ── Helper: prepare a valid PE through the export table ─────────────── */

inline int32_t do_prepare(ExportTable& t, SyntheticPe& pe) {
    auto fn = get_prepare(t);
    return fn(pe.base(), pe.size(), L"g.exe", pe.tls_rva);
}

// Prepares and initialises a synthetic game, then asks HasActiveMod; empty when a step failed.
inline std::optional<bool> has_active_mod_after_handoff() {
    reset_state();
    Bindings b; ExportTable t;
    ol_cr_register_handoff(t.get(), b.get());
    ol_cr_register_pluginsdk(t.get(), b.get());
    set_tls_index_check([](uint32_t) { return true; });
    auto pe = make_pe64();
    auto has_active_mod = get_has_active_mod(t);
    if (!has_active_mod || do_prepare(t, pe) != 1 || get_init_game(t)() != 1) return std::nullopt;
    return has_active_mod();
}

} // namespace handoff_drive
