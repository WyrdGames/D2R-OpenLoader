// PRIVATE. Checks the modinfo.json savepath parse and the mods\<name> save folder naming.

#include "save_dir.hpp"

#include <cstdio>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL %s\n", what);
    }
}

}  // namespace

int main() {
    using olp::host::modinfoSavePath;
    using olp::host::modSaveFolder;
    check(modinfoSavePath("{\n  \"name\": \"examplemod\",\n  \"savepath\": \"examplemod/\"\n}") == "examplemod/", "savepath read");
    check(modinfoSavePath("{\"savepath\" :\t\"a/b\"}") == "a/b", "savepath with spaces around the colon");
    check(modinfoSavePath("{\"name\": \"examplemod\"}").empty(), "no savepath");
    check(modinfoSavePath("{\"savepath\": 3}").empty(), "savepath not a string");
    check(modinfoSavePath("{\"savepath\": \"x\\\\y\"}").empty(), "escaped savepath refused");
    check(modinfoSavePath("{\"savepath\": \"open").empty(), "unterminated savepath");
    check(modSaveFolder("examplemod/", "fallback") == "examplemod", "trailing slash dropped");
    check(modSaveFolder("a/b//", "fallback") == "a\\b", "slashes become backslashes");
    check(modSaveFolder("", "examplemod") == "examplemod", "mod name when no savepath");
    check(modSaveFolder("/", "examplemod") == "examplemod", "mod name when savepath is only a separator");
    std::printf("%s save_dir_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
