// PRIVATE. Tests kernel32!ExitProcess teardown hook: normal ExitProcess, normal return, and re-entrancy.

#include "olp/host_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

namespace fs = std::filesystem;

std::wstring selfExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size()) {
        buf.resize(buf.size() * 2);
    }
    buf.resize(n);
    return buf;
}

const olp_host_api* openHost(const std::string& manifestPath) {
    const HMODULE host = LoadLibraryW(L"ol_private_host.dll");
    if (!host) {
        std::fprintf(stderr, "FAIL: LoadLibrary(ol_private_host.dll) failed (%lu)\n", GetLastError());
        return nullptr;
    }
    const auto getApi = reinterpret_cast<olp_host_get_api_fn>(GetProcAddress(host, "olp_host_get_api"));
    const olp_host_api* api = getApi ? getApi(OLP_HOST_API_VERSION) : nullptr;
    if (!api || api->structSize < sizeof(olp_host_api)) {
        std::fprintf(stderr, "FAIL: olp_host_get_api returned null or short struct\n");
        return nullptr;
    }
    olp_host_open_args oa{};
    oa.structSize = sizeof oa;
    oa.netPolicy = OLP_NET_LOOPBACK;
    const std::string_view pinnedManifest = OLP_PINNED_MANIFEST_DIR;
    const std::string_view pinnedBindings = OLP_PINNED_BINDINGS;
    oa.profileName = "d2r-91923-clean";
    oa.manifestPath = manifestPath.c_str();
    oa.bindingsPath = (!pinnedManifest.empty() && !pinnedBindings.empty()) ? OLP_PINNED_BINDINGS : nullptr;
    oa.imagePath = "d2r-91923-clean.exe";
    char err[512] = {};
    if (api->open(&oa, err, sizeof err) != OL_OK) {
        std::fprintf(stderr, "FAIL: api->open failed: %s\n", err);
        return nullptr;
    }
    return api;
}

struct ChildState {
    const olp_host_api* api = nullptr;
    std::atomic<int> calls{0};
};

int onExitTeardown(int exitCode, void* ctx) {
    auto* st = static_cast<ChildState*>(ctx);
    const int n = st->calls.fetch_add(1, std::memory_order_acq_rel) + 1;
    char err[512] = {};
    const int32_t rc = st->api->close(err, sizeof err);
    olp_host_stats stats{};
    stats.structSize = sizeof stats;
    st->api->stats(&stats);
    std::printf("CHILD-TEARDOWN code=%d calls=%d close=%d sites=%u/%u\n",
                exitCode, n, rc, stats.sitesRestored, stats.sitesChecked);
    std::fflush(stdout);
    return (rc == OL_OK && stats.sitesChecked == 1 && stats.sitesRestored == 1) ? 42 : 99;
}

int onExitReentrant(int exitCode, void* ctx) {
    auto* st = static_cast<ChildState*>(ctx);
    const int n = st->calls.fetch_add(1, std::memory_order_acq_rel) + 1;
    std::printf("CHILD-REENTRANT code=%d calls=%d\n", exitCode, n);
    std::fflush(stdout);
    ExitProcess(13);
}

int onExitConcurrent(int exitCode, void* ctx) {
    auto* st = static_cast<ChildState*>(ctx);
    const int n = st->calls.fetch_add(1, std::memory_order_acq_rel) + 1;
    HANDLE peerReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread peer([peerReady]() {
        SetEvent(peerReady);
        ExitProcess(99);
    });
    WaitForSingleObject(peerReady, 5000);
    CloseHandle(peerReady);
    Sleep(50);
    peer.detach();
    char err[512] = {};
    const int32_t rc = st->api->close(err, sizeof err);
    olp_host_stats stats{};
    stats.structSize = sizeof stats;
    st->api->stats(&stats);
    std::printf("CHILD-CONCURRENT code=%d calls=%d close=%d sites=%u/%u\n",
                exitCode, n, rc, stats.sitesRestored, stats.sitesChecked);
    std::fflush(stdout);
    return (rc == OL_OK && stats.sitesChecked == 1 && stats.sitesRestored == 1) ? 42 : 98;
}

int runChild(const char* mode, const std::string& manifestPath) {
    const olp_host_api* api = openHost(manifestPath);
    if (!api) return 90;
    ChildState st{api};
    char err[512] = {};

    if (std::strcmp(mode, "--child-exit-process") == 0) {
        if (api->installExitTeardown(&onExitTeardown, &st, err, sizeof err) != OL_OK) {
            std::fprintf(stderr, "FAIL: installExitTeardown: %s\n", err);
            return 91;
        }
        ExitProcess(7);
    }
    if (std::strcmp(mode, "--child-normal-return") == 0) {
        if (api->installExitTeardown(&onExitTeardown, &st, err, sizeof err) != OL_OK) {
            std::fprintf(stderr, "FAIL: installExitTeardown: %s\n", err);
            return 91;
        }
        if (api->close(err, sizeof err) != OL_OK) {
            std::fprintf(stderr, "FAIL: api->close: %s\n", err);
            return 93;
        }
        olp_host_stats stats{};
        stats.structSize = sizeof stats;
        api->stats(&stats);
        std::printf("CHILD-NORMAL calls=%d sites=%u/%u\n",
                    st.calls.load(), stats.sitesRestored, stats.sitesChecked);
        std::fflush(stdout);
        return (st.calls.load() == 0 && stats.sitesChecked == 1 && stats.sitesRestored == 1) ? 0 : 94;
    }
    if (std::strcmp(mode, "--child-reentrant") == 0) {
        if (api->installExitTeardown(&onExitReentrant, &st, err, sizeof err) != OL_OK) {
            std::fprintf(stderr, "FAIL: installExitTeardown: %s\n", err);
            return 91;
        }
        ExitProcess(5);
    }
    if (std::strcmp(mode, "--child-concurrent") == 0) {
        if (api->installExitTeardown(&onExitConcurrent, &st, err, sizeof err) != OL_OK) {
            std::fprintf(stderr, "FAIL: installExitTeardown: %s\n", err);
            return 91;
        }
        ExitProcess(7);
    }
    return 96;
}

bool spawnCase(const std::wstring& exe, const std::wstring& mode, const std::wstring& manifest,
               DWORD& outCode, std::string& outStdout) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rPipe = nullptr;
    HANDLE wPipe = nullptr;
    if (!CreatePipe(&rPipe, &wPipe, &sa, 0)) return false;
    SetHandleInformation(rPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wPipe;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\" " + mode + L" \"" + manifest + L"\"";
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
    CloseHandle(wPipe);
    if (!ok) {
        CloseHandle(rPipe);
        return false;
    }

    outStdout.clear();
    char buf[512];
    DWORD got = 0;
    while (ReadFile(rPipe, buf, sizeof buf, &got, nullptr) && got > 0) {
        outStdout.append(buf, got);
    }
    CloseHandle(rPipe);

    WaitForSingleObject(pi.hProcess, 15000);
    outCode = 0xFFFFFFFFu;
    GetExitCodeProcess(pi.hProcess, &outCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::strncmp(argv[1], "--child-", 8) == 0) {
        return runChild(argv[1], argv[2]);
    }

    const std::wstring exe = selfExePath();
    fs::path tempManifestDir;
    std::wstring manifestW;
    const std::string_view pinnedManifest = OLP_PINNED_MANIFEST_DIR;
    if (!pinnedManifest.empty()) {
        manifestW = fs::path(reinterpret_cast<const char8_t*>(OLP_PINNED_MANIFEST_DIR)).native();
    } else {
        tempManifestDir = fs::temp_directory_path() / (L"olp_exit_teardown_" + std::to_wstring(GetCurrentProcessId()));
        fs::create_directories(tempManifestDir);
        std::ofstream(tempManifestDir / L"boot.toml", std::ios::binary) << "[image]\nkey = \"d2r-91923-clean\"\n";
        manifestW = tempManifestDir.native();
    }

    int failures = 0;
    auto check = [&](const char* name, bool ok, const std::string& detail) {
        std::printf("%s %s: %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
        if (!ok) ++failures;
    };

    {
        DWORD code = 0;
        std::string out;
        const bool ran = spawnCase(exe, L"--child-exit-process", manifestW, code, out);
        const bool ok = ran && code == 42 && out.find("CHILD-TEARDOWN code=7 calls=1 close=0 sites=1/1") != std::string::npos;
        check("exit_process_teardown", ok, "rc=" + std::to_string(code) + " out=" + out);
    }
    {
        DWORD code = 0;
        std::string out;
        const bool ran = spawnCase(exe, L"--child-normal-return", manifestW, code, out);
        const bool ok = ran && code == 0 &&
                        out.find("CHILD-NORMAL calls=0 sites=1/1") != std::string::npos &&
                        out.find("CHILD-TEARDOWN") == std::string::npos;
        check("normal_return_no_double_run", ok, "rc=" + std::to_string(code) + " out=" + out);
    }
    {
        DWORD code = 0;
        std::string out;
        const bool ran = spawnCase(exe, L"--child-reentrant", manifestW, code, out);
        const bool ok = ran && code == 13 &&
                        out.find("CHILD-REENTRANT code=5 calls=1") != std::string::npos &&
                        out.find("calls=2") == std::string::npos;
        check("reentrant_exit_process_single_run", ok, "rc=" + std::to_string(code) + " out=" + out);
    }
    {
        DWORD code = 0;
        std::string out;
        const bool ran = spawnCase(exe, L"--child-concurrent", manifestW, code, out);
        const bool ok = ran && code == 42 &&
                        out.find("CHILD-CONCURRENT code=7 calls=1 close=0 sites=1/1") != std::string::npos;
        check("concurrent_exit_process_propagates_code", ok, "rc=" + std::to_string(code) + " out=" + out);
    }

    if (!tempManifestDir.empty()) {
        std::error_code ec;
        fs::remove_all(tempManifestDir, ec);
    }
    return failures ? 1 : 0;
}
