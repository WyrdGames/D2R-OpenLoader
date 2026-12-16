// Host open and compat olp_set_bindings refuse tampered d2r-91923-clean inputs alone; one child per case.

#include "olp/compat_api.h"
#include "olp/host_api.h"
#include "pinned_integrity.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#ifndef OLP_PINNED_MANIFEST_DIR
#define OLP_PINNED_MANIFEST_DIR ""
#endif
#ifndef OLP_PINNED_BINDINGS
#define OLP_PINNED_BINDINGS ""
#endif

extern "C" const olp_host_api* olp_host_get_api(uint32_t version);

namespace {

namespace fs = std::filesystem;

constexpr int kOpened = 0, kRefusedIntegrity = 1, kRefusedOther = 2;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}

void writeFile(const fs::path& p, const std::string& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

int classify(bool ok, const char* err) {
    if (ok) return kOpened;
    std::fprintf(stderr, "child error: %s\n", err);
    return std::strstr(err, "[OLP-INTEGRITY]") ? kRefusedIntegrity : kRefusedOther;
}

int childHostOpen(const char* profile, const char* manifest, const char* bindings) {
    const olp_host_api* api = olp_host_get_api(OLP_HOST_API_VERSION);
    olp_host_open_args a{};
    a.structSize = sizeof a;
    a.profileName = profile;
    a.manifestPath = manifest;
    a.bindingsPath = bindings;
    a.imagePath = "C:\\image.exe";
    char err[512] = {};
    const bool ok = api && api->open(&a, err, sizeof err) == OL_OK;
    return classify(ok, err);
}

// imageKey "" = none; viaBytes hands the table over as host-read bytes instead of a path.
int childCompatBind(const std::string& bindings, const std::string& imageKey, bool viaBytes) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const HMODULE compat = LoadLibraryW((fs::path(self).parent_path() / L"OpenLoaderCompatCore.dll").c_str());
    const auto setBindings =
        compat ? reinterpret_cast<olp_set_bindings_fn>(GetProcAddress(compat, "olp_set_bindings")) : nullptr;
    if (!setBindings) return classify(false, "cannot load OpenLoaderCompatCore.dll");
    const std::string bytes = bindings.empty() ? std::string() : readFile(fs::path(std::u8string(bindings.begin(), bindings.end())));
    olp_bind_request req{};
    req.structSize = sizeof req;
    req.tablePath = viaBytes ? nullptr : bindings.c_str();
    req.tableBytes = viaBytes && !bindings.empty() ? bytes.data() : nullptr;
    req.tableByteLength = viaBytes && !bindings.empty() ? bytes.size() : 0;
    req.imageKey = imageKey.empty() ? nullptr : imageKey.c_str();
    req.imageBase = 0x140000000;
    olp_compat_report report{};
    report.structSize = sizeof report;
    char err[640] = {};
    return classify(setBindings(&req, &report, err, sizeof err) == OLP_COMPAT_OK, err);
}

int runChild(const std::vector<std::wstring>& args) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --child";
    for (const std::wstring& a : args) cmd += L" \"" + a + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 0xFFFFFFFF;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

struct Inputs {
    fs::path manifests;
    fs::path bindings;
};

Inputs copyInputs(const fs::path& srcManifests, const fs::path& srcBindings, const fs::path& dir) {
    Inputs in{dir / "owner-manifests", dir / "d2r-91923-clean.toml"};
    fs::remove_all(dir);
    fs::create_directories(in.manifests);
    for (const auto& de : fs::directory_iterator(srcManifests))
        writeFile(in.manifests / de.path().filename(), readFile(de.path()));  // Wine 9 lacks CopyFile2
    writeFile(in.bindings, readFile(srcBindings));
    return in;
}

void flip(const fs::path& file, const std::string& needle, size_t offset) {
    std::string bytes = readFile(file);
    const size_t at = bytes.find(needle);
    if (at == std::string::npos) {
        check(false, "test setup: '" + needle + "' not in " + file.filename().string());
        return;
    }
    bytes[at + offset] = static_cast<char>(bytes[at + offset] ^ 0x01);
    writeFile(file, bytes);
}

void writeFakegameManifest(const fs::path& dir) {
    fs::create_directories(dir);
    std::string text = "[image]\nkey = \"fakegame-phase0-x64\"\n";
    for (const char* site : {"site_frame", "site_ui", "site_create", "site_destroy"})
        text += std::string("\n[[entry]]\nname = \"") + site + "\"\nkind = \"function\"\nrva = 0x1000\nlength = 16\n"
                "sha256 = \"0000000000000000000000000000000000000000000000000000000000000000\"\n";
    writeFile(dir / "boot.toml", text);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc >= 3 && std::wcscmp(argv[1], L"--child") == 0) {
        std::vector<std::string> a;
        for (int i = 2; i < argc; ++i) a.push_back(utf8(fs::path(argv[i])));
        if (a[0] == "host" && a.size() == 4) return childHostOpen(a[1].c_str(), a[2].c_str(), a[3].c_str());
        if (a[0] == "compat" && a.size() == 4) return childCompatBind(a[1], a[2] == "-" ? "" : a[2], a[3] == "bytes");
        return 99;
    }
    const fs::path base = fs::temp_directory_path() / ("olp-host-integrity-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(base);
    auto host = [&](const wchar_t* profile, const Inputs& in, bool withBindings = true) {
        return runChild({L"host", profile, in.manifests.wstring(), withBindings ? in.bindings.wstring() : L""});
    };

    const bool hasBuiltinPins = olp::integrity::findBuiltinPins("d2r-91923-clean") != nullptr;
    if (hasBuiltinPins) {
        const std::string_view pinnedManifestDir = OLP_PINNED_MANIFEST_DIR;
        const std::string_view pinnedBindings = OLP_PINNED_BINDINGS;
        fs::path srcManifests;
        fs::path srcBindings;
        if (!pinnedManifestDir.empty()) {
            srcManifests = fs::path(reinterpret_cast<const char8_t*>(OLP_PINNED_MANIFEST_DIR));
        } else if (argc >= 2) {
            srcManifests = fs::path(argv[1]) / "owner-manifests" / "d2r-91923-clean";
        }
        if (!pinnedBindings.empty()) {
            srcBindings = fs::path(reinterpret_cast<const char8_t*>(OLP_PINNED_BINDINGS));
        } else if (argc >= 2) {
            srcBindings = fs::path(argv[1]) / "bindings" / "d2r-91923-clean.toml";
        }
        std::error_code checkEc;
        if (fs::is_directory(srcManifests, checkEc) && fs::is_regular_file(srcBindings, checkEc)) {
            const Inputs good = copyInputs(srcManifests, srcBindings, base / "good");
            check(host(L"d2r-91923-clean", good) == kOpened, "host open accepts the untouched pinned d2r-91923-clean inputs");

            Inputs bad = copyInputs(srcManifests, srcBindings, base / "manifest-comment");
            flip(bad.manifests / "boot.toml", "# ", 3);
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity, "host open refuses a 1-byte comment flip in an owner manifest");

            bad = copyInputs(srcManifests, srcBindings, base / "manifest-key");
            flip(bad.manifests / "automap.toml", "key = \"d2r-91923-clean\"", 15);
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity, "host open refuses a changed [image] key in a non-last manifest");

            bad = copyInputs(srcManifests, srcBindings, base / "manifest-extra");
            writeFile(bad.manifests / "zz_extra.toml", readFile(bad.manifests / "automap.toml"));
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity, "host open refuses an extra owner manifest file");

            bad = copyInputs(srcManifests, srcBindings, base / "manifest-missing");
            fs::remove(bad.manifests / "world.toml");
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity, "host open refuses a missing owner manifest file");

            // 0x69a774a9 -> 0x79a774a9: still a well-formed table, so only the pin can catch it.
            bad = copyInputs(srcManifests, srcBindings, base / "bindings-value");
            flip(bad.bindings, "value = 0x", 10);
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity, "host open refuses a 1-byte value flip in the binding table");
            auto compat = [&](const fs::path& table, const wchar_t* key, const wchar_t* mode) {
                return runChild({L"compat", table.empty() ? L"" : table.wstring(), key, mode});
            };
            check(compat(bad.bindings, L"-", L"path") == kRefusedIntegrity,
                  "compat olp_set_bindings refuses the same well-formed tampered table before applying it");
            check(compat(bad.bindings, L"d2r-91923-clean", L"bytes") == kRefusedIntegrity,
                  "compat refuses the tampered table handed over as bytes for the pinned profile");

            // A table that declares another image key is still checked: the pin follows the host profile, not the file.
            bad = copyInputs(srcManifests, srcBindings, base / "bindings-swapped-key");
            flip(bad.bindings, "key = \"d2r-91923-clean\"", 15);
            check(compat(bad.bindings, L"d2r-91923-clean", L"path") == kRefusedIntegrity,
                  "compat refuses a swapped table with an unpinned key for the pinned profile (path)");
            check(compat(bad.bindings, L"d2r-91923-clean", L"bytes") == kRefusedIntegrity,
                  "compat refuses a swapped table with an unpinned key for the pinned profile (bytes)");
            check(compat({}, L"d2r-91923-clean", L"bytes") == kRefusedIntegrity,
                  "compat refuses the pinned profile without a table");

            bad = copyInputs(srcManifests, srcBindings, base / "bindings-comment");
            flip(bad.bindings, "# ", 3);
            check(host(L"d2r-91923-clean", bad) == kRefusedIntegrity,
                  "host open refuses a 1-byte comment flip in the binding table");

            check(host(L"d2r-91923-clean", good, false) == kRefusedIntegrity,
                  "host open refuses the pinned profile without its table");
        } else {
            check(false, "pinned build requires OLP_PINNED_MANIFEST_DIR and OLP_PINNED_BINDINGS on disk");
        }
    } else {
        std::printf("SKIP pinned d2r-91923-clean tamper checks (unpinned build)\n");
        const Inputs syn{base / "syn-d2r" / "manifest", {}};
        fs::create_directories(syn.manifests);
        writeFile(syn.manifests / "boot.toml", "[image]\nkey = \"d2r-91923-clean\"\n");
        check(host(L"d2r-91923-clean", syn, false) == kOpened, "unpinned build opens d2r-91923-clean with synthetic manifest");
        writeFile(syn.manifests / "boot.toml", "[image]\nkey = \"wrong-key\"\n");
        check(host(L"d2r-91923-clean", syn, false) == kRefusedOther, "host open refuses mismatched manifest image key");
    }

    const Inputs fake{base / "fakegame" / "manifest", {}};
    writeFakegameManifest(fake.manifests);
    check(host(L"fakegame-smoke", fake, false) == kOpened, "an unpinned synthetic profile still opens");

    std::error_code ec;
    fs::remove_all(base, ec);
    std::printf("%s host_integrity_test (%d failures)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
