// PRIVATE. Windows launcher helpers: argument quoting, UTF-8 paths, first-run preflight messages and temp files.
#pragma once

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <system_error>

#pragma comment(lib, "shell32.lib")
#endif

namespace olp::launch {

inline std::string quoteArg(std::string_view a) {
    if (!a.empty() && a.find_first_of(" \t\n\r\v\"") == std::string_view::npos) {
        return std::string(a);
    }
    std::string out;
    out.reserve(a.size() + 2);
    out.push_back('"');
    size_t backslashes = 0;
    for (char c : a) {
        if (c == '\\') {
            ++backslashes;
        } else if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            if (backslashes) {
                out.append(backslashes, '\\');
                backslashes = 0;
            }
            out.push_back(c);
        }
    }
    if (backslashes) {
        out.append(backslashes * 2, '\\');
    }
    out.push_back('"');
    return out;
}

inline bool asciiIEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

inline const char* normalizedDebugModeFlag(std::string_view a) noexcept {
    if (asciiIEquals(a, "-no_debug_mode") || asciiIEquals(a, "--no-debug-mode")) return "-no_debug_mode";
    if (asciiIEquals(a, "-debug_mode") || asciiIEquals(a, "--debug-mode")) return "-debug_mode";
    return nullptr;
}

// An actionable fatal message: what failed, the exact path involved (if any), and how to fix it.
inline std::string actionable(std::string_view problem, std::string_view path, std::string_view remedy) {
    std::string out(problem);
    if (!path.empty()) out.append("\n  path: ").append(path);
    if (!remedy.empty()) out.append("\n  fix: ").append(remedy);
    return out;
}

// Empty when name is a usable mod folder name; otherwise the actionable reason it is not.
inline std::string validateModName(std::string_view name) {
    const char* const remedy =
        "pass the plain folder name of the mod as it appears under <D2R>\\mods (for example -mod mymod)";
    if (name.empty()) return actionable("invalid -mod: the mod name is empty", {}, remedy);
    if (name == "." || name.find("..") != std::string_view::npos)
        return actionable("invalid -mod '" + std::string(name) + "': path traversal ('..') is not allowed", {}, remedy);
    for (unsigned char c : name) {
        if (c == '/' || c == '\\')
            return actionable("invalid -mod '" + std::string(name) + "': slashes are not allowed in a mod name", {},
                              remedy);
        if (c == ':')
            return actionable("invalid -mod '" + std::string(name) + "': ':' is not allowed in a mod name", {}, remedy);
        if (c < 0x20 || c == 0x7f)
            return actionable("invalid -mod: the mod name contains a control character", {}, remedy);
    }
    if (name.back() == ' ' || name.back() == '.')
        return actionable("invalid -mod '" + std::string(name) + "': a Windows folder name cannot end in ' ' or '.'",
                          {}, remedy);
    return {};
}

struct ModArg {
    std::optional<std::string> name;
    std::string error;
};

// The -mod / --mod value among game arguments; two different values or a missing value are errors.
inline ModArg findModArg(const std::vector<std::string>& tokens) {
    ModArg r;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (!asciiIEquals(tokens[i], "-mod") && !asciiIEquals(tokens[i], "--mod")) continue;
        if (i + 1 >= tokens.size()) {
            r.error = actionable("game argument " + tokens[i] + " has no mod name", {},
                                 "write the mod folder name after it (for example -mod mymod)");
            return r;
        }
        const std::string& v = tokens[++i];
        if (r.name && *r.name != v) {
            r.error = actionable("conflicting mod names in the game arguments: '" + *r.name + "' and '" + v + "'", {},
                                 "pass a single -mod NAME");
            return r;
        }
        r.name = v;
    }
    return r;
}

inline bool envFlagOn(std::string_view v) {
    return v == "1" || asciiIEquals(v, "true") || asciiIEquals(v, "yes") || asciiIEquals(v, "on");
}

inline constexpr std::string_view kOverlayProfile = "d2r-91923-clean";

inline bool isOverlayProfile(std::string_view profile) noexcept {
    return profile == kOverlayProfile;
}

struct PreCliFlags {
    bool hasHelp = false;
    bool hasImage = false;
    bool hasProfile = false;
    bool hasGameDir = false;
    std::string profileValue;
};

inline PreCliFlags scanPreCliFlags(const std::vector<const char*>& rest) {
    PreCliFlags f;
    for (size_t i = 1; i < rest.size(); ++i) {
        const std::string_view a = rest[i] ? std::string_view(rest[i]) : std::string_view();
        if (a == "--help" || a == "-h") {
            f.hasHelp = true;
        } else if (a == "--image") {
            f.hasImage = true;
            if (i + 1 < rest.size()) ++i;
        } else if (a == "--profile") {
            f.hasProfile = true;
            if (i + 1 < rest.size()) f.profileValue = rest[++i] ? rest[i] : "";
        } else if (a == "--game-dir") {
            f.hasGameDir = true;
            if (i + 1 < rest.size()) ++i;
        } else if (a == "--manifest" || a == "--config" || a == "--plugin-dir" || a == "--mod" || a == "-mod" ||
                   a == "--log" || a == "--data-policy") {
            if (i + 1 < rest.size()) ++i;
        }
    }
    return f;
}

#ifdef _WIN32

inline std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

inline std::filesystem::path utf8Path(std::string_view s) {
    return std::filesystem::path(widen(s));
}

inline std::string toUtf8(const std::filesystem::path& p) {
    return narrow(p.native());
}

inline std::vector<std::string> utf8Argv(int argc, wchar_t** argv) {
    std::vector<std::string> out;
    out.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) out.push_back(narrow(argv[i] ? std::wstring_view(argv[i]) : std::wstring_view()));
    return out;
}

// Splits a raw command-line fragment the way the game's CommandLineToArgvW will.
inline std::vector<std::string> splitCommandLine(std::string_view line) {
    std::vector<std::string> out;
    const std::wstring cmd = L"x " + widen(line);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmd.c_str(), &argc);
    if (!argv) return out;
    for (int i = 1; i < argc; ++i) out.push_back(narrow(argv[i]));
    LocalFree(argv);
    return out;
}

inline constexpr uint32_t kNetPolicyLoopback = 0u;
inline constexpr uint32_t kNetPolicyLan = 1u;

struct PrivateArgs {
    std::string hostDll;
    std::string bindings;
    std::string patchTable;
    bool patchTableExplicit = false;
    std::string gameArgs;
    std::vector<std::string> gameTokens;
    std::string dc3Marker;
    uint32_t netPolicy = kNetPolicyLoopback;
    bool netPolicyExplicit = false;
    bool stopBeforeEntry = false;
    std::vector<const char*> rest;
};

inline bool splitArgs(const std::vector<std::string>& argv, PrivateArgs& p, std::string& err) {
    const size_t argc = argv.size();
    if (argc == 0) return true;
    p.rest.push_back(argv[0].c_str());
    auto addGameArgs = [&](const std::vector<std::string>& tokens, const std::string& raw) {
        p.gameArgs += (p.gameArgs.empty() ? "" : " ") + raw;
        p.gameTokens.insert(p.gameTokens.end(), tokens.begin(), tokens.end());
    };
    bool afterMod = false;
    for (size_t i = 1; i < argc; ++i) {
        const std::string& a = argv[i];
        auto value = [&](std::string& dst) {
            if (i + 1 >= argc) {
                err = "missing value for " + a;
                return false;
            }
            dst = argv[++i];
            return true;
        };
        if (a == "--") {
            bool afterGameMod = false;
            for (++i; i < argc; ++i) {
                if (const char* flag = afterGameMod ? nullptr : normalizedDebugModeFlag(argv[i])) {
                    addGameArgs({flag}, flag);
                } else {
                    addGameArgs({argv[i]}, quoteArg(argv[i]));
                }
                afterGameMod = !afterGameMod && (asciiIEquals(argv[i], "-mod") || asciiIEquals(argv[i], "--mod"));
            }
            break;
        }
        if (afterMod) {
            p.rest.push_back(argv[i].c_str());
            afterMod = false;
            continue;
        }
        if (a == "--host") { if (!value(p.hostDll)) return false; }
        else if (a == "--bindings") { if (!value(p.bindings)) return false; }
        else if (a == "--patch-table") {
            if (i + 1 >= argc || argv[i + 1].empty() || argv[i + 1] == "--") {
                err = "missing value for " + a;
                return false;
            }
            p.patchTable = argv[++i];
            p.patchTableExplicit = true;
        }
        else if (a == "--game-args") {
            std::string v;
            if (!value(v)) return false;
            addGameArgs(splitCommandLine(v), v);
        }
        else if (a == "--dc3-marker") { if (!value(p.dc3Marker)) return false; }
        else if (a == "--net-policy") {
            std::string v;
            if (!value(v)) return false;
            if (v == "loopback") {
                p.netPolicy = kNetPolicyLoopback;
                p.netPolicyExplicit = true;
            } else if (v == "lan") {
                p.netPolicy = kNetPolicyLan;
                p.netPolicyExplicit = true;
            } else {
                err = "invalid --net-policy value '" + v + "' (expected loopback or lan)";
                return false;
            }
        }
        else if (a == "--stop-before-entry") p.stopBeforeEntry = true;
        else if (const char* flag = normalizedDebugModeFlag(a)) addGameArgs({flag}, flag);
        else {
            p.rest.push_back(argv[i].c_str());
            afterMod = asciiIEquals(a, "-mod") || asciiIEquals(a, "--mod");
        }
    }
    return true;
}

inline std::string absoluteUtf8(const std::string& p) {
    if (p.empty()) return p;
    std::error_code ec;
    const std::filesystem::path abs = std::filesystem::absolute(utf8Path(p), ec);
    return ec ? p : toUtf8(abs.lexically_normal());
}

inline std::string win32ErrorText(DWORD code) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                       FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::string text = "Windows error " + std::to_string(code);
    if (n && buf) {
        std::wstring_view w(buf, n);
        while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n' || w.back() == L' ' || w.back() == L'.'))
            w.remove_suffix(1);
        text += " (" + narrow(w) + ")";
    }
    if (buf) LocalFree(buf);
    return text;
}

inline bool isFile(const std::string& utf8) {
    std::error_code ec;
    return !utf8.empty() && std::filesystem::is_regular_file(utf8Path(utf8), ec);
}

inline bool isDir(const std::string& utf8) {
    std::error_code ec;
    return !utf8.empty() && std::filesystem::is_directory(utf8Path(utf8), ec);
}

inline std::string modDir(const std::string& gameDir, const std::string& mod) {
    return toUtf8(utf8Path(gameDir) / L"mods" / utf8Path(mod));
}

// Empty when <gameDir>/mods/<mod> is a folder; otherwise the actionable message naming the expected folder.
inline std::string checkModDir(const std::string& gameDir, const std::string& mod) {
    const std::string dir = modDir(gameDir, mod);
    if (isDir(dir)) return {};
    return actionable("mod '" + mod + "' is not installed: its folder does not exist", dir,
                      "install the mod into exactly that folder, or fix the -mod name (it must match the folder "
                      "name under <D2R>\\mods)");
}

inline std::string d2rloaderConfigPath(const std::string& gameDir) {
    return toUtf8(utf8Path(gameDir) / L"d2rloader" / L"config" / L"d2rloader.toml");
}

inline constexpr std::string_view kClean91923PatchTableName = "clean91923.olpatch";
inline constexpr wchar_t kClean91923PatchTableNameW[] = L"clean91923.olpatch";

struct OverlayArgs {
    std::string imagePath;
    std::string profileName;
    std::string manifestPath;
    std::string bindingsPath;
    std::string configPath;
    std::string gameDir;
    std::string dataPolicyPath;
    std::string patchTablePath;
};

inline std::filesystem::path normalizePathDir(const std::filesystem::path& dir) {
    if (dir.empty()) return {};
    std::filesystem::path p = dir.lexically_normal();
    while (p.has_relative_path() && p.filename().empty()) p = p.parent_path();
    return p;
}

inline std::filesystem::path normalizeDirPath(std::string_view dir) {
    if (dir.empty()) return {};
    return normalizePathDir(utf8Path(dir));
}

inline std::vector<std::filesystem::path> patchTableCandidates(const std::filesystem::path& gameExePath,
                                                               const std::filesystem::path& manifestPath,
                                                               const std::filesystem::path& launcherDir,
                                                               const std::filesystem::path& gameDir) {
    std::vector<std::filesystem::path> out;
    auto addCandidate = [&](const std::filesystem::path& raw) {
        if (raw.empty()) return;
        const std::filesystem::path norm = raw.lexically_normal();
        const std::string utf8 = toUtf8(norm);
        for (const auto& existing : out) {
            if (asciiIEquals(toUtf8(existing), utf8)) return;
        }
        out.push_back(norm);
    };

    if (!gameExePath.empty()) {
        const std::filesystem::path gameExeDir = gameExePath.lexically_normal().parent_path();
        if (!gameExeDir.empty()) addCandidate(gameExeDir / kClean91923PatchTableNameW);
    }

    if (!manifestPath.empty()) {
        const std::filesystem::path normManifest = normalizePathDir(manifestPath);
        std::error_code ec;
        const bool manifestIsDir = std::filesystem::is_directory(normManifest, ec) && !ec;
        const std::filesystem::path manifestDir = manifestIsDir ? normManifest : normManifest.parent_path();
        if (!manifestDir.empty()) {
            addCandidate(manifestDir / kClean91923PatchTableNameW);
            addCandidate(manifestDir / L".." / kClean91923PatchTableNameW);
        }
    }

    const std::filesystem::path normLauncher = normalizePathDir(launcherDir);
    if (!normLauncher.empty()) {
        addCandidate(normLauncher / kClean91923PatchTableNameW);
    }

    const std::filesystem::path normGame = normalizePathDir(gameDir);
    if (!normGame.empty()) {
        addCandidate(normGame / L"OpenLoader" / kClean91923PatchTableNameW);
    }

    return out;
}

inline std::string discoverPatchTable(const std::filesystem::path& gameExePath,
                                      const std::filesystem::path& manifestPath,
                                      const std::filesystem::path& launcherDir,
                                      const std::filesystem::path& gameDir) {
    for (const std::filesystem::path& cand : patchTableCandidates(gameExePath, manifestPath, launcherDir, gameDir)) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec) && !ec) {
            return toUtf8(cand);
        }
    }
    return {};
}

inline std::string_view defaultOverlayProfile(std::string_view exeDir) {
    const std::filesystem::path base = normalizeDirPath(exeDir);
    if (base.empty()) return {};
    if (isFile(toUtf8(base / L"image" / L"d2r-91923-clean.exe"))) return kOverlayProfile;
    return {};
}

inline std::string defaultOverlayImageForProfile(std::string_view exeDir, std::string_view profile) {
    const std::filesystem::path base = normalizeDirPath(exeDir);
    if (base.empty()) return {};
    if (profile.empty()) {
        const std::string_view detected = defaultOverlayProfile(exeDir);
        if (detected.empty()) return {};
        profile = detected;
    }
    if (!isOverlayProfile(profile)) return {};
    const std::string img = toUtf8(base / L"image" / utf8Path(std::string(profile) + ".exe"));
    return isFile(img) ? img : std::string{};
}

inline std::string defaultOverlayImage(std::string_view exeDir) {
    return defaultOverlayImageForProfile(exeDir, {});
}

inline std::string defaultOverlayGameDir(std::string_view exeDir) {
    const std::filesystem::path base = normalizeDirPath(exeDir);
    if (base.empty() || !base.has_relative_path()) return {};
    const std::filesystem::path parent = base.parent_path();
    if (parent.empty() || parent == base) return {};
    if (isFile(toUtf8(parent / L".build.info")) && isDir(toUtf8(parent / L"Data"))) return toUtf8(parent);
    return {};
}

inline void applyOverlayDefaults(std::string_view exeDir, bool imageDefaulted, OverlayArgs& a) {
    const std::filesystem::path base = normalizeDirPath(exeDir);
    if (a.imagePath.empty()) {
        std::string img = a.profileName.empty() ? defaultOverlayImage(exeDir)
                                                : defaultOverlayImageForProfile(exeDir, a.profileName);
        if (!img.empty()) {
            a.imagePath = std::move(img);
            imageDefaulted = true;
        }
    }
    if (a.profileName.empty() && imageDefaulted) {
        const std::string_view detected = defaultOverlayProfile(exeDir);
        a.profileName = std::string(detected.empty() ? kOverlayProfile : detected);
    }

    const bool isDefaultProfile = isOverlayProfile(a.profileName);
    if (a.manifestPath.empty()) {
        if (isDefaultProfile && !base.empty()) {
            const std::filesystem::path keyDir = utf8Path(a.profileName);
            const std::string modern = toUtf8(base / L"manifests" / keyDir);
            const std::string legacy = toUtf8(base / L"owner-manifests" / keyDir);
            if (isDir(modern)) a.manifestPath = modern;
            else if (isDir(legacy)) a.manifestPath = legacy;
        }
        if (a.manifestPath.empty() && !a.imagePath.empty()) {
            a.manifestPath = toUtf8(utf8Path(a.imagePath).parent_path() / L"manifest");
        }
    }
    if (a.bindingsPath.empty() && isDefaultProfile && !base.empty()) {
        const std::string b = toUtf8(base / L"bindings" / utf8Path(a.profileName + ".toml"));
        if (isFile(b)) a.bindingsPath = b;
    }
    if (a.configPath.empty() && isDefaultProfile && !base.empty()) {
        const std::string cfg = toUtf8(base / L"OpenLoader.toml");
        if (isFile(cfg) || isFile(cfg + ".example")) a.configPath = cfg;
    }
    if (a.gameDir.empty() && isDefaultProfile) {
        a.gameDir = defaultOverlayGameDir(exeDir);
    }
    if (a.dataPolicyPath.empty() && !a.gameDir.empty() && !base.empty()) {
        const std::string pol = toUtf8(base / L"data-builds.toml");
        if (isFile(pol)) a.dataPolicyPath = pol;
    }
    if (a.patchTablePath.empty() && isDefaultProfile) {
        a.patchTablePath = discoverPatchTable(
            a.imagePath.empty() ? std::filesystem::path{} : utf8Path(a.imagePath),
            a.manifestPath.empty() ? std::filesystem::path{} : utf8Path(a.manifestPath),
            base,
            a.gameDir.empty() ? std::filesystem::path{} : utf8Path(a.gameDir));
    }
}

inline bool createParentDirs(const std::string& file, std::string& err) {
    std::error_code ec;
    const std::filesystem::path parent = utf8Path(file).parent_path();
    if (parent.empty() || std::filesystem::is_directory(parent, ec)) return true;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        err = "cannot create folder " + toUtf8(parent) + " (" + win32ErrorText(static_cast<DWORD>(ec.value())) + ")";
        return false;
    }
    return true;
}

// Creates or truncates file (and its folders) and writes lines; with no lines it just leaves an empty file.
inline bool writeLines(const std::string& file, const std::vector<std::string>& lines, std::string& err) {
    if (!createParentDirs(file, err)) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, widen(file).c_str(), L"wb") != 0 || !f) {
        err = "cannot open " + file + " for writing";
        return false;
    }
    for (const std::string& l : lines) std::fprintf(f, "%s\n", l.c_str());
    std::fclose(f);
    return true;
}

inline std::string envUtf8(const wchar_t* name) {
    const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring buf(n, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, buf.data(), n);
    buf.resize(got < n ? got : 0);
    return narrow(buf);
}

inline void setEnvUtf8(const wchar_t* name, std::string_view value) {
    SetEnvironmentVariableW(name, widen(value).c_str());
}

inline std::FILE* openTempFileIn(const std::wstring& dir) {
    if (dir.empty()) return nullptr;
    wchar_t path[MAX_PATH] = {};
    if (GetTempFileNameW(dir.c_str(), L"olp", 0, path) == 0) return nullptr;
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DeleteFileW(path);
        return nullptr;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDWR | _O_BINARY);
    if (fd == -1) {
        CloseHandle(h);
        return nullptr;
    }
    std::FILE* f = _fdopen(fd, "w+b");
    if (!f) {
        _close(fd);
        return nullptr;
    }
    return f;
}

// Uses GetTempPathW + FILE_FLAG_DELETE_ON_CLOSE instead of UCRT std::tmpfile(), which tries to write to C:\.
inline std::FILE* openTempFile(const std::wstring& fallbackDir = {}) {
    wchar_t tempDir[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(MAX_PATH + 1, tempDir);
    if (n > 0 && n <= MAX_PATH) {
        if (std::FILE* f = openTempFileIn(tempDir)) return f;
    }
    if (!fallbackDir.empty()) return openTempFileIn(fallbackDir);
    return nullptr;
}

#endif

}  // namespace olp::launch
