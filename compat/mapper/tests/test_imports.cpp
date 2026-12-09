/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "pe_fixture.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/imports.h"
#include <cstring>

using namespace ol::mapper;

static std::vector<uint8_t> mapFlat(const std::vector<uint8_t>& file,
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

static void tv05_import_by_name() {
    auto b = mt::pe64WithImport("kernel32.dll", "GetCurrentProcessId");
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK(ir.entries.size() >= 1);
    MT_CHECK_EQ(ir.entries[0].dllName, std::string("kernel32.dll"));
    MT_CHECK_EQ(ir.entries[0].funcName, std::string("GetCurrentProcessId"));
    MT_CHECK(!ir.entries[0].byOrdinal);
}

static void tv06_import_by_ordinal() {
    auto b = mt::pe64WithOrdinalImport("kernel32.dll", 42);
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK(ir.entries.size() >= 1);
    MT_CHECK(ir.entries[0].byOrdinal);
    MT_CHECK_EQ(ir.entries[0].ordinal, uint16_t{42});
}

static void tv07_import_redirect() {
    auto b = mt::pe64WithImport("TestRedirect.dll", "TestFunc");
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK(ir.entries.size() >= 1);
    MT_CHECK_EQ(ir.entries[0].dllName, std::string("TestRedirect.dll"));
    MT_CHECK_EQ(ir.entries[0].funcName, std::string("TestFunc"));
}

static void tv21_delay_import() {
    auto b = mt::pe64WithDelayImport("kernel32.dll", "GetCurrentProcessId");
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseDelayImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK(ir.entries.size() >= 1);
    MT_CHECK_EQ(ir.entries[0].dllName, std::string("kernel32.dll"));
    MT_CHECK_EQ(ir.entries[0].funcName, std::string("GetCurrentProcessId"));
}

static void tv22_delay_import_missing_dll() {
    auto b = mt::pe64WithDelayImport("nonexistent_delay.dll", "SomeFunc");
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseDelayImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK(ir.entries.size() >= 1);
    MT_CHECK_EQ(ir.entries[0].dllName, std::string("nonexistent_delay.dll"));
}

static void tv27_no_imports() {
    auto b = mt::pe64NoImports();
    auto data = b.build();

    ParsedImage img;
    auto vr = validatePe64(data.data(), data.size(), img);
    MT_CHECK(vr.ok);

    auto mapped = mapFlat(data, img);
    auto ir = parseImports(mapped.data(), img);
    MT_CHECK(ir.ok);
    MT_CHECK_EQ(ir.entries.size(), size_t{0});
}

void run_import_tests() {
    std::printf("Import Tests:\n");
    MT_RUN(tv05_import_by_name);
    MT_RUN(tv06_import_by_ordinal);
    MT_RUN(tv07_import_redirect);
    MT_RUN(tv21_delay_import);
    MT_RUN(tv22_delay_import_missing_dll);
    MT_RUN(tv27_no_imports);
}
