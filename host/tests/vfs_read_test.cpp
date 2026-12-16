// PRIVATE. Wine check of vfsRead over fake game file functions bound through a parsed PV-BIND table.

#include "game_symbols.hpp"
#include "vfs_read.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::map<std::string, std::string> g_files = {
    {"data/global/excel/states.txt", "state\tid\r\n"},
    {"data/empty.txt", ""},
    {"data/short.txt", "truncated"},
};
int g_opened = 0, g_closed = 0;
std::string g_lastPath;

void* fakeOpen(const char* path) {
    g_lastPath = path;
    const auto it = g_files.find(path);
    if (it == g_files.end()) return nullptr;
    ++g_opened;
    return &*it;
}
using File = std::map<std::string, std::string>::value_type;
uint64_t fakeSize(void* file) { return static_cast<File*>(file)->second.size(); }
bool fakeRead(void* file, void* buffer, size_t size, size_t* read) {
    const File& f = *static_cast<File*>(file);
    *read = f.first == "data/short.txt" ? size - 1 : size;
    std::memcpy(buffer, f.second.data(), *read);
    return true;
}
void fakeClose(void*) { ++g_closed; }

// The table binds each name to the rva of a fake in this exe, so the real by-name resolution runs.
std::string tableFor(bool withClose) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    char head[256];
    std::snprintf(head, sizeof head,
                  "schema = \"olp-bindings/1\"\n[image]\nkey = \"vfs-test\"\ntime_date_stamp = 0x1\n"
                  "size_of_image = 0x%x\nimage_base = 0x140000000\n",
                  static_cast<unsigned>(nt->OptionalHeader.SizeOfImage));
    std::string text = head;
    const auto add = [&](const char* name, auto* fn) {
        char entry[256];
        std::snprintf(entry, sizeof entry,
                      "[[binding]]\nname = \"%s\"\nkind = \"fn\"\nrva = 0x%llx\ngroups = [\"ui\"]\nevidence = \"test\"\n",
                      name, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(fn) - base));
        text += entry;
    };
    add("game.fn.file_open", &fakeOpen);
    add("game.fn.file_size", &fakeSize);
    add("game.fn.file_read", &fakeRead);
    if (withClose) add("game.fn.file_close", &fakeClose);
    return text;
}

olp_bindings_t* parse(const std::string& text) {
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(text.data(), text.size(), err, sizeof err);
    if (!table) std::printf("FAIL table: %s\n", err);
    return table;
}

}  // namespace

namespace olp::host {
void refreshModSettings() noexcept {}
const char* activeSaveDirectory() noexcept { return nullptr; }
}  // namespace olp::host

int main() {
    using namespace olp::host;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    olp_bindings_t* partial = parse(tableFor(false));
    olp_bindings_t* table = parse(tableFor(true));
    if (!partial || !table) return 2;

    bindGameSymbols(partial, base);
    const char* missing = bindVfs();
    check(missing && std::strcmp(missing, "game.fn.file_close") == 0 && !vfsReadService(),
          "a table without one file function names it and offers no service");

    bindGameSymbols(table, base);
    check(!bindVfs() && vfsReadService(), "the four file functions bind and the service is offered");
    const ol_vfs_read_fn read = vfsReadService();
    char buf[64] = {};
    size_t n = 99;
    const char* path = "data/global/excel/states.txt";
    check(read(path, buf, sizeof buf, &n, nullptr) == OL_ERR_UNAVAILABLE && n == 0 && g_opened == 0,
          "before the game runs a read is unavailable and touches no game function");

    vfsGameRunning();
    check(read(path, nullptr, 0, &n, nullptr) == OL_ERR_BUFFER_TOO_SMALL && n == 10, "a size query reports the size");
    check(g_lastPath == path, "the virtual path reaches the game unchanged");
    n = 99;
    check(read(path, buf, 9, &n, nullptr) == OL_ERR_BUFFER_TOO_SMALL && n == 10 && buf[0] == '\0',
          "a short buffer reports the size and is left untouched");
    check(read(path, buf, 10, &n, nullptr) == OL_OK && n == 10 && std::memcmp(buf, "state\tid\r\n", 10) == 0,
          "an exact buffer receives the whole file");
    check(read("data/missing.txt", buf, sizeof buf, &n, nullptr) == OL_ERR_NOT_FOUND && n == 0, "a missing file is not found");
    check(read("data/empty.txt", nullptr, 0, &n, nullptr) == OL_OK && n == 0, "an empty file reads as zero bytes");
    check(read("data/short.txt", buf, sizeof buf, &n, nullptr) == OL_ERR_INTERNAL && n == 0, "a short game read is an error");
    check(g_opened == g_closed, "every opened file is closed");

    const int opened = g_opened;
    const std::string tooLong = "data/" + std::string(0x30c, 'a');
    bool refused = true;
    for (const char* bad : {"", "/data/a.txt", "\\data\\a.txt", "C:/a.txt", "data:data/a.txt", "data/../a.txt",
                            "./C/a.txt", "data//a.txt", "data/", tooLong.c_str()})
        refused = refused && read(bad, buf, sizeof buf, &n, nullptr) == OL_ERR_INVALID_ARG;
    check(refused && g_opened == opened, "disk, dotted, empty-segment and oversized paths never reach the game");
    check(read(nullptr, buf, sizeof buf, &n, nullptr) == OL_ERR_INVALID_ARG &&
              read(path, nullptr, 1, &n, nullptr) == OL_ERR_INVALID_ARG &&
              read(path, buf, sizeof buf, nullptr, nullptr) == OL_ERR_INVALID_ARG,
          "null arguments are invalid");

    unbindVfs();
    check(!vfsReadService() && read(path, buf, sizeof buf, &n, nullptr) == OL_ERR_UNAVAILABLE,
          "after unbind the service is gone and a held pointer is unavailable");
    unbindGameSymbols();
    olp_bindings_free(partial);
    olp_bindings_free(table);

    std::printf("%s vfs read (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
