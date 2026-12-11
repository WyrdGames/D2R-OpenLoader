/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "test_harness.h"
#include "core_loader.h"
#ifdef _WIN32
#include "ol_mapper/mapper.h"
#endif

#include <string>
#include <string_view>

using namespace ol::mapper;

static void test_ascii_paths() {
    std::u16string out;

    MT_CHECK(buildCoreDllPath("", out));
    MT_CHECK(out == u"OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:\\Games\\D2R", out));
    MT_CHECK(out == u"C:\\Games\\D2R\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:\\Games\\D2R\\", out));
    MT_CHECK(out == u"C:\\Games\\D2R\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:/Games/D2R/", out));
    MT_CHECK(out == u"C:/Games/D2R/OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("\\", out));
    MT_CHECK(out == u"\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("/", out));
    MT_CHECK(out == u"/OpenLoaderCore.dll");
}

static void test_non_ascii_utf8_paths() {
    std::u16string out;

    MT_CHECK(buildCoreDllPath("C:\\Users\\Jos\xC3\xA9\\OpenLoader", out));
    MT_CHECK(out == u"C:\\Users\\Jos\u00E9\\OpenLoader\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:\\\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0", out));
    MT_CHECK(out == u"C:\\\u30B2\u30FC\u30E0\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:\\\xE4\xB8\xAD\xE6\x96\x87\\", out));
    MT_CHECK(out == u"C:\\\u4E2D\u6587\\OpenLoaderCore.dll");

    MT_CHECK(buildCoreDllPath("C:\\mods\\\xF0\x9F\x94\xA5", out));
    MT_CHECK(out == u"C:\\mods\\\U0001F525\\OpenLoaderCore.dll");
    MT_CHECK_EQ(out.size(), static_cast<size_t>(29));
    MT_CHECK((out[8] & 0xFC00u) == 0xD800u);
    MT_CHECK((out[9] & 0xFC00u) == 0xDC00u);

    MT_CHECK(buildCoreDllPath("\xF4\x8F\xBF\xBF/", out));
    MT_CHECK(out == u"\U0010FFFF/OpenLoaderCore.dll");
    MT_CHECK_EQ(out.size(), static_cast<size_t>(21));
    MT_CHECK((out[0] & 0xFC00u) == 0xD800u);
    MT_CHECK((out[1] & 0xFC00u) == 0xDC00u);
}

static void test_invalid_utf8_rejected() {
    const std::string_view badCases[] = {
        std::string_view("\x80", 1),
        std::string_view("C:\\foo\\\xBF", 8),
        std::string_view("\xC0\xAF", 2),
        std::string_view("\xC1\xBF", 2),
        std::string_view("\xC3", 1),
        std::string_view("\xE0\x80\xAF", 3),
        std::string_view("\xE3\x82", 2),
        std::string_view("\xED\xA0\x80", 3),
        std::string_view("\xED\xBF\xBF", 3),
        std::string_view("\xF0\x80\x80\xAF", 4),
        std::string_view("\xF0\x9F\x94", 3),
        std::string_view("\xF4\x90\x80\x80", 4),
        std::string_view("\xF5\x80\x80\x80", 4),
        std::string_view("\xFE", 1),
        std::string_view("\xFF", 1),
        std::string_view("C:\\foo\0bar", 10),
    };

    for (std::string_view bad : badCases) {
        std::u16string out = u"stale";
        MT_CHECK(!buildCoreDllPath(bad, out));
        MT_CHECK(out.empty());
    }

#ifdef _WIN32
    CoreLoadResult r = loadCore(std::string("C:\\bad\\\xFF\xFE"));
    MT_CHECK(!r.ok);
    MT_CHECK_EQ(r.exitCode, kExitCoreLoad);
    MT_CHECK_STR_CONTAINS(r.diagnostic, "UTF-8");
#endif
}

void run_core_loader_tests() {
    std::printf("Core Loader Tests:\n");
    MT_RUN(test_ascii_paths);
    MT_RUN(test_non_ascii_utf8_paths);
    MT_RUN(test_invalid_utf8_rejected);
}
