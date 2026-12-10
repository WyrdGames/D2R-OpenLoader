#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

// A gameplay fault ends the game and keeps a local crash dump that is never sent anywhere. The dump is written by a
// separate helper process, so nothing in the faulting process (which the dump suspends) has to keep a deadline.
//
//   faulting process: EndProcessWithLocalCrashDump launches the helper with an inherited handle to itself, waits for it
//                     for a bounded time, then ends itself whatever happened.
//   helper process:   RunDumpHelper does every path and file step, writes the dump under its own deadline, then ends the
//                     faulting process whether the dump worked, failed or timed out.
namespace openloader::core {

constexpr unsigned kDriveTypeFixed = 3; // DRIVE_FIXED
// The exit code of a process ended by a plugin fault during gameplay.
constexpr unsigned kCrashExitCode = 0xD2F0;

constexpr unsigned long kAttributeDirectory    = 0x10;          // FILE_ATTRIBUTE_DIRECTORY
constexpr unsigned long kAttributeReparsePoint = 0x400;         // FILE_ATTRIBUTE_REPARSE_POINT
constexpr unsigned long kAttributeInvalid      = 0xFFFFFFFFul;  // INVALID_FILE_ATTRIBUTES

// The access of the handle to the faulting process that the helper inherits: query and read memory for the dump,
// terminate for the end. No PROCESS_DUP_HANDLE.
constexpr unsigned long kHelperProcessAccess = 0x0400 /* PROCESS_QUERY_INFORMATION */ | 0x0010 /* PROCESS_VM_READ */ | 0x0001 /* PROCESS_TERMINATE */;

// The process to dump, as the helper sees it.
struct DumpTarget {
	void*         process           = nullptr; // handle with kHelperProcessAccess
	unsigned long processId         = 0;
	unsigned long threadId          = 0;       // the faulting thread; 0 when there is no exception to record
	uintptr_t     exceptionPointers = 0;       // EXCEPTION_POINTERS in the target's own address space; 0 when none
};

// ---- Helper side ---------------------------------------------------------------------------------------------------

using DriveTypeProbe     = unsigned (*)(const wchar_t* root);
using DumpWriter         = bool (*)(void* fileHandle, const DumpTarget& target);
using TargetTerminator   = void (*)(const DumpTarget& target, unsigned exitCode);
// File attributes of a directory component (0xFFFFFFFF when unknown); null reads them from the open handle.
using DirectoryInspector = unsigned long (*)(const wchar_t* path, void* handle);
// Marks the file behind the handle for deletion when it closes (SetFileInformationByHandle); false when that failed.
using DispositionSetter  = bool (*)(void* fileHandle);
// Called with every component of the folder held open, before the file is created.
using WalkObserver       = void (*)(const std::filesystem::path& folder);
// A line for the diagnostic log; the helper has no console.
using HelperLog          = void (*)(const char* line);
// Creates one directory (CreateDirectoryW); false when it could not.
using DirectoryCreator   = bool (*)(const wchar_t* path);
// The final path of an open file, resolved through links and mounts; false when unknown.
using FinalPathProbe     = bool (*)(void* fileHandle, std::wstring& finalPath);

// Creates the new dump file named `name` inside the open folder `parentDirectory` and returns its handle, or null.
using FileCreator        = void* (*)(void* parentDirectory, const wchar_t* name);

// Null members use the real thing; tests substitute them.
struct DumpHelperOptions {
	// Empty means DefaultCrashDumpDirectory(); the helper's command line cannot name a folder.
	std::filesystem::path     directory;
	// How long the helper may spend on the dump before it ends the target without one.
	std::chrono::milliseconds deadline {5000};
	DriveTypeProbe            driveType       = nullptr;
	DumpWriter                writeDump       = nullptr;
	TargetTerminator          terminate       = nullptr;
	DirectoryInspector        inspect         = nullptr;
	DirectoryCreator          createDirectory = nullptr;
	FinalPathProbe            finalPath       = nullptr;
	DispositionSetter         setDisposition  = nullptr;
	FileCreator               createFile      = nullptr;
	WalkObserver              afterWalk       = nullptr;
	HelperLog                 log             = nullptr;
};

// The per-user local dump folder, %LOCALAPPDATA%\OpenLoader\crashdumps; empty when it cannot be found.
[[nodiscard]] std::filesystem::path DefaultCrashDumpDirectory();

// True only for an absolute drive-letter path on a fixed drive: UNC, device, relative and non-fixed drives are refused.
[[nodiscard]] bool IsLocalDumpDirectory(const std::filesystem::path& directory, DriveTypeProbe driveType = nullptr) noexcept;

// True only for a final path of the form \\?\X:\... on a fixed drive: UNC, volume-GUID, device and non-fixed drives are refused.
[[nodiscard]] bool IsLocalFinalPath(const std::wstring& finalPath, DriveTypeProbe driveType = nullptr) noexcept;

// Creates a new, empty file named `name` (one path component) directly inside the directory `parentDirectory` is open
// on, resolving the name relative to that handle and nothing else, and returns its write handle; null when the name is
// not a single component or the file could not be created. An existing entry of that name, a link included, is
// refused rather than opened or followed. The handle has no sharing and carries the right to delete.
[[nodiscard]] void* CreateFileInDirectory(void* parentDirectory, const wchar_t* name) noexcept;

// Writes the target's dump and returns its path, or empty on refusal, failure or timeout; nothing is sent. Every file
// system step, including finding and creating the folder, runs on a worker thread inside the deadline. The folder is
// refused if any component is a link or junction. Each component is held open, without delete sharing, until the file
// is created and checked, so nothing can be swapped in between, and none of them is shared for write, so a link cannot
// be attached in place. The file is created relative to the held folder handle (CreateFileInDirectory), never by
// resolving the folder's path again. The opened file's real location must be a local fixed drive path, or the file is
// removed and no dump is written; a file is only ever removed through its own handle, never by resolving its path
// again, and if that fails it is left and logged. The target is ended afterwards, unconditionally.
[[nodiscard]] std::filesystem::path RunDumpHelper(const DumpTarget& target, const DumpHelperOptions& options = {}) noexcept;

// The helper executable's entry: reads the request from the command line and runs it. Returns the process exit code.
int DumpHelperMain(int argc, wchar_t** argv) noexcept;

// ---- Faulting-process side -----------------------------------------------------------------------------------------

// Starts the helper for the request and returns a handle to wait on, or null when it could not be started.
using HelperSpawner = void* (*)(const DumpTarget& request, const std::filesystem::path& helperPath);
using ProcessEnder  = void (*)();

// Finds the helper executable (the one next to the module this code is in) and keeps it for the fault path. Call it
// once at core startup, never from a fault: the lookup is a module and path query that can wait on the loader lock.
// The lookup is replaceable for tests.
using HelperPathLookup = std::filesystem::path (*)();
void PrepareCrashDump(HelperPathLookup lookup = nullptr) noexcept;

struct CrashDumpOptions {
	// The helper executable; empty means the one PrepareCrashDump found, and nothing is looked up if it was not called.
	std::filesystem::path     helperPath;
	// How long to wait for the helper, spawn included, before ending this process anyway.
	std::chrono::milliseconds timeout {10000};
	// The faulting thread and the exception it raised, when there is one: EXCEPTION_POINTERS in this process.
	unsigned long             threadId          = 0;
	uintptr_t                 exceptionPointers = 0;
	HelperSpawner             spawn             = nullptr;
	ProcessEnder              endProcess        = nullptr;
};

// Launches the dump helper and waits for it for at most the timeout, then ends this process whatever happened: no
// dump, a failed helper or a helper that never started all end the process too. Never sends anything. Before the wait
// starts it does no loader work (no module or path lookup): everything it needs was prepared at startup.
void EndProcessWithLocalCrashDump(const CrashDumpOptions& options = {}) noexcept;

}
