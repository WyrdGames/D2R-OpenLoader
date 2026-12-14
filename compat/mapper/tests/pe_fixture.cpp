/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "pe_fixture.h"
#include <algorithm>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <iterator>
#endif

namespace mt {

using namespace ol::mapper;

static uint32_t alignUp(uint32_t v, uint32_t a) {
    return (v + a - 1) & ~(a - 1);
}

void Pe64Builder::addSection(const char* name, uint32_t chars,
                             const std::vector<uint8_t>& data) {
    SectionSpec s;
    std::memset(s.name, 0, 8);
    size_t len = std::strlen(name);
    if (len > 8) len = 8;
    std::memcpy(s.name, name, len);
    s.characteristics = chars;
    s.data = data;
    sections.push_back(std::move(s));
}

void Pe64Builder::setDataDir(int index, uint32_t rva, uint32_t size) {
    dataDirs.push_back({index, {rva, size}});
}

std::vector<uint8_t> Pe64Builder::build() const {
    uint32_t dosSize = 64;
    uint32_t peOff = alignUp(dosSize, 8);
    uint32_t coffOff = peOff + 4;
    uint32_t optOff = coffOff + 20;
    uint32_t optSize = static_cast<uint32_t>(
        offsetof(OptionalHeader64, DataDirectories) + numRvaAndSizes * sizeof(DataDirectory));
    uint32_t secTableOff = optOff + optSize;
    uint32_t numSec = static_cast<uint32_t>(sections.size());
    uint32_t headersEnd = secTableOff + numSec * 40;
    uint32_t sizeOfHeaders = alignUp(headersEnd, fileAlign);

    uint32_t nextVA = alignUp(sizeOfHeaders, sectionAlign);
    struct SecLayout {
        uint32_t va, vsize, rawOff, rawSize;
    };
    std::vector<SecLayout> layouts;
    uint32_t nextRaw = sizeOfHeaders;

    for (auto& sec : sections) {
        uint32_t dataSize = static_cast<uint32_t>(sec.data.size());
        uint32_t vsize = std::max(dataSize, 1u);
        uint32_t rawAligned = alignUp(dataSize, fileAlign);

        layouts.push_back({nextVA, vsize, dataSize > 0 ? nextRaw : 0, dataSize > 0 ? rawAligned : 0});
        nextVA += alignUp(vsize, sectionAlign);
        if (dataSize > 0)
            nextRaw += rawAligned;
    }

    uint32_t sizeOfImage = alignUp(nextVA, sectionAlign);
    uint32_t totalFileSize = nextRaw;

    std::vector<uint8_t> out(totalFileSize, 0);

    DosHeader dos{};
    dos.e_magic = kDosMagic;
    dos.e_lfanew = static_cast<int32_t>(peOff);
    std::memcpy(out.data(), &dos, sizeof(dos));

    uint32_t peSig = kNtSignature;
    std::memcpy(out.data() + peOff, &peSig, 4);

    CoffFileHeader coff{};
    coff.Machine = machine;
    coff.NumberOfSections = static_cast<uint16_t>(numSec);
    coff.TimeDateStamp = timeDateStamp;
    coff.SizeOfOptionalHeader = static_cast<uint16_t>(optSize);
    coff.Characteristics = 0x0022;  // EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE
    std::memcpy(out.data() + coffOff, &coff, sizeof(coff));

    OptionalHeader64 opt{};
    opt.Magic = optMagic;
    opt.ImageBase = imageBase;
    opt.SectionAlignment = sectionAlign;
    opt.FileAlignment = fileAlign;
    opt.SizeOfImage = sizeOfImage;
    opt.SizeOfHeaders = sizeOfHeaders;
    opt.NumberOfRvaAndSizes = numRvaAndSizes;
    opt.Subsystem = 3;  // WINDOWS_CUI
    opt.MajorSubsystemVersion = 6;
    // CreateThread(0) reads these from the process image once identity points at this view.
    opt.SizeOfStackReserve = 0x100000;
    opt.SizeOfStackCommit = 0x1000;
    opt.SizeOfHeapReserve = 0x100000;
    opt.SizeOfHeapCommit = 0x1000;
    if (dynamicBase)
        opt.DllCharacteristics |= 0x0040;  // DYNAMIC_BASE

    if (autoEntryPoint && !layouts.empty()) {
        opt.AddressOfEntryPoint = layouts[0].va;
    } else {
        opt.AddressOfEntryPoint = entryPointRva;
    }

    for (auto& [idx, dir] : dataDirs) {
        if (idx < static_cast<int>(numRvaAndSizes))
            opt.DataDirectories[idx] = dir;
    }

    size_t copySize = std::min<size_t>(optSize, sizeof(opt));
    std::memcpy(out.data() + optOff, &opt, copySize);

    for (uint32_t i = 0; i < numSec; ++i) {
        SectionHeader sh{};
        std::memcpy(sh.Name, sections[i].name, 8);
        sh.VirtualSize = layouts[i].vsize;
        sh.VirtualAddress = layouts[i].va;
        sh.SizeOfRawData = layouts[i].rawSize;
        sh.PointerToRawData = layouts[i].rawOff;
        sh.Characteristics = sections[i].characteristics;

        std::memcpy(out.data() + secTableOff + i * 40, &sh, sizeof(sh));

        if (!sections[i].data.empty() && layouts[i].rawOff > 0) {
            std::memcpy(out.data() + layouts[i].rawOff,
                        sections[i].data.data(), sections[i].data.size());
        }
    }

    return out;
}

std::vector<uint8_t> mapFlat(const std::vector<uint8_t>& file,
                             const ParsedImage& img) {
    std::vector<uint8_t> mapped(img.opt.SizeOfImage, 0);
    std::memcpy(mapped.data(), file.data(),
                std::min<size_t>(img.opt.SizeOfHeaders, file.size()));
    for (uint16_t i = 0; i < img.numSections; ++i) {
        auto& s = img.sections[i];
        if (s.SizeOfRawData > 0) {
            uint32_t copyLen = std::min(s.SizeOfRawData, s.VirtualSize);
            if (copyLen == 0) copyLen = s.SizeOfRawData;
            std::memcpy(mapped.data() + s.VirtualAddress,
                        file.data() + s.PointerToRawData, copyLen);
        }
    }
    return mapped;
}

Pe64Builder minimalPe64() {
    Pe64Builder b;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);
    return b;
}

Pe64Builder minimalPe64WithReloc(uint16_t relocType, uint32_t targetOffset) {
    Pe64Builder b;

    std::vector<uint8_t> textData(32, 0);
    textData[0] = 0xC3;
    uint64_t placeholder = b.imageBase + 0x1000 + targetOffset;
    std::memcpy(textData.data() + targetOffset, &placeholder,
                relocType == kRelocDir64 ? 8 : 4);

    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t textRva = 0x1000;
    uint32_t relocRva = 0x2000;

    BaseRelocBlock block;
    block.VirtualAddress = textRva;
    uint16_t entry = static_cast<uint16_t>((relocType << 12) | (targetOffset & 0xFFF));
    uint16_t padEntry = 0;
    block.SizeOfBlock = 8 + 4;

    std::vector<uint8_t> relocData(block.SizeOfBlock, 0);
    std::memcpy(relocData.data(), &block, 8);
    std::memcpy(relocData.data() + 8, &entry, 2);
    std::memcpy(relocData.data() + 10, &padEntry, 2);

    b.addSection(".reloc", kScnMemRead, relocData);
    b.setDataDir(kDirEntryBaseReloc, relocRva, block.SizeOfBlock);

    return b;
}

Pe64Builder pe64WithImport(const std::string& dllName, const std::string& funcName) {
    Pe64Builder b;

    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t idataRva = 0x2000;
    std::vector<uint8_t> idata(0x1000, 0);

    uint32_t descOff = 0;
    uint32_t iltOff  = 0x100;
    uint32_t iatOff  = 0x200;
    uint32_t nameOff = 0x300;
    uint32_t hintOff = 0x400;

    std::memcpy(idata.data() + nameOff, dllName.c_str(), dllName.size() + 1);

    uint16_t hint = 0;
    std::memcpy(idata.data() + hintOff, &hint, 2);
    std::memcpy(idata.data() + hintOff + 2, funcName.c_str(), funcName.size() + 1);

    uint64_t iltEntry = idataRva + hintOff;
    std::memcpy(idata.data() + iltOff, &iltEntry, 8);
    uint64_t iltTerm = 0;
    std::memcpy(idata.data() + iltOff + 8, &iltTerm, 8);

    std::memcpy(idata.data() + iatOff, &iltEntry, 8);
    std::memcpy(idata.data() + iatOff + 8, &iltTerm, 8);

    ImportDescriptor desc{};
    desc.OriginalFirstThunk = idataRva + iltOff;
    desc.Name = idataRva + nameOff;
    desc.FirstThunk = idataRva + iatOff;
    std::memcpy(idata.data() + descOff, &desc, sizeof(desc));

    b.addSection(".idata", kScnMemRead | kScnMemWrite, idata);
    b.setDataDir(kDirEntryImport, idataRva, sizeof(ImportDescriptor) * 2);

    return b;
}

Pe64Builder pe64WithOrdinalImport(const std::string& dllName, uint16_t ordinal) {
    Pe64Builder b;

    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t idataRva = 0x2000;
    std::vector<uint8_t> idata(0x1000, 0);

    uint32_t descOff = 0;
    uint32_t iltOff  = 0x100;
    uint32_t iatOff  = 0x200;
    uint32_t nameOff = 0x300;

    std::memcpy(idata.data() + nameOff, dllName.c_str(), dllName.size() + 1);

    uint64_t iltEntry = kImportOrdinalFlag64 | ordinal;
    std::memcpy(idata.data() + iltOff, &iltEntry, 8);
    uint64_t iltTerm = 0;
    std::memcpy(idata.data() + iltOff + 8, &iltTerm, 8);

    std::memcpy(idata.data() + iatOff, &iltEntry, 8);
    std::memcpy(idata.data() + iatOff + 8, &iltTerm, 8);

    ImportDescriptor desc{};
    desc.OriginalFirstThunk = idataRva + iltOff;
    desc.Name = idataRva + nameOff;
    desc.FirstThunk = idataRva + iatOff;
    std::memcpy(idata.data() + descOff, &desc, sizeof(desc));

    b.addSection(".idata", kScnMemRead | kScnMemWrite, idata);
    b.setDataDir(kDirEntryImport, idataRva, sizeof(ImportDescriptor) * 2);

    return b;
}

Pe64Builder pe64WithDelayImport(const std::string& dllName, const std::string& funcName) {
    Pe64Builder b;

    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t dataRva = 0x2000;
    std::vector<uint8_t> data(0x1000, 0);

    uint32_t descOff   = 0;
    uint32_t nameOff   = 0x100;
    uint32_t modOff    = 0x180;
    uint32_t intOff    = 0x200;
    uint32_t iatOff    = 0x300;
    uint32_t hintOff   = 0x400;

    std::memcpy(data.data() + nameOff, dllName.c_str(), dllName.size() + 1);

    uint16_t hint = 0;
    std::memcpy(data.data() + hintOff, &hint, 2);
    std::memcpy(data.data() + hintOff + 2, funcName.c_str(), funcName.size() + 1);

    uint64_t intEntry = dataRva + hintOff;
    std::memcpy(data.data() + intOff, &intEntry, 8);
    uint64_t intTerm = 0;
    std::memcpy(data.data() + intOff + 8, &intTerm, 8);

    std::memcpy(data.data() + iatOff, &intEntry, 8);
    std::memcpy(data.data() + iatOff + 8, &intTerm, 8);

    DelayLoadDescriptor desc{};
    desc.Attributes = 1;
    desc.DllNameRVA = dataRva + nameOff;
    desc.ModuleHandleRVA = dataRva + modOff;
    desc.ImportNameTableRVA = dataRva + intOff;
    desc.ImportAddressTableRVA = dataRva + iatOff;
    std::memcpy(data.data() + descOff, &desc, sizeof(desc));

    b.addSection(".didat", kScnMemRead | kScnMemWrite, data);
    b.setDataDir(kDirEntryDelayImport, dataRva, sizeof(DelayLoadDescriptor) * 2);

    return b;
}

Pe64Builder pe64MultiSection() {
    Pe64Builder b;

    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    std::vector<uint8_t> rdataData = {0x42};
    b.addSection(".rdata", kScnMemRead, rdataData);

    std::vector<uint8_t> dataData = {0x00, 0x00, 0x00, 0x00};
    b.addSection(".data", kScnMemRead | kScnMemWrite, dataData);

    std::vector<uint8_t> rsrcData = {0x01};
    b.addSection(".rsrc", kScnMemRead, rsrcData);

    return b;
}

Pe64Builder pe64LargeImage(uint32_t sizeOfImage) {
    Pe64Builder b;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);

    uint32_t lastSectionVA = sizeOfImage - b.sectionAlign;
    std::vector<uint8_t> padData(1, 0);

    SectionSpec pad;
    std::memset(pad.name, 0, 8);
    std::memcpy(pad.name, ".pad", 4);
    pad.characteristics = kScnMemRead;
    pad.data = padData;
    b.sections.push_back(std::move(pad));

    (void)lastSectionVA;
    return b;
}

Pe64Builder pe64NoImports() {
    Pe64Builder b;
    b.numRvaAndSizes = 1;
    std::vector<uint8_t> textData = {0xC3};
    b.addSection(".text", kScnMemExecute | kScnMemRead, textData);
    return b;
}

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& utf8) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), n);
    return wide;
}

std::string narrow(const std::wstring& wide) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
                                      nullptr, nullptr);
    std::string utf8(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), n, nullptr, nullptr);
    return utf8;
}

void deleteTempFile(const std::string& path) {
    if (!path.empty() && !DeleteFileW(widen(path).c_str()))
        std::fprintf(stderr, "  TempImage: DeleteFileW(%s) failed (error %lu)\n", path.c_str(), GetLastError());
}

} // namespace

TempImage::TempImage(const std::vector<uint8_t>& bytes) {
    static std::atomic<uint32_t> sequence{0};

    wchar_t dir[MAX_PATH + 1];
    const DWORD dirLen = GetTempPathW(static_cast<DWORD>(std::size(dir)), dir);
    if (dirLen == 0 || dirLen >= std::size(dir)) {
        std::fprintf(stderr, "  TempImage: GetTempPathW failed (error %lu)\n", GetLastError());
        return;
    }
    const std::wstring wide = std::wstring(dir, dirLen) + L"ol_mapper_" + std::to_wstring(GetCurrentProcessId()) +
                              L"_" + std::to_wstring(sequence.fetch_add(1)) + L".exe";

    HANDLE out = CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        std::fprintf(stderr, "  TempImage: CreateFileW failed (error %lu)\n", GetLastError());
        return;
    }
    path = narrow(wide);

    DWORD written = 0;
    const bool ok = WriteFile(out, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size();
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(out);
    if (!ok) {
        std::fprintf(stderr, "  TempImage: WriteFile failed (error %lu)\n", error);
        deleteTempFile(path);
        path.clear();
    }
}

TempImage::TempImage(TempImage&& other) noexcept : path(std::exchange(other.path, {})) {}

TempImage& TempImage::operator=(TempImage&& other) noexcept {
    if (this != &other) {
        deleteTempFile(path);
        path = std::exchange(other.path, {});
    }
    return *this;
}

TempImage::~TempImage() {
    deleteTempFile(path);
}

MappedFixture mapFixture(const std::vector<uint8_t>& bytes, const ParsedImage& img, const HandoffProfile* profile) {
    MappedFixture fx;
    fx.file = TempImage(bytes);
    ImageFileResult opened = openImageFile(fx.file.path);
    if (!opened.ok) {
        fx.mr.exitCode = opened.exitCode;
        fx.mr.diagnostic = opened.diagnostic;
        return fx;
    }
    fx.mr = mapImageFile(opened.file, img, profile);
    return fx;
}

#endif // _WIN32

} // namespace mt
