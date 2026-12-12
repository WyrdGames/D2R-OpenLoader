/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/exit_hook.h"
#include "ol_mapper/pe_validate.h"

#include <cstring>
#include <string>
#include <vector>

using namespace ol::mapper;

namespace {

struct SynthImport {
    bool byOrdinal{false};
    uint16_t ordinal{0};
    std::string funcName;
};

struct SynthImportDesc {
    std::string dllName;
    bool zeroOriginalFirstThunk{false};
    std::vector<SynthImport> imports;
};

struct MultiImportFixture {
    std::vector<uint8_t> mapped;
    ParsedImage img;
    std::vector<uint32_t> iatBases;
};

MultiImportFixture buildMultiImportPe(const std::vector<SynthImportDesc>& descs) {
    mt::Pe64Builder b;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    constexpr uint32_t kIdataRva = 2u * 4096u;
    std::vector<uint8_t> idata(2u * 4096u, 0);

    uint32_t cursor = static_cast<uint32_t>((descs.size() + 1) * sizeof(ImportDescriptor));
    cursor = (cursor + 7u) & ~7u;

    auto alloc = [&](size_t size, size_t align = 1) -> uint32_t {
        cursor = static_cast<uint32_t>((cursor + align - 1) & ~(align - 1));
        uint32_t off = cursor;
        cursor += static_cast<uint32_t>(size);
        return off;
    };

    MultiImportFixture out;
    for (size_t i = 0; i < descs.size(); ++i) {
        const auto& d = descs[i];
        const uint32_t dllNameOff = alloc(d.dllName.size() + 1);
        std::memcpy(idata.data() + dllNameOff, d.dllName.c_str(), d.dllName.size() + 1);

        const size_t tableBytes = (d.imports.size() + 1) * sizeof(uint64_t);
        const uint32_t iltOff = d.zeroOriginalFirstThunk ? 0 : alloc(tableBytes, 8);
        const uint32_t iatOff = alloc(tableBytes, 8);
        out.iatBases.push_back(kIdataRva + iatOff);

        for (size_t j = 0; j < d.imports.size(); ++j) {
            uint64_t entry = 0;
            if (d.imports[j].byOrdinal) {
                entry = kImportOrdinalFlag64 | d.imports[j].ordinal;
            } else {
                const uint32_t hintOff = alloc(2 + d.imports[j].funcName.size() + 1, 2);
                uint16_t hint = 0;
                std::memcpy(idata.data() + hintOff, &hint, 2);
                std::memcpy(idata.data() + hintOff + 2,
                            d.imports[j].funcName.c_str(),
                            d.imports[j].funcName.size() + 1);
                entry = kIdataRva + hintOff;
            }
            if (!d.zeroOriginalFirstThunk)
                std::memcpy(idata.data() + iltOff + j * 8, &entry, 8);
            std::memcpy(idata.data() + iatOff + j * 8, &entry, 8);
        }

        ImportDescriptor raw{};
        raw.OriginalFirstThunk = d.zeroOriginalFirstThunk ? 0 : (kIdataRva + iltOff);
        raw.Name = kIdataRva + dllNameOff;
        raw.FirstThunk = kIdataRva + iatOff;
        std::memcpy(idata.data() + i * sizeof(ImportDescriptor), &raw, sizeof(raw));
    }

    b.addSection(".idata", kScnMemRead | kScnMemWrite, idata);
    b.setDataDir(kDirEntryImport, kIdataRva,
                 static_cast<uint32_t>((descs.size() + 1) * sizeof(ImportDescriptor)));

    auto file = b.build();
    auto vr = validatePe64(file.data(), file.size(), out.img);
    MT_CHECK(vr.ok);
    out.mapped = mt::mapFlat(file, out.img);
    return out;
}

void test_is_exit_process_import_matches() {
    MT_CHECK(isExitProcessImport("KERNEL32.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("kernel32.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("KeRnEl32.DlL", "ExitProcess"));
    MT_CHECK(isExitProcessImport("kernelbase.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("KERNELBASE.DLL", "ExitProcess"));
    MT_CHECK(isExitProcessImport("d2rcore.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("OpenLoaderCompatCore.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("OPENLOADERCOMPATCORE.DLL", "ExitProcess"));
    MT_CHECK(isExitProcessImport("api-ms-win-core-processthreads-l1-1-0.dll", "ExitProcess"));
    MT_CHECK(isExitProcessImport("API-MS-WIN-CORE-PROCESSTHREADS-L1-1-1.DLL", "ExitProcess"));
}

void test_is_exit_process_import_rejects() {
    MT_CHECK(!isExitProcessImport(nullptr, "ExitProcess"));
    MT_CHECK(!isExitProcessImport("kernel32.dll", nullptr));
    MT_CHECK(!isExitProcessImport(nullptr, nullptr));
    MT_CHECK(!isExitProcessImport("", "ExitProcess"));
    MT_CHECK(!isExitProcessImport("kernel32.dll", ""));
    MT_CHECK(!isExitProcessImport("kernel32.dll", "exitprocess"));
    MT_CHECK(!isExitProcessImport("kernel32.dll", "EXITPROCESS"));
    MT_CHECK(!isExitProcessImport("kernel32.dll", "ExitProcessEx"));
    MT_CHECK(!isExitProcessImport("kernel32.dll", "TerminateProcess"));
    MT_CHECK(!isExitProcessImport("user32.dll", "ExitProcess"));
    MT_CHECK(!isExitProcessImport("ntdll.dll", "ExitProcess"));
    MT_CHECK(!isExitProcessImport("api-ms-win-core-heap-l1-1-0.dll", "ExitProcess"));
    MT_CHECK(!isExitProcessImport("kernel32.dll.bak", "ExitProcess"));
}

void test_find_single_matching_dlls() {
    const char* dlls[] = {
        "KERNEL32.dll",
        "kernelbase.dll",
        "d2rcore.dll",
        "OpenLoaderCompatCore.dll",
        "api-ms-win-core-processthreads-l1-1-0.dll",
    };

    for (const char* dll : dlls) {
        auto b = mt::pe64WithImport(dll, "ExitProcess");
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);

        auto slots = findExitProcessIatSlotRvas(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{1});
        MT_CHECK_EQ(slots[0], uint32_t{0x2200});
    }
}

void test_find_multi_descriptor_and_filtering() {
    std::vector<SynthImportDesc> descs = {
        {
            "USER32.dll",
            false,
            {
                {false, 0, "ExitProcess"},
                {false, 0, "MessageBoxA"},
            },
        },
        {
            "KERNEL32.dll",
            false,
            {
                {false, 0, "GetCurrentProcessId"},
                {true, 42, ""},
                {false, 0, "ExitProcess"},
                {false, 0, "exitprocess"},
            },
        },
        {
            "API-MS-WIN-CORE-PROCESSTHREADS-L1-1-0.DLL",
            true,
            {
                {false, 0, "GetCurrentThreadId"},
                {false, 0, "ExitProcess"},
            },
        },
    };

    auto fx = buildMultiImportPe(descs);
    auto slots = findExitProcessIatSlotRvas(
        fx.mapped.data(), static_cast<uint32_t>(fx.mapped.size()), fx.img);

    MT_CHECK_EQ(slots.size(), size_t{2});
    MT_CHECK_EQ(slots[0], fx.iatBases[1] + 2u * 8u);
    MT_CHECK_EQ(slots[1], fx.iatBases[2] + 1u * 8u);
}

void test_find_ignores_ordinals_non_exit_and_no_imports() {
    {
        auto b = mt::pe64WithOrdinalImport("kernel32.dll", 123);
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);
        auto slots = findExitProcessIatSlotRvas(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{0});
    }
    {
        auto b = mt::pe64WithImport("kernel32.dll", "GetCurrentProcessId");
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);
        auto slots = findExitProcessIatSlotRvas(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{0});
    }
    {
        auto b = mt::pe64NoImports();
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);
        auto slots = findExitProcessIatSlotRvas(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{0});
    }
}

void test_find_bounds_checks() {
    auto b = mt::pe64WithImport("KERNEL32.dll", "ExitProcess");
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
    auto baseMapped = mt::mapFlat(file, img);
    const uint32_t imgSize = static_cast<uint32_t>(baseMapped.size());

    // Null / zero-size image.
    MT_CHECK_EQ(findExitProcessIatSlotRvas(nullptr, imgSize, img).size(), size_t{0});
    MT_CHECK_EQ(findExitProcessIatSlotRvas(baseMapped.data(), 0, img).size(), size_t{0});

    // Import directory RVA out of bounds.
    {
        ParsedImage badImg = img;
        badImg.opt.DataDirectories[kDirEntryImport].VirtualAddress = imgSize - 4;
        MT_CHECK_EQ(findExitProcessIatSlotRvas(baseMapped.data(), imgSize, badImg).size(), size_t{0});
    }

    // Descriptor Name RVA out of bounds.
    {
        auto mapped = baseMapped;
        ImportDescriptor desc{};
        std::memcpy(&desc, mapped.data() + 0x2000, sizeof(desc));
        desc.Name = imgSize + 0x10;
        std::memcpy(mapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});
    }

    // Unterminated DLL name running to end of image.
    {
        auto mapped = baseMapped;
        ImportDescriptor desc{};
        std::memcpy(&desc, mapped.data() + 0x2000, sizeof(desc));
        const uint32_t tailRva = imgSize - 12;
        std::memcpy(mapped.data() + tailRva, "KERNEL32.dll", 12);
        desc.Name = tailRva;
        std::memcpy(mapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});
    }

    // Hint/Name RVA out of bounds and with bogus upper 32 bits.
    {
        auto mapped = baseMapped;
        uint64_t badThunk = imgSize - 1;
        std::memcpy(mapped.data() + 0x2100, &badThunk, sizeof(badThunk));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});

        badThunk = (1ULL << 32) | 0x2400ULL;
        std::memcpy(mapped.data() + 0x2100, &badThunk, sizeof(badThunk));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});
    }

    // Unterminated function name running to end of image.
    {
        auto mapped = baseMapped;
        const uint32_t tailHintRva = imgSize - 13;
        mapped[tailHintRva] = 0;
        mapped[tailHintRva + 1] = 0;
        std::memcpy(mapped.data() + tailHintRva + 2, "ExitProcess", 11);
        uint64_t thunk = tailHintRva;
        std::memcpy(mapped.data() + 0x2100, &thunk, sizeof(thunk));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});
    }

    // IAT RVA out of bounds while ILT RVA is valid.
    {
        auto mapped = baseMapped;
        ImportDescriptor desc{};
        std::memcpy(&desc, mapped.data() + 0x2000, sizeof(desc));
        desc.FirstThunk = imgSize - 4;
        std::memcpy(mapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findExitProcessIatSlotRvas(mapped.data(), imgSize, img).size(), size_t{0});
    }
}

} // namespace

int main() {
    std::printf("Exit Hook Tests:\n");
    MT_RUN(test_is_exit_process_import_matches);
    MT_RUN(test_is_exit_process_import_rejects);
    MT_RUN(test_find_single_matching_dlls);
    MT_RUN(test_find_multi_descriptor_and_filtering);
    MT_RUN(test_find_ignores_ordinals_non_exit_and_no_imports);
    MT_RUN(test_find_bounds_checks);

    std::printf("\n========================================\n");
    std::printf("Results: %d/%d passed\n", mt::g_run - mt::g_fail, mt::g_run);
    return mt::g_fail ? 1 : 0;
}
