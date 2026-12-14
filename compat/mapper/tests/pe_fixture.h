/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_PE_FIXTURE_H
#define OL_MAPPER_PE_FIXTURE_H

#include "ol_mapper/pe_defs.h"
#include "ol_mapper/mapper.h"
#include <cstdint>
#include <string>
#include <vector>

namespace mt {

struct SectionSpec {
    char     name[8]{};
    uint32_t characteristics{};
    std::vector<uint8_t> data;
};

struct Pe64Builder {
    /* Not 0x140000000: that is the default base of the test executable
     * itself, so mapping at the preferred base would fail whenever the
     * executable is not relocated by ASLR. */
    uint64_t imageBase       = 0x0000000560000000ULL;
    uint32_t sectionAlign    = 0x1000;
    uint32_t fileAlign       = 0x200;
    uint32_t entryPointRva   = 0;
    uint32_t timeDateStamp   = 0x12345678;
    uint16_t machine         = ol::mapper::kMachineAmd64;
    uint16_t optMagic        = ol::mapper::kPe64Magic;
    uint16_t numRvaAndSizes  = 16;
    bool     autoEntryPoint  = true;
    bool     dynamicBase     = false;
    std::vector<SectionSpec> sections;
    std::vector<std::pair<int, ol::mapper::DataDirectory>> dataDirs;

    void addSection(const char* name, uint32_t chars,
                    const std::vector<uint8_t>& data);

    void setDataDir(int index, uint32_t rva, uint32_t size);

    std::vector<uint8_t> build() const;
};

std::vector<uint8_t> mapFlat(const std::vector<uint8_t>& file,
                             const ol::mapper::ParsedImage& img);

Pe64Builder minimalPe64();
Pe64Builder minimalPe64WithReloc(uint16_t relocType, uint32_t targetOffset);
Pe64Builder pe64WithImport(const std::string& dllName, const std::string& funcName);
Pe64Builder pe64WithOrdinalImport(const std::string& dllName, uint16_t ordinal);
Pe64Builder pe64WithDelayImport(const std::string& dllName, const std::string& funcName);
Pe64Builder pe64MultiSection();
Pe64Builder pe64LargeImage(uint32_t sizeOfImage);
Pe64Builder pe64NoImports();

#ifdef _WIN32

// Image bytes written to a temporary file, which the destructor deletes.
struct TempImage {
    std::string path;

    TempImage() = default;
    explicit TempImage(const std::vector<uint8_t>& bytes);
    TempImage(TempImage&& other) noexcept;
    TempImage& operator=(TempImage&& other) noexcept;
    ~TempImage();
};

struct MappedFixture {
    TempImage file;
    ol::mapper::MapResult mr;
};

MappedFixture mapFixture(const std::vector<uint8_t>& bytes,
                         const ol::mapper::ParsedImage& img,
                         const ol::mapper::HandoffProfile* profile);

#endif // _WIN32

} // namespace mt

#endif
