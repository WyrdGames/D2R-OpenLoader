#pragma once

#include <chrono>
#include <filesystem>
#include <string>

namespace openloader::core {

constexpr unsigned kDriveTypeFixed = 3; // DRIVE_FIXED

using DriveTypeProbe = unsigned (*)(const wchar_t* root);
using DumpWriter     = bool (*)(void* fileHandle);
using ProcessEnder   = void (*)();
// File attributes of a path, or 0xFFFFFFFF when it does not exist (GetFileAttributesW).
using AttributeProbe = unsigned long (*)(const wchar_t* path);
// Creates one directory (CreateDirectoryW); false when it could not.
using DirectoryCreator = bool (*)(const wchar_t* path);
// The final path of an open file, resolved through links and mounts (GetFinalPathNameByHandleW, DOS volume name); false when unknown.
using FinalPathProbe = bool (*)(void* fileHandle, std::wstring& finalPath);

constexpr unsigned long kAttributeDirectory   = 0x10;  // FILE_ATTRIBUTE_DIRECTORY
constexpr unsigned long kAttributeReparsePoint = 0x400; // FILE_ATTRIBUTE_REPARSE_POINT
constexpr unsigned long kAttributeInvalid     = 0xFFFFFFFFul; // INVALID_FILE_ATTRIBUTES

// Null members use the real thing; tests substitute them.
struct CrashDumpOptions {
	// Empty means DefaultCrashDumpDirectory(); never taken from a config file or plugin directory.
	std::filesystem::path     directory;
	// How long the dump may take before the process ends without it.
	std::chrono::milliseconds timeout {5000};
	DriveTypeProbe            driveType = nullptr;
	DumpWriter                writeDump = nullptr;
	ProcessEnder              endProcess = nullptr;
	AttributeProbe            attributes = nullptr;
	DirectoryCreator          createDirectory = nullptr;
	FinalPathProbe            finalPath = nullptr;
};

// The per-user local dump folder, %LOCALAPPDATA%\OpenLoader\crashdumps; empty when it cannot be found.
[[nodiscard]] std::filesystem::path DefaultCrashDumpDirectory();

// True only for an absolute drive-letter path on a fixed drive: UNC, device, relative and non-fixed drives are refused.
[[nodiscard]] bool IsLocalDumpDirectory(const std::filesystem::path& directory, DriveTypeProbe driveType = nullptr) noexcept;

// True only for a final path of the form \\?\X:\... on a fixed drive: UNC, volume-GUID, device and non-fixed drives are refused.
[[nodiscard]] bool IsLocalFinalPath(const std::wstring& finalPath, DriveTypeProbe driveType = nullptr) noexcept;

// Writes a minidump and returns its path, or empty on refusal, failure or timeout; nothing is sent. Every file system step,
// including finding and creating the folder, runs on a helper thread inside the timeout, never on the calling thread. The
// folder is walked one component at a time and refused if any component is a link or junction; the opened file's real
// location must be a local fixed drive path, or the file is deleted and no dump is written.
[[nodiscard]] std::filesystem::path WriteLocalCrashDump(const CrashDumpOptions& options = {}) noexcept;

// WriteLocalCrashDump, then ends the process whatever the dump did or did not do, without the unhandled-exception filter or fail-fast.
void EndProcessWithLocalCrashDump(const CrashDumpOptions& options = {}) noexcept;

}
