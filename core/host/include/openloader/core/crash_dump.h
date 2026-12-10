#pragma once

#include <chrono>
#include <filesystem>

namespace openloader::core {

constexpr unsigned kDriveTypeFixed = 3; // DRIVE_FIXED

using DriveTypeProbe = unsigned (*)(const wchar_t* root);
using DumpWriter     = bool (*)(void* fileHandle);
using ProcessEnder   = void (*)();

// Null members use the real thing; tests substitute them.
struct CrashDumpOptions {
	// Empty means DefaultCrashDumpDirectory(); never taken from a config file or plugin directory.
	std::filesystem::path     directory;
	// How long the dump may take before the process ends without it.
	std::chrono::milliseconds timeout {5000};
	DriveTypeProbe            driveType = nullptr;
	DumpWriter                writeDump = nullptr;
	ProcessEnder              endProcess = nullptr;
};

// The per-user local dump folder, %LOCALAPPDATA%\OpenLoader\crashdumps; empty when it cannot be found.
[[nodiscard]] std::filesystem::path DefaultCrashDumpDirectory();

// True only for an absolute drive-letter path on a fixed drive: UNC, device, relative and non-fixed drives are refused.
[[nodiscard]] bool IsLocalDumpDirectory(const std::filesystem::path& directory, DriveTypeProbe driveType = nullptr) noexcept;

// Writes a minidump from a helper thread and returns its path, or empty on refusal, failure or timeout; nothing is sent.
[[nodiscard]] std::filesystem::path WriteLocalCrashDump(const CrashDumpOptions& options = {}) noexcept;

// WriteLocalCrashDump, then ends the process whatever the dump did, without the unhandled-exception filter or fail-fast.
void EndProcessWithLocalCrashDump(const CrashDumpOptions& options = {}) noexcept;

}
