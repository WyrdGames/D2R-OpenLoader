/* SPDX-License-Identifier: LGPL-3.0-or-later */
// End-to-end first run (E2E-*): the real launcher and release scripts against a synthetic install in a Unicode path.
#include "pe_fixture.h"
#include "test_harness.h"
#include "ol_mapper/image_guard.h"
#include "ol_mapper/mapper.h"
#include "ol_mapper/pe_validate.h"
#include "ol_mapper/sha256.h"
#include "ol_mapper/utf8_path.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

using namespace ol::mapper;
namespace fs = std::filesystem;

namespace {

constexpr wchar_t kUnicodeName[] = L"Diablo II Resurrected (テスト) café";
constexpr char    kBuildKey[] = "abcdef0123456789abcdef0123456789";
constexpr DWORD   kChildTimeoutMs = 120000;

std::string readBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + pathToUtf8(p));
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeBytes(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out.flush()) throw std::runtime_error("cannot write " + pathToUtf8(p));
}

// Wine 9 lacks CopyFile2, which std::filesystem::copy_file needs.
void copyFile(const fs::path& from, const fs::path& to) {
    if (!CopyFileW(from.c_str(), to.c_str(), TRUE))
        throw std::runtime_error("cannot copy " + pathToUtf8(from) + " (error " + std::to_string(GetLastError()) + ")");
}

std::string hashFile(const fs::path& p) {
    const std::string bytes = readBytes(p);
    return sha256Hex(bytes.data(), bytes.size());
}

using Snapshot = std::map<std::string, std::string>;

// Every entry of the game folder except OpenLoader's own; folders count, so a stray empty one is seen.
Snapshot snapshotOutsideOpenLoader(const fs::path& gameDir) {
    Snapshot s;
    for (fs::recursive_directory_iterator it(gameDir), end; it != end; ++it) {
        if (it.depth() == 0 && it->path().filename() == L"OpenLoader") {
            it.disable_recursion_pending();
            continue;
        }
        const std::string rel = pathToUtf8(it->path().lexically_relative(gameDir));
        s[rel] = it->is_directory() ? std::string("<dir>") : hashFile(it->path());
    }
    return s;
}

std::string crlf(const std::string& text) {
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (char c : text) {
        if (c == '\r') continue;
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

struct Handle {
    HANDLE h{nullptr};
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    void close() {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = nullptr;
    }
};

struct RunResult {
    DWORD       code{0};
    bool        timedOut{false};
    std::string output;  // stdout and stderr, interleaved
};

// Runs a command with stdin at end-of-file, inside a job so a hung child tree cannot outlive the test.
RunResult run(std::wstring commandLine, const fs::path& cwd) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle readEnd, writeEnd, nul, job, process, thread;
    if (!CreatePipe(&readEnd.h, &writeEnd.h, &inherit, 0) || !SetHandleInformation(readEnd.h, HANDLE_FLAG_INHERIT, 0))
        throw std::runtime_error("CreatePipe failed");
    nul.h = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    if (nul.h == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open NUL");
    job.h = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        throw std::runtime_error("cannot create a job object");

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul.h;
    si.hStdOutput = writeEnd.h;
    si.hStdError = writeEnd.h;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        nullptr, cwd.c_str(), &si, &pi))
        throw std::runtime_error("CreateProcessW failed (error " + std::to_string(GetLastError()) + ")");
    process.h = pi.hProcess;
    thread.h = pi.hThread;
    if (!AssignProcessToJobObject(job.h, process.h)) {
        TerminateProcess(process.h, 1);
        throw std::runtime_error("AssignProcessToJobObject failed");
    }
    ResumeThread(thread.h);
    writeEnd.close();

    RunResult r;
    std::thread reader([&r, pipe = readEnd.h] {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(pipe, buf, sizeof(buf), &n, nullptr) && n != 0) r.output.append(buf, n);
    });
    r.timedOut = WaitForSingleObject(process.h, kChildTimeoutMs) != WAIT_OBJECT_0;
    if (!r.timedOut) GetExitCodeProcess(process.h, &r.code);
    // Ends any straggler holding the pipe, so the reader sees end-of-file.
    TerminateJobObject(job.h, 1);
    reader.join();
    return r;
}

std::wstring quoted(const fs::path& p) { return L"\"" + p.native() + L"\""; }

// The script path stays relative and space-free: cmd /c drops the quotes off a quoted script path.
RunResult runScript(const std::wstring& relativeScript, const std::wstring& args, const fs::path& cwd) {
    wchar_t system[MAX_PATH]{};
    if (!GetSystemDirectoryW(system, MAX_PATH)) throw std::runtime_error("GetSystemDirectoryW failed");
    return run(quoted(fs::path(system) / L"cmd.exe") + L" /d /c " + relativeScript + L" " + args, cwd);
}

#define E2E_EXIT(result, expected) expectExit((result), (expected), __LINE__)
#define E2E_HAS(result, needle) expectText((result).output, (needle), __LINE__)

void expectExit(const RunResult& r, int expected, int line) {
    ++mt::g_run;
    if (!r.timedOut && r.code == static_cast<DWORD>(expected)) return;
    ++mt::g_fail;
    std::fprintf(stderr, "  FAIL line %d: expected exit %d, got %lu%s\n--- output ---\n%s\n--- end ---\n", line,
                 expected, r.code, r.timedOut ? " (timed out)" : "", r.output.c_str());
}

void expectText(const std::string& text, const std::string& needle, int line) {
    ++mt::g_run;
    if (text.find(needle) != std::string::npos) return;
    ++mt::g_fail;
    std::fprintf(stderr, "  FAIL line %d: \"%s\" not found in\n--- text ---\n%s\n--- end ---\n", line, needle.c_str(),
                 text.c_str());
}

void verifyAutoGeneratedManifest(const fs::path& manifestDir,
                                 const ParsedImage& img,
                                 const std::string& expectedSha,
                                 int line) {
    const fs::path imageToml = manifestDir / "image.toml";
    MT_CHECK(fs::is_regular_file(imageToml));
    if (!fs::is_regular_file(imageToml)) return;

    const std::string raw = readBytes(imageToml);
    const std::string expectedKey = deriveLocalImageKey(img);
    MT_CHECK(expectedKey.rfind("local-", 0) == 0);
    MT_CHECK(raw.rfind(std::string(kAutoGeneratedManifestMarker), 0) == 0);
    expectText(raw, "schema_version = 2", line);
    expectText(raw, "key = \"" + expectedKey + "\"", line);
    expectText(raw, "sha256 = \"" + expectedSha + "\"", line);
    expectText(raw, "time_date_stamp = " + std::to_string(img.coff.TimeDateStamp), line);
    expectText(raw, "size_of_image = " + std::to_string(img.opt.SizeOfImage), line);
    MT_CHECK(raw.find("[[entry]]") == std::string::npos);

    std::string parseErr;
    const ManifestData md = parseManifest(pathToUtf8(manifestDir), parseErr);
    MT_CHECK(parseErr.empty());
    MT_CHECK(md.autoGenerated);
    MT_CHECK_EQ(md.entryCount, static_cast<size_t>(0));
    MT_CHECK_EQ(md.imageKey, expectedKey);
    MT_CHECK_EQ(md.sha256, expectedSha);
    MT_CHECK(md.hasTimeDateStamp);
    MT_CHECK_EQ(md.timeDateStamp, img.coff.TimeDateStamp);
    MT_CHECK(md.hasSizeOfImage);
    MT_CHECK_EQ(md.sizeOfImage, img.opt.SizeOfImage);

    std::error_code ec;
    size_t tempFiles = 0;
    for (fs::directory_iterator it(manifestDir, ec), end; !ec && it != end; it.increment(ec)) {
        if (pathToUtf8(it->path().filename()).find(".tmp.") != std::string::npos) ++tempFiles;
    }
    MT_CHECK(!ec);
    MT_CHECK_EQ(tempFiles, static_cast<size_t>(0));
}

struct Workspace {
    fs::path root;

    Workspace() {
        const fs::path temp = fs::temp_directory_path();
        wchar_t longName[32768]{};
        const DWORD n = GetLongPathNameW(temp.c_str(), longName, 32768);
        root = (n != 0 && n < 32768 ? fs::path(longName) : temp) /
               (L"ol_e2e " + std::to_wstring(GetCurrentProcessId()) + L" " + kUnicodeName);
        fs::remove_all(root);
        fs::create_directories(root);
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(root, ec);
        if (ec) std::fprintf(stderr, "  WARNING: temp workspace not fully removed: %s\n", ec.message().c_str());
    }
};

struct Inputs {
    fs::path launcher;
    fs::path releaseDir;
};

// Lays out the runtime package as the packager does; binaries the dry run never loads are placeholders.
void stageRelease(const Inputs& in, const fs::path& to, const std::string& versionTag) {
    fs::create_directories(to / "plugins");
    copyFile(in.launcher, to / "ol_mapper_launch.exe");
    copyFile(in.launcher.parent_path() / "ol_tls_host.dll", to / "ol_tls_host.dll");
    for (const char* name : {"OpenLoaderCore.dll", "openloader-dump.exe", "plugins/openloader-lua.dll"})
        writeBytes(to / name, "MZ placeholder " + std::string(name) + " " + versionTag);
    for (const char* name : {"install_openloader.bat", "launch_openloader.bat", "uninstall_openloader.bat"})
        writeBytes(to / name, crlf(readBytes(in.releaseDir / "scripts" / name)));
    writeBytes(to / "README.md", readBytes(in.releaseDir / "README.md") + "\nstaged " + versionTag + "\n");
    writeBytes(to / "OpenLoader.toml.example",
               readBytes(in.releaseDir / "sample" / "OpenLoader.toml") + "\n# staged " + versionTag + "\n");
}

void writeCascData(const fs::path& gameDir) {
    writeBytes(gameDir / ".build.info", std::string("Branch!STRING:0|Active!DEC:1|Build Key!HEX:16|Version!STRING:0\n") +
                                            "us|1|" + kBuildKey + "|1.0.0.12345\n");
}

struct Install {
    fs::path gameDir;
    fs::path loaderDir;
    std::vector<fs::path> retailFiles;
    Snapshot retail;
};

// E2E-01: a retail install with D2RLoader and one mod beside it.
Install e2e01_mock_retail_baseline(const Workspace& ws) {
    Install s;
    s.gameDir = ws.root / kUnicodeName;
    s.loaderDir = s.gameDir / "OpenLoader";

    const std::vector<uint8_t> exe = mt::minimalPe64().build();
    writeBytes(s.gameDir / "D2R.exe", std::string(exe.begin(), exe.end()));
    writeCascData(s.gameDir);
    writeBytes(s.gameDir / "Data" / "dummy.casc", "casc payload");
    writeBytes(s.gameDir / "Data" / "data" / "data.000", "casc data");
    writeBytes(s.gameDir / "Data" / "indices" / "0000000001.idx", "casc index");
    writeBytes(s.gameDir / "Data" / "config" / "ab" / "cd" / kBuildKey, "build-name = 1.0.0.12345\n");
    writeBytes(s.gameDir / "D2RLoader.exe", "MZ dummy switcher");
    writeBytes(s.gameDir / "d2rloader" / "config" / "d2rloader.toml", "[d2rloader.advanced]\nentity_pool_mb = 140\n");
    writeBytes(s.gameDir / "mods" / "SampleMod" / "SampleMod.mpq" / "data" / "placeholder.txt", "placeholder");

    for (const char* rel : {"D2R.exe", "Data/dummy.casc", ".build.info", "D2RLoader.exe",
                            "d2rloader/config/d2rloader.toml"})
        s.retailFiles.push_back(s.gameDir / fs::path(rel).make_preferred());
    s.retail = snapshotOutsideOpenLoader(s.gameDir);
    for (const fs::path& f : s.retailFiles)
        MT_CHECK(s.retail.count(pathToUtf8(f.lexically_relative(s.gameDir))) == 1);
    return s;
}

void checkRetailUntouched(const Install& s) {
    MT_CHECK(snapshotOutsideOpenLoader(s.gameDir) == s.retail);
    for (const fs::path& f : s.retailFiles) MT_CHECK(fs::is_regular_file(f));
}

// E2E-02: the installer writes only OpenLoader\ and seeds the config from the example.
void e2e02_clean_install(const Inputs& in, const Workspace& ws, const Install& s) {
    const fs::path release = ws.root / L"Release v1 (new) café";
    stageRelease(in, release, "v1");
    const RunResult r = runScript(L".\\install_openloader.bat", quoted(s.gameDir) + L" --no-pause", release);
    E2E_EXIT(r, 0);
    E2E_HAS(r, "[install] Created OpenLoader.toml from OpenLoader.toml.example");
    E2E_HAS(r, "Found d2rloader\\config\\d2rloader.toml: OpenLoader reads its settings and never writes it.");
    E2E_HAS(r, "D2RLoader is not modified.");

    MT_CHECK(fs::is_regular_file(s.loaderDir / "ol_mapper_launch.exe"));
    MT_CHECK(fs::is_regular_file(s.loaderDir / "plugins" / "openloader-lua.dll"));
    MT_CHECK_EQ(hashFile(s.loaderDir / "ol_mapper_launch.exe"), hashFile(in.launcher));
    MT_CHECK_EQ(hashFile(s.loaderDir / "OpenLoader.toml"), hashFile(release / "OpenLoader.toml.example"));
    checkRetailUntouched(s);
}

// E2E-03: each first-run mistake ends with its exit code and a message naming what was checked.
void e2e03_first_run_preflight(const Workspace& ws, const Install& s) {
    const fs::path launcher = s.loaderDir / "ol_mapper_launch.exe";
    const fs::path image = s.gameDir / "D2R.exe";
    const std::wstring base = quoted(launcher) + L" --no-dialogs --dry-run";
    const std::wstring game = L" --image " + quoted(image) + L" --game-dir " + quoted(s.gameDir);

    const fs::path noData = ws.root / L"No Data (テスト) café";
    fs::create_directories(noData);
    copyFile(image, noData / "D2R.exe");
    writeCascData(noData);
    RunResult r = run(base + L" --image " + quoted(noData / "D2R.exe") + L" --game-dir " + quoted(noData), ws.root);
    E2E_EXIT(r, kExitGameData);
    E2E_HAS(r, "The game folder is not a usable retail install.");
    E2E_HAS(r, "Game folder: " + pathToUtf8(noData));
    E2E_HAS(r, "no CASC storage: " + pathToUtf8(noData / "Data" / "data") + " is missing");

    const fs::path noImage = s.gameDir / L"Missing (café)" / "D2R.exe";
    r = run(base + L" --image " + quoted(noImage) + L" --game-dir " + quoted(s.gameDir), ws.root);
    E2E_EXIT(r, kExitUsage);
    E2E_HAS(r, "OpenLoader cannot use the game executable given with --image.");
    E2E_HAS(r, "Image: " + pathToUtf8(noImage));

    const fs::path noConfig = ws.root / L"missing café.toml";
    r = run(base + game + L" --config " + quoted(noConfig), ws.root);
    E2E_EXIT(r, kExitUsage);
    E2E_HAS(r, "Config: " + pathToUtf8(noConfig));
    E2E_HAS(r, "OpenLoader.toml.example");

    r = run(base + game + L" -mod ../evil", ws.root);
    E2E_EXIT(r, kExitUsage);
    E2E_HAS(r, "Mod: ../evil");
    E2E_HAS(r, "the mod name contains '..'");

    r = run(base + game + L" -mod NoSuchMod", ws.root);
    E2E_EXIT(r, kExitUsage);
    E2E_HAS(r, "Mod: " + pathToUtf8(s.gameDir / "mods" / "NoSuchMod"));
    E2E_HAS(r, "there is no folder named 'NoSuchMod'");

    const fs::path usageLog = ws.root / L"logs (テスト)" / L"usage error café.log";
    MT_CHECK(!fs::exists(usageLog));
    r = run(quoted(launcher) + L" --no-dialogs --log " + quoted(usageLog) + L" --unknown-flag", ws.root);
    E2E_EXIT(r, kExitUsage);
    MT_CHECK(fs::is_regular_file(usageLog));
    if (fs::is_regular_file(usageLog)) {
        const std::string usageText = readBytes(usageLog);
        MT_CHECK(!usageText.empty());
        expectText(usageText, "unrecognised argument", __LINE__);
        expectText(usageText, "--unknown-flag", __LINE__);
    }
    checkRetailUntouched(s);

    const std::string exe = readBytes(image);
    ParsedImage img;
    MT_CHECK(validatePe64(reinterpret_cast<const uint8_t*>(exe.data()), exe.size(), img).ok);
    const std::string expectedSha = sha256Hex(exe.data(), exe.size());
    const std::string expectedKey = deriveLocalImageKey(img);
    const std::string bucket = manifestCacheBucket(pathToUtf8(image));
    const fs::path autoManifestDir = s.loaderDir / "cache" / "manifest" / pathFromUtf8(bucket);
    const fs::path autoManifestFile = autoManifestDir / "image.toml";
    MT_CHECK(!fs::exists(autoManifestFile));
    MT_CHECK(!fs::exists(s.gameDir / "manifest"));

    const fs::path autoLog1 = ws.root / L"logs (テスト)" / L"first run auto café.log";
    r = run(base + game + L" --log " + quoted(autoLog1), ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(!fs::exists(s.gameDir / "manifest"));
    verifyAutoGeneratedManifest(autoManifestDir, img, expectedSha, __LINE__);
    MT_CHECK(fs::is_regular_file(autoLog1));
    if (fs::is_regular_file(autoLog1)) {
        const std::string text = readBytes(autoLog1);
        expectText(text, pathToUtf8(autoManifestDir), __LINE__);
        expectText(text, expectedKey, __LINE__);
        expectText(text, expectedSha, __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }
    checkRetailUntouched(s);

    std::string generatedHash;
    bool pinnedTimeOk = false;
    fs::file_time_type pinnedTime{};
    if (fs::is_regular_file(autoManifestFile)) {
        generatedHash = hashFile(autoManifestFile);
        std::error_code timeEc;
        const auto backdated = fs::last_write_time(autoManifestFile, timeEc) - std::chrono::seconds(60);
        if (!timeEc) {
            fs::last_write_time(autoManifestFile, backdated, timeEc);
            if (!timeEc) {
                pinnedTime = fs::last_write_time(autoManifestFile, timeEc);
                pinnedTimeOk = !timeEc;
            }
        }
    }

    const fs::path autoLog2 = ws.root / L"logs (テスト)" / L"second run reuse café.log";
    r = run(base + game + L" --log " + quoted(autoLog2), ws.root);
    E2E_EXIT(r, kExitOk);
    if (!generatedHash.empty() && fs::is_regular_file(autoManifestFile)) {
        MT_CHECK_EQ(hashFile(autoManifestFile), generatedHash);
    }
    if (pinnedTimeOk) {
        std::error_code afterEc;
        const auto afterTime = fs::last_write_time(autoManifestFile, afterEc);
        MT_CHECK(!afterEc && afterTime == pinnedTime);
    }
    MT_CHECK(fs::is_regular_file(autoLog2));
    if (fs::is_regular_file(autoLog2)) {
        const std::string text = readBytes(autoLog2);
        expectText(text, expectedKey, __LINE__);
        expectText(text, expectedSha, __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }
    checkRetailUntouched(s);

    r = runScript(L".\\OpenLoader\\launch_openloader.bat", L"--no-dialogs --dry-run -mod SampleMod", s.gameDir);
    E2E_EXIT(r, kExitOk);
    E2E_HAS(r, expectedSha);
    E2E_HAS(r, "dry-run: validation passed");
    if (pinnedTimeOk) {
        std::error_code afterEc;
        const auto afterTime = fs::last_write_time(autoManifestFile, afterEc);
        MT_CHECK(!afterEc && afterTime == pinnedTime);
    }
    checkRetailUntouched(s);

    const fs::path missingManifest = ws.root / L"missing manifest café.toml";
    r = run(base + game + L" --manifest " + quoted(missingManifest), ws.root);
    E2E_EXIT(r, kExitManifestParse);
    E2E_HAS(r, pathToUtf8(missingManifest));
    MT_CHECK(!fs::exists(missingManifest));

    const std::string wrongSha = expectedSha.substr(0, 63) + (expectedSha.back() == '0' ? "1" : "0");
    const fs::path badManifest = ws.root / L"mismatched manifest café.toml";
    const std::string badManifestText =
        "schema_version = 2\n[image]\nkey = \"e2e-mismatch\"\nsha256 = \"" + wrongSha + "\"\n";
    writeBytes(badManifest, badManifestText);
    r = run(base + game + L" --manifest " + quoted(badManifest), ws.root);
    E2E_EXIT(r, kExitHashMismatch);
    MT_CHECK_EQ(readBytes(badManifest), badManifestText);
    checkRetailUntouched(s);

    const fs::path manifest = ws.root / L"manifest café (テスト).toml";
    writeBytes(manifest, "schema_version = 2\n[image]\nkey = \"e2e-fixture\"\nsha256 = \"" + expectedSha + "\"\n");
    const fs::path log = ws.root / L"logs (テスト)" / L"first run café.log";
    r = run(base + game + L" --manifest " + quoted(manifest) + L" -mod SampleMod --log " + quoted(log), ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(fs::is_regular_file(log));
    if (fs::is_regular_file(log)) {
        const std::string text = readBytes(log);
        expectText(text, "config: " + pathToUtf8(s.loaderDir / "OpenLoader.toml") + " (found automatically)", __LINE__);
        expectText(text, "mod: SampleMod", __LINE__);
        expectText(text, "D2RLoader configuration found at " +
                             pathToUtf8(s.gameDir / "d2rloader" / "config" / "d2rloader.toml") +
                             "; OpenLoader reads its settings and never modifies D2RLoader files", __LINE__);
        expectText(text, "image validated: " + pathToUtf8(image), __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }

    // The script users double-click finds the game folder by itself.
    r = runScript(L".\\OpenLoader\\launch_openloader.bat",
                  L"--no-dialogs --dry-run -mod SampleMod --manifest " + quoted(manifest), s.gameDir);
    E2E_EXIT(r, kExitOk);
    E2E_HAS(r, "image validated: " + pathToUtf8(image));
    E2E_HAS(r, "dry-run: validation passed");

    const fs::path txtDirectLog = ws.root / L"logs (テスト)" / L"passthrough direct txt café.log";
    r = run(base + game + L" --log " + quoted(txtDirectLog) + L" -txt", ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(fs::is_regular_file(txtDirectLog));
    if (fs::is_regular_file(txtDirectLog)) {
        const std::string text = readBytes(txtDirectLog);
        expectText(text, "-txt", __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }

    const fs::path txtDashDashLog = ws.root / L"logs (テスト)" / L"passthrough dashdash txt café.log";
    r = run(base + game + L" --log " + quoted(txtDashDashLog) + L" -- -txt", ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(fs::is_regular_file(txtDashDashLog));
    if (fs::is_regular_file(txtDashDashLog)) {
        const std::string text = readBytes(txtDashDashLog);
        expectText(text, "-txt", __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }

    const fs::path txtBatDirectLog = ws.root / L"logs (テスト)" / L"passthrough bat direct txt café.log";
    r = runScript(L".\\OpenLoader\\launch_openloader.bat",
                  L"--no-dialogs --dry-run --log " + quoted(txtBatDirectLog) + L" -txt", s.gameDir);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(fs::is_regular_file(txtBatDirectLog));
    if (fs::is_regular_file(txtBatDirectLog)) {
        const std::string text = readBytes(txtBatDirectLog);
        expectText(text, "-txt", __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }

    const fs::path txtBatDashDashLog = ws.root / L"logs (テスト)" / L"passthrough bat dashdash txt café.log";
    r = runScript(L".\\OpenLoader\\launch_openloader.bat",
                  L"--no-dialogs --dry-run --log " + quoted(txtBatDashDashLog) + L" -- -txt", s.gameDir);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(fs::is_regular_file(txtBatDashDashLog));
    if (fs::is_regular_file(txtBatDashDashLog)) {
        const std::string text = readBytes(txtBatDashDashLog);
        expectText(text, "-txt", __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }
    checkRetailUntouched(s);
}

// E2E-04: a newer package replaces its own files and leaves the user's config and plugins alone.
void e2e04_upgrade(const Inputs& in, const Workspace& ws, const Install& s) {
    const fs::path config = s.loaderDir / "OpenLoader.toml";
    const fs::path plugin = s.loaderDir / "plugins" / "user_custom_plugin.dll";
    writeBytes(config, "[core]\r\nlog_level = \"debug\" # my setting \xE3\x83\x86\r\n");
    writeBytes(plugin, "MZ user plugin");
    const std::string configHash = hashFile(config);
    const std::string pluginHash = hashFile(plugin);

    const fs::path release = ws.root / L"Release v2 (new) café";
    stageRelease(in, release, "v2");
    MT_CHECK(hashFile(s.loaderDir / "README.md") != hashFile(release / "README.md"));
    const RunResult r = runScript(L".\\install_openloader.bat", quoted(s.gameDir) + L" --no-pause", release);
    E2E_EXIT(r, 0);
    E2E_HAS(r, "[upgrade] Preserving existing OpenLoader.toml");

    for (const char* name : {"README.md", "OpenLoader.toml.example", "OpenLoaderCore.dll"})
        MT_CHECK_EQ(hashFile(s.loaderDir / name), hashFile(release / name));
    MT_CHECK_EQ(hashFile(config), configHash);
    MT_CHECK_EQ(hashFile(plugin), pluginHash);
    checkRetailUntouched(s);
}

bool underWine() {
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
}

// E2E-05: uninstalling removes OpenLoader\ and nothing else.
void e2e05_uninstall(const Install& s) {
    checkRetailUntouched(s);
    const RunResult r = runScript(L".\\OpenLoader\\uninstall_openloader.bat",
                                  L"--game-dir " + quoted(s.gameDir) + L" --yes", s.gameDir);
    E2E_EXIT(r, 0);
    E2E_HAS(r, "Game files and D2RLoader files were not modified or deleted.");

    MT_CHECK(!fs::exists(s.loaderDir / "ol_mapper_launch.exe"));
    MT_CHECK(!fs::exists(s.loaderDir / "OpenLoader.toml"));
    // Wine can keep the running script's folder open, leaving it behind empty; Windows must remove it.
    if (underWine() && fs::is_directory(s.loaderDir)) {
        std::printf("    NOTE: Wine left the OpenLoader folder behind; checking that it is empty\n");
        MT_CHECK(fs::is_empty(s.loaderDir));
    } else {
        MT_CHECK(!fs::exists(s.loaderDir));
    }
    checkRetailUntouched(s);
}

// E2E-06: an auto-generated identity manifest regenerates cleanly when D2R.exe changes, in an isolated sandbox.
void e2e06_auto_regenerate_on_update(const Inputs& in, const Workspace& ws) {
    const fs::path gameDir = ws.root / L"Update Sandbox (テスト) café";
    const fs::path loaderDir = gameDir / "OpenLoader";
    const fs::path image = gameDir / "D2R.exe";
    const fs::path launcher = loaderDir / "ol_mapper_launch.exe";

    auto b1 = mt::minimalPe64();
    b1.timeDateStamp = 0x11112222u;
    const std::vector<uint8_t> exeV1 = b1.build();
    ParsedImage imgV1;
    MT_CHECK(validatePe64(exeV1.data(), exeV1.size(), imgV1).ok);
    const std::string shaV1 = sha256Hex(exeV1.data(), exeV1.size());
    const std::string keyV1 = deriveLocalImageKey(imgV1);

    auto b2 = mt::minimalPe64();
    b2.timeDateStamp = 0x33334444u;
    const std::vector<uint8_t> exeV2 = b2.build();
    ParsedImage imgV2;
    MT_CHECK(validatePe64(exeV2.data(), exeV2.size(), imgV2).ok);
    const std::string shaV2 = sha256Hex(exeV2.data(), exeV2.size());
    const std::string keyV2 = deriveLocalImageKey(imgV2);
    MT_CHECK(shaV1 != shaV2);
    MT_CHECK(keyV1 != keyV2);

    writeBytes(image, std::string(reinterpret_cast<const char*>(exeV1.data()), exeV1.size()));
    writeCascData(gameDir);
    writeBytes(gameDir / "Data" / "dummy.casc", "casc payload");
    writeBytes(gameDir / "Data" / "data" / "data.000", "casc data");
    writeBytes(gameDir / "Data" / "indices" / "0000000001.idx", "casc index");
    writeBytes(gameDir / "Data" / "config" / "ab" / "cd" / kBuildKey, "build-name = 1.0.0.12345\n");
    fs::create_directories(loaderDir);
    copyFile(in.launcher, launcher);
    copyFile(in.launcher.parent_path() / "ol_tls_host.dll", loaderDir / "ol_tls_host.dll");

    const Snapshot snapV1 = snapshotOutsideOpenLoader(gameDir);
    const fs::path manifestDir =
        loaderDir / "cache" / "manifest" / pathFromUtf8(manifestCacheBucket(pathToUtf8(image)));
    const fs::path manifestFile = manifestDir / "image.toml";
    const std::wstring cmdBase =
        quoted(launcher) + L" --no-dialogs --dry-run --image " + quoted(image) + L" --game-dir " + quoted(gameDir);

    const fs::path logV1 = ws.root / L"logs (テスト)" / L"update v1 café.log";
    RunResult r = run(cmdBase + L" --log " + quoted(logV1), ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(snapshotOutsideOpenLoader(gameDir) == snapV1);
    MT_CHECK(!fs::exists(gameDir / "manifest"));
    verifyAutoGeneratedManifest(manifestDir, imgV1, shaV1, __LINE__);

    writeBytes(image, std::string(reinterpret_cast<const char*>(exeV2.data()), exeV2.size()));
    const Snapshot snapV2 = snapshotOutsideOpenLoader(gameDir);

    const fs::path logV2 = ws.root / L"logs (テスト)" / L"update v2 café.log";
    r = run(cmdBase + L" --log " + quoted(logV2), ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(snapshotOutsideOpenLoader(gameDir) == snapV2);
    MT_CHECK(!fs::exists(gameDir / "manifest"));
    verifyAutoGeneratedManifest(manifestDir, imgV2, shaV2, __LINE__);
    if (fs::is_regular_file(manifestFile)) {
        MT_CHECK(readBytes(manifestFile).find(shaV1) == std::string::npos);
    }
    MT_CHECK(fs::is_regular_file(logV2));
    if (fs::is_regular_file(logV2)) {
        const std::string text = readBytes(logV2);
        expectText(text, shaV1, __LINE__);
        expectText(text, shaV2, __LINE__);
        expectText(text, pathToUtf8(manifestDir), __LINE__);
        expectText(text, "dry-run: validation passed", __LINE__);
    }

    const std::string regenHash = fs::is_regular_file(manifestFile) ? hashFile(manifestFile) : std::string();
    const fs::path logV3 = ws.root / L"logs (テスト)" / L"update v2 reuse café.log";
    r = run(cmdBase + L" --log " + quoted(logV3), ws.root);
    E2E_EXIT(r, kExitOk);
    MT_CHECK(snapshotOutsideOpenLoader(gameDir) == snapV2);
    if (!regenHash.empty() && fs::is_regular_file(manifestFile)) {
        MT_CHECK_EQ(hashFile(manifestFile), regenHash);
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc != 3) {
        std::fprintf(stderr, "usage: ol_mapper_first_run_e2e_tests <ol_mapper_launch.exe> <tools/release folder>\n");
        return 2;
    }
    const auto launcher = wideToUtf8(argv[1]);
    const auto releaseDir = wideToUtf8(argv[2]);
    if (!launcher || !releaseDir) {
        std::fprintf(stderr, "ERROR: an argument is not valid Unicode\n");
        return 2;
    }
    // Inherited by every child, so no script pauses and the launcher raises no dialog.
    if (!SetEnvironmentVariableW(L"OPENLOADER_NO_DIALOGS", L"1")) return 2;

    std::printf("ol_mapper_first_run_e2e_tests\n");
    try {
        const Inputs in{fs::absolute(pathFromUtf8(*launcher)).make_preferred(),
                        fs::absolute(pathFromUtf8(*releaseDir)).make_preferred()};
        const Workspace ws;
        std::printf("  E2E-01 mock retail baseline\n");
        const Install s = e2e01_mock_retail_baseline(ws);
        std::printf("  E2E-02 clean install\n");
        e2e02_clean_install(in, ws, s);
        std::printf("  E2E-03 first-run preflight\n");
        e2e03_first_run_preflight(ws, s);
        std::printf("  E2E-04 upgrade\n");
        e2e04_upgrade(in, ws, s);
        std::printf("  E2E-05 uninstall\n");
        e2e05_uninstall(s);
        std::printf("  E2E-06 auto-regenerate on executable update\n");
        e2e06_auto_regenerate_on_update(in, ws);
    } catch (const std::exception& e) {
        ++mt::g_fail;
        std::fprintf(stderr, "  FAIL: %s\n", e.what());
    }

    std::printf("Results: %d checks, %d failed\n", mt::g_run, mt::g_fail);
    return mt::g_fail ? 1 : 0;
}
