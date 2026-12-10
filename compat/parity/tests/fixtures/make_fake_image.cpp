/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>

#include "fake_core.h"
#include "pe_fixture.h"

// Writes the synthetic image the fake cores patch: six .text functions with .pdata, a .rdata vtable, .data slots,
// ordinal imports from fake::kImportName and the .olfx site table. Usage: make_fake_image <out.pe>

namespace {

using namespace ol::mapper;

constexpr uint32_t kText = 0x1000, kRdata = 0x2000, kData = 0x3000, kPdata = 0x4000, kIdata = 0x5000, kFix = 0x6000;
constexpr uint32_t kFuncSize = 0x40, kFuncCount = 6;
constexpr uint32_t kUnwind = 0x40;
constexpr uint16_t kImports[] = {1, 13, 2074};
constexpr uint32_t kIltOff = 0x100, kIatOff = 0x200, kNameOff = 0x300;

constexpr uint32_t func(uint32_t i) { return kText + i * kFuncSize; }

template <typename T>
void put(std::vector<uint8_t>& v, size_t off, const T& value) {
    std::memcpy(v.data() + off, &value, sizeof value);
}

std::vector<uint8_t> text() {
    std::vector<uint8_t> v(kFuncSize * kFuncCount, 0xCC);
    for (uint32_t i = 0; i < kFuncCount; ++i) {
        uint8_t* f = v.data() + i * kFuncSize;
        const uint8_t prologue[] = {0x48, 0x83, 0xEC, 0x28, 0xB8, 0x01, 0x00, 0x00, 0x00};
        std::memcpy(f, prologue, sizeof prologue);
        for (uint32_t j = sizeof prologue; j + 1 < kFuncSize - 5; j += 2) {
            f[j] = 0x8B;
            f[j + 1] = 0xC0;
        }
        const uint8_t epilogue[] = {0x48, 0x83, 0xC4, 0x28, 0xC3};
        std::memcpy(f + kFuncSize - sizeof epilogue, epilogue, sizeof epilogue);
    }
    return v;
}

std::vector<uint8_t> rdata(uint64_t base) {
    std::vector<uint8_t> v(0x100, 0);
    for (uint32_t i = 0; i < 4; ++i)
        put(v, i * 8, base + func(i));
    const uint8_t unwind[] = {0x01, 0x04, 0x01, 0x00, 0x04, 0x42, 0x00, 0x00};
    std::memcpy(v.data() + kUnwind, unwind, sizeof unwind);
    return v;
}

std::vector<uint8_t> data(uint64_t base) {
    std::vector<uint8_t> v(0x40, 0);
    put(v, 0x00, base + func(4));
    const char text[] = "fake-data-region";
    std::memcpy(v.data() + 0x10, text, 16);
    return v;
}

std::vector<uint8_t> pdata() {
    std::vector<uint8_t> v(kFuncCount * sizeof(RuntimeFunction), 0);
    for (uint32_t i = 0; i < kFuncCount; ++i)
        put(v, i * sizeof(RuntimeFunction), RuntimeFunction{func(i), func(i) + kFuncSize, kRdata + kUnwind});
    return v;
}

std::vector<uint8_t> idata() {
    std::vector<uint8_t> v(0x400, 0);
    std::memcpy(v.data() + kNameOff, fake::kImportName, sizeof fake::kImportName);
    for (size_t i = 0; i < std::size(kImports); ++i) {
        uint64_t thunk = kImportOrdinalFlag64 | kImports[i];
        put(v, kIltOff + i * 8, thunk);
        put(v, kIatOff + i * 8, thunk);
    }
    ImportDescriptor desc{};
    desc.OriginalFirstThunk = kIdata + kIltOff;
    desc.Name = kIdata + kNameOff;
    desc.FirstThunk = kIdata + kIatOff;
    put(v, 0, desc);
    return v;
}

std::vector<uint8_t> fixTable() {
    const fake::FixEntry entries[] = {
        {"", func(0)}, {"", func(1)}, {"", func(2) + 0x10}, {"", func(3)}, {"", func(4) + 0x10}, {"", func(5) + 5},
        {"", kIdata + kIatOff + 2 * 8}, {"", kRdata + 8}, {"", kData + 0x00}, {"", kData + 0x08}, {"", kData + 0x10},
        {"", kData + 0x20},
    };
    const char* const names[] = {fake::kHookA, fake::kHookB, fake::kMidC, fake::kRetD, fake::kNopE, fake::kCodeF,
                                 fake::kIatG, fake::kVtH, fake::kFnI, fake::kDpJ, fake::kDataK, fake::kInitL};
    static_assert(std::size(entries) == std::size(names));
    std::vector<uint8_t> v((std::size(entries) + 1) * sizeof(fake::FixEntry), 0);
    for (size_t i = 0; i < std::size(entries); ++i) {
        fake::FixEntry e = entries[i];
        std::strncpy(e.name, names[i], sizeof e.name);
        put(v, i * sizeof e, e);
    }
    return v;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fputs("usage: make_fake_image <out.pe>\n", stderr);
        return 2;
    }
    mt::Pe64Builder b;
    b.imageBase = fake::kImageBase;
    b.addSection(".text", kScnMemExecute | kScnMemRead | 0x20u, text());
    b.addSection(".rdata", kScnMemRead | kScnMemWrite | 0x40u, rdata(b.imageBase));
    b.addSection(".data", kScnMemRead | kScnMemWrite | 0x40u, data(b.imageBase));
    b.addSection(".pdata", kScnMemRead | 0x40u, pdata());
    b.addSection(".idata", kScnMemRead | kScnMemWrite | 0x40u, idata());
    b.addSection(fake::kFixSection, kScnMemRead | 0x40u, fixTable());
    b.setDataDir(kDirEntryImport, kIdata, sizeof(ImportDescriptor) * 2);
    b.setDataDir(kDirEntryException, kPdata, kFuncCount * sizeof(RuntimeFunction));
    b.setDataDir(12, kIdata + kIatOff, static_cast<uint32_t>((std::size(kImports) + 1) * 8));
    const std::vector<uint8_t> pe = b.build();

    FILE* f = std::fopen(argv[1], "wb");
    if (!f || std::fwrite(pe.data(), 1, pe.size(), f) != pe.size() || std::fclose(f) != 0) {
        std::fprintf(stderr, "make_fake_image: cannot write %s\n", argv[1]);
        return 1;
    }
    return 0;
}
