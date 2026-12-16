/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/cmdline_hook.h"
#include "ol_mapper/pe_validate.h"

#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include "ol_mapper/mapper.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <intrin.h>
#include <cstddef>
#include <initializer_list>
#endif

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

void test_quote_win32_arg() {
    MT_CHECK_EQ(quoteWin32Arg("SampleMod"), std::string("SampleMod"));
    MT_CHECK_EQ(quoteWin32Arg("-txt"), std::string("-txt"));
    MT_CHECK_EQ(quoteWin32Arg("C:\\Games\\Sample"), std::string("C:\\Games\\Sample"));
    MT_CHECK_EQ(quoteWin32Arg(""), std::string("\"\""));
    MT_CHECK_EQ(quoteWin32Arg("Sample Mod"), std::string("\"Sample Mod\""));
    MT_CHECK_EQ(quoteWin32Arg("a\tb"), std::string("\"a\tb\""));
    MT_CHECK_EQ(quoteWin32Arg("a\nb"), std::string("\"a\nb\""));
    MT_CHECK_EQ(quoteWin32Arg("a\vb"), std::string("\"a\vb\""));
    MT_CHECK_EQ(quoteWin32Arg("a\"b"), std::string("\"a\\\"b\""));
    MT_CHECK_EQ(quoteWin32Arg("C:\\My Games\\"), std::string("\"C:\\My Games\\\\\""));
    MT_CHECK_EQ(quoteWin32Arg("a b\\\\"), std::string("\"a b\\\\\\\\\""));
    MT_CHECK_EQ(quoteWin32Arg("a\\\"b"), std::string("\"a\\\\\\\"b\""));
    MT_CHECK_EQ(quoteWin32Arg("a\\\\\"b"), std::string("\"a\\\\\\\\\\\"b\""));
    MT_CHECK_EQ(quoteWin32Arg("a\\b c"), std::string("\"a\\b c\""));
}

void test_format_game_command_line() {
    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Program Files\\Sample Game\\Game.exe", "", {}),
        std::string("\"C:\\Program Files\\Sample Game\\Game.exe\""));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\Sample\\Game.exe", "SampleMod", {}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -mod SampleMod"));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\Sample\\Game.exe", "", {"-txt"}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -txt"));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\Sample\\Game.exe", "SampleMod", {"-txt"}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -mod SampleMod -txt"));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\Sample\\Game.exe", "Sample Mod", {"-txt", "arg with spaces"}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -mod \"Sample Mod\" -txt \"arg with spaces\""));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\Sample\\Game.exe", "SampleMod", {"-mod", "OtherMod", "-txt"}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -mod OtherMod -txt"));

    MT_CHECK_EQ(
        formatGameCommandLine("C:\\Games\\\"Quoted\"\\Game.exe", "", {}),
        std::string("\"C:\\Games\\Quoted\\Game.exe\""));

#ifdef _WIN32
    MT_CHECK_EQ(
        formatGameCommandLine("C:/Games/Sample/Game.exe", "SampleMod", {"-txt"}),
        std::string("\"C:\\Games\\Sample\\Game.exe\" -mod SampleMod -txt"));
#else
    MT_CHECK_EQ(
        formatGameCommandLine("/opt/sample/game.exe", "SampleMod", {"-txt"}),
        std::string("\"/opt/sample/game.exe\" -mod SampleMod -txt"));
#endif
}

void test_is_command_line_import() {
    bool isWide = false;

    MT_CHECK(isCommandLineImport("kernel32.dll", "GetCommandLineW", isWide));
    MT_CHECK(isWide);

    MT_CHECK(isCommandLineImport("KERNEL32.DLL", "GetCommandLineA", isWide));
    MT_CHECK(!isWide);

    MT_CHECK(isCommandLineImport("C:\\Windows\\System32\\KERNEL32.dll", "GetCommandLineW", isWide));
    MT_CHECK(isWide);

    MT_CHECK(isCommandLineImport("KERNELBASE.DLL", "GetCommandLineA", isWide));
    MT_CHECK(!isWide);

    MT_CHECK(isCommandLineImport("api-ms-win-core-processenvironment-l1-1-0.dll", "GetCommandLineW", isWide));
    MT_CHECK(isWide);

    MT_CHECK(isCommandLineImport("API-MS-WIN-CORE-PROCESSENVIRONMENT-L1-1-1.DLL", "GetCommandLineA", isWide));
    MT_CHECK(!isWide);

    MT_CHECK(isCommandLineImport("d2rcore.dll", "GetCommandLineW", isWide));
    MT_CHECK(isWide);

    MT_CHECK(isCommandLineImport("OpenLoaderCompatCore.dll", "GetCommandLineA", isWide));
    MT_CHECK(!isWide);

    isWide = true;
    MT_CHECK(!isCommandLineImport("user32.dll", "GetCommandLineW", isWide));
    MT_CHECK(isWide);
    MT_CHECK(!isCommandLineImport("ntdll.dll", "GetCommandLineA", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll.bak", "GetCommandLineW", isWide));
    MT_CHECK(!isCommandLineImport("api-ms-win-core-processthreads-l1-1-0.dll", "GetCommandLineW", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", "getcommandlinew", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", "GETCOMMANDLINEA", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", "GetCommandLineEx", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", "ExitProcess", isWide));
    MT_CHECK(!isCommandLineImport("", "GetCommandLineW", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", "", isWide));
    MT_CHECK(!isCommandLineImport(nullptr, "GetCommandLineW", isWide));
    MT_CHECK(!isCommandLineImport("kernel32.dll", nullptr, isWide));
    MT_CHECK(!isCommandLineImport(nullptr, nullptr, isWide));
}

void test_find_command_line_iat_slots() {
    std::vector<SynthImportDesc> descs = {
        {
            "USER32.dll",
            false,
            {
                {false, 0, "GetCommandLineW"},
                {false, 0, "MessageBoxA"},
            },
        },
        {
            "KERNEL32.dll",
            false,
            {
                {false, 0, "GetCurrentProcessId"},
                {true, 7, ""},
                {false, 0, "GetCommandLineW"},
                {false, 0, "GetCommandLineA"},
                {false, 0, "getcommandlinew"},
            },
        },
        {
            "API-MS-WIN-CORE-PROCESSENVIRONMENT-L1-1-0.DLL",
            true,
            {
                {false, 0, "GetCommandLineA"},
            },
        },
    };

    auto fx = buildMultiImportPe(descs);
    auto slots = findCommandLineIatSlots(
        fx.mapped.data(), static_cast<uint32_t>(fx.mapped.size()), fx.img);

    MT_CHECK_EQ(slots.size(), size_t{3});
    if (slots.size() == 3) {
        MT_CHECK_EQ(slots[0].rva, fx.iatBases[1] + 2u * 8u);
        MT_CHECK(slots[0].isWide);
        MT_CHECK_EQ(slots[1].rva, fx.iatBases[1] + 3u * 8u);
        MT_CHECK(!slots[1].isWide);
        MT_CHECK_EQ(slots[2].rva, fx.iatBases[2]);
        MT_CHECK(!slots[2].isWide);
    }
}

void test_find_delay_load_and_va_slots() {
    {
        auto b = mt::pe64WithDelayImport("KERNEL32.dll", "GetCommandLineW");
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);

        auto slots = findCommandLineIatSlots(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{1});
        if (slots.size() == 1) {
            MT_CHECK_EQ(slots[0].rva, uint32_t{0x2300});
            MT_CHECK(slots[0].isWide);
        }
    }

    {
        mt::Pe64Builder b;
        b.imageBase = 0x10000000ULL;
        b.addSection(".text", kScnMemExecute | kScnMemRead, {0xC3});

        constexpr uint32_t kDataRva = 2u * 4096u;
        constexpr uint32_t kBase32 = 0x10000000u;
        std::vector<uint8_t> data(0x1000u, 0);

        constexpr uint32_t kNameOff = 0x100u;
        constexpr uint32_t kIntOff  = 0x200u;
        constexpr uint32_t kIatOff  = 0x300u;
        constexpr uint32_t kHintOff = 0x400u;

        const char* dll = "KERNELBASE.dll";
        const char* fn = "GetCommandLineA";
        std::memcpy(data.data() + kNameOff, dll, std::strlen(dll) + 1);
        std::memcpy(data.data() + kHintOff + 2, fn, std::strlen(fn) + 1);

        const uint64_t intEntry = b.imageBase + kDataRva + kHintOff;
        std::memcpy(data.data() + kIntOff, &intEntry, sizeof(intEntry));
        std::memcpy(data.data() + kIatOff, &intEntry, sizeof(intEntry));

        DelayLoadDescriptor desc{};
        desc.Attributes = 0;
        desc.DllNameRVA = kBase32 + kDataRva + kNameOff;
        desc.ImportNameTableRVA = kBase32 + kDataRva + kIntOff;
        desc.ImportAddressTableRVA = kBase32 + kDataRva + kIatOff;
        std::memcpy(data.data(), &desc, sizeof(desc));

        b.addSection(".didat", kScnMemRead | kScnMemWrite, data);
        b.setDataDir(kDirEntryDelayImport, kDataRva, sizeof(DelayLoadDescriptor) * 2);

        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);

        auto slots = findCommandLineIatSlots(
            mapped.data(), static_cast<uint32_t>(mapped.size()), img);
        MT_CHECK_EQ(slots.size(), size_t{1});
        if (slots.size() == 1) {
            MT_CHECK_EQ(slots[0].rva, kDataRva + kIatOff);
            MT_CHECK(!slots[0].isWide);
        }
    }
}

void test_find_bounds_checks() {
    {
        auto b = mt::pe64NoImports();
        auto file = b.build();
        ParsedImage img;
        MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
        auto mapped = mt::mapFlat(file, img);
        MT_CHECK_EQ(findCommandLineIatSlots(mapped.data(), static_cast<uint32_t>(mapped.size()), img).size(),
                    size_t{0});
    }

    auto b = mt::pe64WithImport("KERNEL32.dll", "GetCommandLineW");
    auto file = b.build();
    ParsedImage img;
    MT_CHECK(validatePe64(file.data(), file.size(), img).ok);
    auto baseMapped = mt::mapFlat(file, img);
    const uint32_t imgSize = static_cast<uint32_t>(baseMapped.size());

    MT_CHECK_EQ(findCommandLineIatSlots(nullptr, imgSize, img).size(), size_t{0});
    MT_CHECK_EQ(findCommandLineIatSlots(baseMapped.data(), 0, img).size(), size_t{0});

    {
        ParsedImage badImg = img;
        badImg.opt.DataDirectories[kDirEntryImport].VirtualAddress = imgSize - 4;
        MT_CHECK_EQ(findCommandLineIatSlots(baseMapped.data(), imgSize, badImg).size(), size_t{0});
    }

    {
        auto mapped = baseMapped;
        ImportDescriptor desc{};
        std::memcpy(&desc, mapped.data() + 0x2000, sizeof(desc));
        const uint32_t tailRva = imgSize - 12;
        std::memcpy(mapped.data() + tailRva, "KERNEL32.dll", 12);
        desc.Name = tailRva;
        std::memcpy(mapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findCommandLineIatSlots(mapped.data(), imgSize, img).size(), size_t{0});
    }

    {
        auto mapped = baseMapped;
        uint64_t badThunk = (1ULL << 32) | 0x2400ULL;
        std::memcpy(mapped.data() + 0x2100, &badThunk, sizeof(badThunk));
        MT_CHECK_EQ(findCommandLineIatSlots(mapped.data(), imgSize, img).size(), size_t{0});
    }

    {
        auto mapped = baseMapped;
        const uint32_t tailHintRva = imgSize - 17;
        mapped[tailHintRva] = 0;
        mapped[tailHintRva + 1] = 0;
        std::memcpy(mapped.data() + tailHintRva + 2, "GetCommandLineW", 15);
        uint64_t thunk = tailHintRva;
        std::memcpy(mapped.data() + 0x2100, &thunk, sizeof(thunk));
        MT_CHECK_EQ(findCommandLineIatSlots(mapped.data(), imgSize, img).size(), size_t{0});
    }

    {
        auto mapped = baseMapped;
        ImportDescriptor desc{};
        std::memcpy(&desc, mapped.data() + 0x2000, sizeof(desc));
        desc.FirstThunk = imgSize - 4;
        std::memcpy(mapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findCommandLineIatSlots(mapped.data(), imgSize, img).size(), size_t{0});
    }

    {
        auto db = mt::pe64WithDelayImport("KERNEL32.dll", "GetCommandLineW");
        auto dfile = db.build();
        ParsedImage dimg;
        MT_CHECK(validatePe64(dfile.data(), dfile.size(), dimg).ok);
        auto dmapped = mt::mapFlat(dfile, dimg);
        const uint32_t dSize = static_cast<uint32_t>(dmapped.size());
        DelayLoadDescriptor desc{};
        std::memcpy(&desc, dmapped.data() + 0x2000, sizeof(desc));
        desc.ImportAddressTableRVA = dSize - 4;
        std::memcpy(dmapped.data() + 0x2000, &desc, sizeof(desc));
        MT_CHECK_EQ(findCommandLineIatSlots(dmapped.data(), dSize, dimg).size(), size_t{0});
    }
}

#ifdef _WIN32

struct TestUnicodeString64 {
    uint16_t Length;
    uint16_t MaximumLength;
    uint32_t pad;
    wchar_t* Buffer;
};

struct TestProcParamsPrefix {
    uint8_t             reserved[0x70];
    TestUnicodeString64 CommandLine;
};

struct TestPebPrefix {
    uint8_t               reserved[0x20];
    TestProcParamsPrefix* ProcessParameters;
};

TestUnicodeString64* readPebCommandLine() noexcept {
    auto* peb = reinterpret_cast<TestPebPrefix*>(__readgsqword(0x60));
    return (peb && peb->ProcessParameters) ? &peb->ProcessParameters->CommandLine : nullptr;
}

struct CmdLineProbeResult {
    const wchar_t* widePtr{nullptr};
    const char*    ansiPtr{nullptr};
};

mt::Pe64Builder buildExecutableCmdLinePe(uint32_t& outIatWRva, uint32_t& outIatARva) {
    constexpr uint32_t kTextRva  = 1u * 4096u;
    constexpr uint32_t kIdataRva = 2u * 4096u;
    constexpr uint32_t kRelocRva = 3u * 4096u;
    constexpr uint32_t kIltOff   = 0x100u;
    constexpr uint32_t kIatOff   = 0x200u;
    constexpr uint32_t kDllOff   = 0x300u;
    constexpr uint32_t kHintWOff = 0x400u;
    constexpr uint32_t kHintAOff = 0x420u;

    outIatWRva = kIdataRva + kIatOff;
    outIatARva = kIdataRva + kIatOff + 8u;

    // Position-independent x64 probe: saves rbx, calls GetCommandLineW/A via IAT, stores both pointers into *rcx.
    std::vector<uint8_t> code;
    auto pushBytes = [&](std::initializer_list<uint8_t> bytes) {
        code.insert(code.end(), bytes.begin(), bytes.end());
    };
    auto pushI32 = [&](int32_t v) {
        uint8_t raw[4];
        std::memcpy(raw, &v, sizeof(raw));
        code.insert(code.end(), raw, raw + 4);
    };

    pushBytes({0x53});
    pushBytes({0x48, 0x83, 0xEC, 0x20});
    pushBytes({0x48, 0x89, 0xCB});
    pushBytes({0xFF, 0x15});
    pushI32(static_cast<int32_t>(outIatWRva - (kTextRva + static_cast<uint32_t>(code.size()) + 4u)));
    pushBytes({0x48, 0x89, 0x03});
    pushBytes({0xFF, 0x15});
    pushI32(static_cast<int32_t>(outIatARva - (kTextRva + static_cast<uint32_t>(code.size()) + 4u)));
    pushBytes({0x48, 0x89, 0x43, 0x08});
    pushBytes({0x48, 0x83, 0xC4, 0x20});
    pushBytes({0x5B});
    pushBytes({0xC3});

    mt::Pe64Builder b;
    b.addSection(".text", kScnMemExecute | kScnMemRead, code);

    std::vector<uint8_t> idata(0x1000u, 0);
    const char* dll = "KERNEL32.dll";
    const char* fnW = "GetCommandLineW";
    const char* fnA = "GetCommandLineA";
    std::memcpy(idata.data() + kDllOff, dll, std::strlen(dll) + 1);
    std::memcpy(idata.data() + kHintWOff + 2, fnW, std::strlen(fnW) + 1);
    std::memcpy(idata.data() + kHintAOff + 2, fnA, std::strlen(fnA) + 1);

    const uint64_t thunkW = kIdataRva + kHintWOff;
    const uint64_t thunkA = kIdataRva + kHintAOff;
    std::memcpy(idata.data() + kIltOff, &thunkW, 8);
    std::memcpy(idata.data() + kIltOff + 8, &thunkA, 8);
    std::memcpy(idata.data() + kIatOff, &thunkW, 8);
    std::memcpy(idata.data() + kIatOff + 8, &thunkA, 8);

    ImportDescriptor desc{};
    desc.OriginalFirstThunk = kIdataRva + kIltOff;
    desc.Name = kIdataRva + kDllOff;
    desc.FirstThunk = kIdataRva + kIatOff;
    std::memcpy(idata.data(), &desc, sizeof(desc));

    // Read-only .idata exercises VirtualProtect during hook install and restore.
    b.addSection(".idata", kScnMemRead, idata);
    b.setDataDir(kDirEntryImport, kIdataRva, sizeof(ImportDescriptor) * 2);

    BaseRelocBlock relocBlock{};
    relocBlock.VirtualAddress = kTextRva;
    relocBlock.SizeOfBlock = 12;
    std::vector<uint8_t> reloc(12, 0);
    std::memcpy(reloc.data(), &relocBlock, sizeof(relocBlock));
    b.addSection(".reloc", kScnMemRead, reloc);
    b.setDataDir(kDirEntryBaseReloc, kRelocRva, relocBlock.SizeOfBlock);

    return b;
}

void test_mapped_pe64_cmdline_hook() {
    uint32_t iatWRva = 0;
    uint32_t iatARva = 0;
    auto b = buildExecutableCmdLinePe(iatWRva, iatARva);
    auto file = b.build();

    ParsedImage img;
    MT_CHECK(validatePe64(file.data(), file.size(), img).ok);

    auto fx = mt::mapFixture(file, img, nullptr);
    MT_CHECK(fx.mr.ok);
    if (!fx.mr.ok || !fx.mr.image.base) {
        std::fprintf(stderr, "  map failed: exit=%d %s\n", fx.mr.exitCode, fx.mr.diagnostic.c_str());
        return;
    }

    auto* base = static_cast<uint8_t*>(fx.mr.image.base);
    auto* iatWSlot = reinterpret_cast<uint64_t*>(base + iatWRva);
    auto* iatASlot = reinterpret_cast<uint64_t*>(base + iatARva);
    const uint64_t origIatW = *iatWSlot;
    const uint64_t origIatA = *iatASlot;
    MT_CHECK(origIatW != 0);
    MT_CHECK(origIatA != 0);

    TestUnicodeString64* pebCmd = readPebCommandLine();
    MT_CHECK(pebCmd != nullptr);
    const uint16_t origPebLen = pebCmd ? pebCmd->Length : 0;
    const uint16_t origPebMaxLen = pebCmd ? pebCmd->MaximumLength : 0;
    wchar_t* const origPebBuf = pebCmd ? pebCmd->Buffer : nullptr;

    CommandLineHook badHook;
    MT_CHECK(!installCommandLineHook(base, fx.mr.image.sizeOfImage, img, std::string("\xFF\xFE"), badHook));
    MT_CHECK(!badHook.active);
    MT_CHECK_EQ(*iatWSlot, origIatW);
    MT_CHECK_EQ(*iatASlot, origIatA);

    const std::string cmdLine = formatGameCommandLine(
        "C:\\Games\\Sample\\Game.exe", "SampleMod", {"-txt"});

    CommandLineHook hook;
    MT_CHECK(installCommandLineHook(base, fx.mr.image.sizeOfImage, img, cmdLine, hook));
    MT_CHECK(hook.active);
    MT_CHECK_EQ(hook.patched.size(), size_t{2});

    using ProbeFn = void (*)(CmdLineProbeResult*);
    auto probeFn = reinterpret_cast<ProbeFn>(base + img.opt.AddressOfEntryPoint);
    CmdLineProbeResult probe{};
    probeFn(&probe);

    MT_CHECK(probe.widePtr != nullptr);
    MT_CHECK(probe.ansiPtr != nullptr);

    if (probe.widePtr) {
        const std::wstring gotW(probe.widePtr);
        MT_CHECK(gotW.find(L"-mod SampleMod") != std::wstring::npos);
        MT_CHECK(gotW.find(L"-txt") != std::wstring::npos);
        MT_CHECK(gotW.find(L"--dry-run") == std::wstring::npos);

        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(probe.widePtr, &argc);
        MT_CHECK(argv != nullptr);
        if (argv) {
            MT_CHECK_EQ(argc, 4);
            if (argc == 4) {
                MT_CHECK(std::wstring(argv[0]) == L"C:\\Games\\Sample\\Game.exe");
                MT_CHECK(std::wstring(argv[1]) == L"-mod");
                MT_CHECK(std::wstring(argv[2]) == L"SampleMod");
                MT_CHECK(std::wstring(argv[3]) == L"-txt");
            }
            LocalFree(argv);
        }

        if (pebCmd) {
            MT_CHECK(hook.pebPatched);
            MT_CHECK(pebCmd->Buffer != nullptr);
            MT_CHECK_EQ(pebCmd->Length, static_cast<uint16_t>(gotW.size() * sizeof(wchar_t)));
            MT_CHECK_EQ(pebCmd->MaximumLength, static_cast<uint16_t>((gotW.size() + 1) * sizeof(wchar_t)));
            if (pebCmd->Buffer) {
                MT_CHECK(std::wstring(pebCmd->Buffer, pebCmd->Length / sizeof(wchar_t)) == gotW);
            }
        }
    }

    if (probe.ansiPtr) {
        const std::string gotA(probe.ansiPtr);
        MT_CHECK_STR_CONTAINS(gotA, "-mod SampleMod");
        MT_CHECK_STR_CONTAINS(gotA, "-txt");
        MT_CHECK(gotA.find("--dry-run") == std::string::npos);
    }

    removeCommandLineHook(hook);
    MT_CHECK(!hook.active);
    MT_CHECK(!hook.pebPatched);
    MT_CHECK_EQ(hook.patched.size(), size_t{0});
    MT_CHECK_EQ(*iatWSlot, origIatW);
    MT_CHECK_EQ(*iatASlot, origIatA);
    if (pebCmd) {
        MT_CHECK_EQ(pebCmd->Length, origPebLen);
        MT_CHECK_EQ(pebCmd->MaximumLength, origPebMaxLen);
        MT_CHECK(pebCmd->Buffer == origPebBuf);
    }

    removeCommandLineHook(hook);
    freeMappedImage(fx.mr.image, img);
}

#else

void test_mapped_pe64_cmdline_hook() {
    MT_SKIP(test_mapped_pe64_cmdline_hook, "Windows-only");
}

#endif // _WIN32

} // namespace

void runCmdlineHookTests() {
    std::printf("Command Line Hook Tests:\n");
    MT_RUN(test_quote_win32_arg);
    MT_RUN(test_format_game_command_line);
    MT_RUN(test_is_command_line_import);
    MT_RUN(test_find_command_line_iat_slots);
    MT_RUN(test_find_delay_load_and_va_slots);
    MT_RUN(test_find_bounds_checks);
    MT_RUN(test_mapped_pe64_cmdline_hook);
}
