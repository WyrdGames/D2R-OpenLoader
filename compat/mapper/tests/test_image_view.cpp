/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"

#ifdef _WIN32

#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/mapper.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <string>
#include <vector>

using namespace ol::mapper;

namespace {

using EntryFn = int (*)();

MEMORY_BASIC_INFORMATION query(const void* address) {
    MEMORY_BASIC_INFORMATION mbi{};
    MT_CHECK(VirtualQuery(address, &mbi, sizeof(mbi)) == sizeof(mbi));
    return mbi;
}

bool parse(const std::vector<uint8_t>& data, ParsedImage& img) {
    const auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);
    return vr.ok;
}

bool checkMapped(const MapResult& mr) {
    MT_CHECK(mr.ok);
    if (!mr.ok) std::fprintf(stderr, "  map failed: exit=%d %s\n", mr.exitCode, mr.diagnostic.c_str());
    return mr.ok;
}

const SectionHeader* findSection(const ParsedImage& img, const char* name) {
    for (uint16_t i = 0; i < img.numSections; ++i)
        if (std::strncmp(img.sections[i].Name, name, sizeof(img.sections[i].Name)) == 0) return &img.sections[i];
    MT_CHECK(!"section not found");
    return nullptr;
}

std::wstring widen(const std::string& utf8) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), n);
    return wide;
}

DWORD writeOpenError(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    CloseHandle(h);
    return ERROR_SUCCESS;
}

DWORD faultCode(void (*fn)()) {
    __try {
        fn();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
    return 0;
}

// xor eax,eax; ret
mt::Pe64Builder returnZeroImage() {
    mt::Pe64Builder b;
    b.addSection(".text", kScnMemExecute | kScnMemRead, {0x31, 0xC0, 0xC3});
    return b;
}

void iv01_sec_image_type() {
    const auto data = returnZeroImage().build();
    ParsedImage img;
    if (!parse(data, img)) return;
    auto fx = mt::mapFixture(data, img, nullptr);
    if (!checkMapped(fx.mr)) return;

    auto* base = static_cast<uint8_t*>(fx.mr.image.base);
    const auto mbi = query(base);
    MT_CHECK(mbi.State == MEM_COMMIT);
    MT_CHECK(mbi.Type == MEM_IMAGE);
    MT_CHECK(mbi.AllocationBase == base);
    MT_CHECK(reinterpret_cast<EntryFn>(base + img.opt.AddressOfEntryPoint)() == 0);

    freeMappedImage(fx.mr.image, img);
}

void iv02_section_protections() {
    const auto data = mt::pe64MultiSection().build();
    ParsedImage img;
    if (!parse(data, img)) return;
    const auto* text = findSection(img, ".text");
    const auto* rdata = findSection(img, ".rdata");
    const auto* rw = findSection(img, ".data");
    if (!text || !rdata || !rw) return;
    auto fx = mt::mapFixture(data, img, nullptr);
    if (!checkMapped(fx.mr)) return;

    const auto* base = static_cast<const uint8_t*>(fx.mr.image.base);
    MT_CHECK(query(base).Protect == PAGE_READONLY);
    MT_CHECK(query(base + text->VirtualAddress).Protect == PAGE_EXECUTE_READ);
    MT_CHECK(query(base + rdata->VirtualAddress).Protect == PAGE_READONLY);
    const DWORD rwProtect = query(base + rw->VirtualAddress).Protect;
    MT_CHECK(rwProtect == PAGE_WRITECOPY || rwProtect == PAGE_READWRITE);

    freeMappedImage(fx.mr.image, img);
}

void iv03_relocated_fixture(bool dynamicBase) {
    constexpr uint32_t kSlot = 8;
    auto b = mt::minimalPe64WithReloc(kRelocDir64, kSlot);
    b.dynamicBase = dynamicBase;
    const auto data = b.build();
    ParsedImage img;
    if (!parse(data, img)) return;
    const auto* text = findSection(img, ".text");
    if (!text) return;

    void* blocker = VirtualAlloc(reinterpret_cast<void*>(img.opt.ImageBase), img.opt.SizeOfImage,
                                 MEM_RESERVE, PAGE_NOACCESS);
    MT_CHECK(blocker != nullptr);
    auto fx = mt::mapFixture(data, img, nullptr);
    if (blocker) VirtualFree(blocker, 0, MEM_RELEASE);
    if (!checkMapped(fx.mr)) return;

    const auto* base = static_cast<const uint8_t*>(fx.mr.image.base);
    const auto actual = reinterpret_cast<uint64_t>(base);
    MT_CHECK(actual != img.opt.ImageBase);
    MT_CHECK(fx.mr.image.kernelDelta + fx.mr.image.appliedDelta ==
             static_cast<int64_t>(actual - img.opt.ImageBase));

    uint64_t original = 0;
    uint64_t relocated = 0;
    std::memcpy(&original, data.data() + text->PointerToRawData + kSlot, sizeof(original));
    std::memcpy(&relocated, base + text->VirtualAddress + kSlot, sizeof(relocated));
    MT_CHECK(relocated == original + (actual - img.opt.ImageBase));

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + img.dos.e_lfanew);
    MT_CHECK(nt->OptionalHeader.ImageBase == actual);
    MT_CHECK(query(base).Type == MEM_IMAGE);

    freeMappedImage(fx.mr.image, img);
}

void iv03_relocated_dynamic_base() {
    iv03_relocated_fixture(true);
    iv03_relocated_fixture(false);
}

void iv04_verify_rejects_mismatch() {
    const auto data = returnZeroImage().build();
    ParsedImage img;
    if (!parse(data, img)) return;
    const auto* text = findSection(img, ".text");
    if (!text) return;

    const mt::TempImage temp(data);
    ImageFileResult opened = openImageFile(temp.path);
    MT_CHECK(opened.ok);
    if (!opened.ok) return;
    uint8_t& byte = opened.file.bytes[text->PointerToRawData];
    byte = static_cast<uint8_t>(~byte);

    MapResult mr = mapImageFile(opened.file, img, nullptr);
    MT_CHECK(!mr.ok);
    MT_CHECK(mr.exitCode == kExitImageVerify);
    if (mr.ok) freeMappedImage(mr.image, img);
}

void iv05_writer_excluded() {
    const auto data = returnZeroImage().build();
    ParsedImage img;
    if (!parse(data, img)) return;

    const mt::TempImage temp(data);
    const std::wstring path = widen(temp.path);
    ImageFileResult opened = openImageFile(temp.path);
    MT_CHECK(opened.ok);
    if (!opened.ok) return;
    MT_CHECK(writeOpenError(path) == ERROR_SHARING_VIOLATION);

    MapResult mr = mapImageFile(opened.file, img, nullptr);
    if (!checkMapped(mr)) return;
    MT_CHECK(writeOpenError(path) == ERROR_SHARING_VIOLATION);

    freeMappedImage(mr.image, img);
    MT_CHECK(writeOpenError(path) == ERROR_SUCCESS);
}

void iv06_patch_stays_image() {
    mt::Pe64Builder b;
    // mov eax,0; ret
    b.addSection(".text", kScnMemExecute | kScnMemRead, {0xB8, 0x00, 0x00, 0x00, 0x00, 0xC3});
    b.addSection(".rdata", kScnMemRead, std::vector<uint8_t>(16, 0x11));
    const auto data = b.build();
    ParsedImage img;
    if (!parse(data, img)) return;
    const auto* text = findSection(img, ".text");
    const auto* rdata = findSection(img, ".rdata");
    if (!text || !rdata) return;
    auto fx = mt::mapFixture(data, img, nullptr);
    if (!checkMapped(fx.mr)) return;

    auto* base = static_cast<uint8_t*>(fx.mr.image.base);
    uint8_t* slot = base + rdata->VirtualAddress;
    uint8_t* immediate = base + text->VirtualAddress + 1;
    DWORD slotOld = 0;
    DWORD codeOld = 0;
    const bool slotOpen = VirtualProtect(slot, sizeof(uint64_t), PAGE_READWRITE, &slotOld) != FALSE;
    const bool codeOpen = VirtualProtect(immediate, 1, PAGE_EXECUTE_READWRITE, &codeOld) != FALSE;
    MT_CHECK(slotOpen);
    MT_CHECK(codeOpen);

    if (slotOpen && codeOpen) {
        const uint64_t patched = 0x1122334455667788ULL;
        std::memcpy(slot, &patched, sizeof(patched));
        *immediate = 7;
        MT_CHECK(FlushInstructionCache(GetCurrentProcess(), immediate, 1));

        uint64_t readBack = 0;
        std::memcpy(&readBack, slot, sizeof(readBack));
        MT_CHECK(readBack == patched);
        MT_CHECK(reinterpret_cast<EntryFn>(base + img.opt.AddressOfEntryPoint)() == 7);

        const auto slotPage = query(slot);
        const auto codePage = query(immediate);
        MT_CHECK(slotPage.Type == MEM_IMAGE);
        MT_CHECK(codePage.Type == MEM_IMAGE);
        MT_CHECK(slotPage.Protect == PAGE_WRITECOPY || slotPage.Protect == PAGE_READWRITE);
        MT_CHECK(codePage.Protect == PAGE_EXECUTE_WRITECOPY || codePage.Protect == PAGE_EXECUTE_READWRITE);

        DWORD ignored = 0;
        MT_CHECK(VirtualProtect(slot, sizeof(uint64_t), slotOld, &ignored));
        MT_CHECK(VirtualProtect(immediate, 1, codeOld, &ignored));
        MT_CHECK(query(slot).Protect == PAGE_READONLY);
        MT_CHECK(query(immediate).Protect == PAGE_EXECUTE_READ);
        MT_CHECK(query(slot).Type == MEM_IMAGE);
        MT_CHECK(query(immediate).Type == MEM_IMAGE);
    }

    freeMappedImage(fx.mr.image, img);
}

void iv07_free_unmaps() {
    const auto data = returnZeroImage().build();
    ParsedImage img;
    if (!parse(data, img)) return;
    auto fx = mt::mapFixture(data, img, nullptr);
    if (!checkMapped(fx.mr)) return;

    const void* base = fx.mr.image.base;
    freeMappedImage(fx.mr.image, img);
    MT_CHECK(query(base).State == MEM_FREE);

    const BOOL deleted = DeleteFileW(widen(fx.file.path).c_str());
    MT_CHECK(deleted);
    if (deleted) fx.file.path.clear();
}

void iv08_seh_through_view() {
    // sub rsp,28h; xor eax,eax; mov rax,[rax]; add rsp,28h; ret
    const std::vector<uint8_t> code = {0x48, 0x83, 0xEC, 0x28, 0x31, 0xC0, 0x48,
                                       0x8B, 0x00, 0x48, 0x83, 0xC4, 0x28, 0xC3};
    // UNWIND_INFO: version 1, 4-byte prolog, one UWOP_ALLOC_SMALL of 28h
    const std::vector<uint8_t> unwindInfo = {0x01, 0x04, 0x01, 0x00, 0x04, 0x42, 0x00, 0x00};
    const RuntimeFunction rf{0x1000, static_cast<uint32_t>(0x1000 + code.size()), 0x2000};
    std::vector<uint8_t> pdata(sizeof(rf), 0);
    std::memcpy(pdata.data(), &rf, sizeof(rf));

    mt::Pe64Builder b;
    b.addSection(".text", kScnMemExecute | kScnMemRead, code);
    b.addSection(".rdata", kScnMemRead, unwindInfo);
    b.addSection(".pdata", kScnMemRead, pdata);
    b.setDataDir(kDirEntryException, 0x3000, sizeof(rf));
    const auto data = b.build();
    ParsedImage img;
    if (!parse(data, img)) return;
    auto fx = mt::mapFixture(data, img, nullptr);
    if (!checkMapped(fx.mr)) return;

    auto* base = static_cast<uint8_t*>(fx.mr.image.base);
    const auto fault = reinterpret_cast<void (*)()>(base + img.opt.AddressOfEntryPoint);
    MT_CHECK(faultCode(fault) == EXCEPTION_ACCESS_VIOLATION);

    freeMappedImage(fx.mr.image, img);
}

} // namespace

#endif // _WIN32

void runImageViewTests() {
    std::printf("Image View Tests:\n");
#ifdef _WIN32
    MT_RUN(iv01_sec_image_type);
    MT_RUN(iv02_section_protections);
    MT_RUN(iv03_relocated_dynamic_base);
    MT_RUN(iv04_verify_rejects_mismatch);
    MT_RUN(iv05_writer_excluded);
    MT_RUN(iv06_patch_stays_image);
    MT_RUN(iv07_free_unmaps);
    MT_RUN(iv08_seh_through_view);
#else
    MT_SKIP(iv01_sec_image_type, "Windows-only");
    MT_SKIP(iv02_section_protections, "Windows-only");
    MT_SKIP(iv03_relocated_dynamic_base, "Windows-only");
    MT_SKIP(iv04_verify_rejects_mismatch, "Windows-only");
    MT_SKIP(iv05_writer_excluded, "Windows-only");
    MT_SKIP(iv06_patch_stays_image, "Windows-only");
    MT_SKIP(iv07_free_unmaps, "Windows-only");
    MT_SKIP(iv08_seh_through_view, "Windows-only");
#endif
}
