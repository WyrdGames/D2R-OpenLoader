// The gameplay crash dump: the helper that writes it (RunDumpHelper) and the faulting side that launches it
// (EndProcessWithLocalCrashDump), driven through seams, plus a real end-to-end probe with a real child process.
//
// With a scenario name as the first argument only that scenario runs; the other modes are for the probes:
//   --sleep                   a child that does nothing until it is ended
//   --fault-child <helper>    a child that takes the real fault path with the real helper
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/crash_dump.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>

#include "test_support.h"

using namespace openloader::core;

namespace {

int                g_writeCalls     = 0;
int                g_terminateCalls = 0;
unsigned           g_exitCode       = 0;
unsigned long      g_writerThread   = 0;
std::atomic<bool>  g_release {false};
unsigned           g_driveType = kDriveTypeFixed;
DumpTarget         g_lastTarget;

bool CountingWriter(void*, const DumpTarget&) {
	++g_writeCalls;
	return true;
}

bool FailingWriter(void*, const DumpTarget&) {
	++g_writeCalls;
	return false;
}

bool ThreadRecordingWriter(void*, const DumpTarget&) {
	g_writerThread = GetCurrentThreadId();
	return true;
}

void WaitForRelease() {
	while (!g_release.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}

// Blocks until released, then reports failure so the late file is removed.
bool HangingWriter(void*, const DumpTarget&) {
	++g_writeCalls;
	WaitForRelease();
	return false;
}

void CountTerminate(const DumpTarget& target, unsigned exitCode) {
	++g_terminateCalls;
	g_exitCode   = exitCode;
	g_lastTarget = target;
}

unsigned ProbedDriveType(const wchar_t*) {
	return g_driveType;
}

void Reset() {
	g_writeCalls     = 0;
	g_terminateCalls = 0;
	g_exitCode       = 0;
	g_writerThread   = 0;
	g_release        = false;
	g_driveType      = kDriveTypeFixed;
	g_lastTarget     = {};
}

DumpTarget FakeTarget() {
	DumpTarget target;
	target.process   = GetCurrentProcess();
	target.processId = GetCurrentProcessId();
	return target;
}

DumpHelperOptions HelperOptions(const std::filesystem::path& directory, DumpWriter writer) {
	DumpHelperOptions options;
	options.directory = directory;
	options.deadline  = std::chrono::milliseconds(2000);
	options.driveType = &ProbedDriveType;
	options.writeDump = writer;
	options.terminate = &CountTerminate;
	return options;
}

std::filesystem::path FreshDirectory() {
	const auto dir = std::filesystem::temp_directory_path() / (L"ol_crash_dump_test_" + std::to_wstring(GetCurrentProcessId()));
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
	return dir;
}

void Remove(const std::filesystem::path& dir) {
	std::error_code ignored;
	std::filesystem::remove_all(dir, ignored);
}

bool AnyDumpFiles(const std::filesystem::path& dir) {
	std::error_code ec;
	if (!std::filesystem::exists(dir, ec)) {
		return false;
	}
	for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
		if (entry.path().extension() == L".dmp") {
			return true;
		}
	}
	return false;
}

bool RunningUnderWine() {
	return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
}

std::filesystem::path ThisExecutable() {
	wchar_t path[MAX_PATH * 4] {};
	GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
	return path;
}

// A child process of this executable; the handle has full access so a helper can end it.
HANDLE StartChild(const std::wstring& arguments) {
	std::wstring       command = L"\"" + ThisExecutable().native() + L"\" " + arguments;
	STARTUPINFOW       startup {};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION info {};
	if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) {
		openloader::test::Fail(__FILE__, __LINE__, "could not start a child process");
	}
	CloseHandle(info.hThread);
	return info.hProcess;
}

// Wait on a process; its exit code, or a sentinel when it did not end in time.
unsigned long ExitCodeWithin(HANDLE process, DWORD milliseconds) {
	if (WaitForSingleObject(process, milliseconds) != WAIT_OBJECT_0) {
		return 0xFFFFFFF0ul;
	}
	DWORD code = 0;
	GetExitCodeProcess(process, &code);
	return code;
}

// ---- Helper side -------------------------------------------------------------------------------------------------

// The real dump is written to disk, and nothing else; ending the target is left to the seam.
void LocalCrashDump() {
	if (RunningUnderWine()) {
		std::puts("skipped under wine: its dbghelp asserts while writing a minidump of this test image");
		return;
	}
	const auto dir = FreshDirectory();
	Reset();
	DumpHelperOptions options;
	options.directory = dir / L"nested";
	options.deadline  = std::chrono::minutes(1);
	options.terminate = &CountTerminate;
	const auto file   = RunDumpHelper(FakeTarget(), options);
	CHECK(!file.empty());
	CHECK(file.parent_path() == dir / L"nested");
	CHECK(file.extension() == L".dmp");
	CHECK(std::filesystem::exists(file));
	CHECK(std::filesystem::file_size(file) > 0);
	CHECK_EQ(g_terminateCalls, 1);
	Remove(dir);
}

// The folder is a fixed local per-user one; nothing a config or plugin directory can name.
void DumpDirectory() {
	const auto folder = DefaultCrashDumpDirectory();
	CHECK(!folder.empty());
	CHECK(folder.filename() == L"crashdumps");
	CHECK(folder.parent_path().filename() == L"OpenLoader");
	CHECK(IsLocalDumpDirectory(folder));
}

// UNC, device, relative and non-fixed drives are refused: no dump is attempted and the target still ends.
void RefusesRemote() {
	for (const wchar_t* path : {L"\\\\server\\share\\dumps", L"//server/share/dumps", L"\\\\?\\UNC\\server\\share\\dumps",
	                            L"\\\\?\\C:\\dumps", L"\\\\.\\C:\\dumps", L"dumps", L"C:dumps", L"\\dumps"}) {
		CHECK(!IsLocalDumpDirectory(path));
		Reset();
		CHECK(RunDumpHelper(FakeTarget(), HelperOptions(path, &CountingWriter)).empty());
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_terminateCalls, 1);
	}
	for (const unsigned type : {0u, 1u, 2u, 4u, 5u, 6u}) {
		Reset();
		g_driveType    = type;
		const auto dir = FreshDirectory();
		CHECK(!IsLocalDumpDirectory(dir, &ProbedDriveType));
		CHECK(RunDumpHelper(FakeTarget(), HelperOptions(dir, &CountingWriter)).empty());
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_terminateCalls, 1);
		CHECK(!std::filesystem::exists(dir));
	}
	Reset();
	CHECK(IsLocalDumpDirectory(FreshDirectory(), &ProbedDriveType));
}

// A folder that cannot be created, or a writer that fails, still ends the target and leaves no file.
void UnwritableStillTerminates() {
	const auto dir = FreshDirectory();
	std::error_code ignored;
	std::filesystem::create_directories(dir, ignored);
	const auto blocker = dir / L"not_a_folder";
	{
		std::ofstream out(blocker, std::ios::binary);
		out << "x";
	}
	Reset();
	CHECK(RunDumpHelper(FakeTarget(), HelperOptions(blocker / L"under", &CountingWriter)).empty());
	CHECK_EQ(g_writeCalls, 0);
	CHECK_EQ(g_terminateCalls, 1);

	Reset();
	const auto failing = dir / L"failing";
	CHECK(RunDumpHelper(FakeTarget(), HelperOptions(failing, &FailingWriter)).empty());
	CHECK_EQ(g_writeCalls, 1);
	CHECK_EQ(g_terminateCalls, 1);
	CHECK(std::filesystem::is_empty(failing));
	Remove(dir);
}

// The dump never runs on the thread that called, and a normal dump ends the target once, with the crash exit code.
void RunsOnWorkerThread() {
	const auto dir = FreshDirectory();
	Reset();
	const auto file = RunDumpHelper(FakeTarget(), HelperOptions(dir, &ThreadRecordingWriter));
	CHECK(!file.empty());
	CHECK(std::filesystem::exists(file));
	CHECK(g_writerThread != 0);
	CHECK(g_writerThread != GetCurrentThreadId());
	CHECK_EQ(g_terminateCalls, 1);
	CHECK_EQ(g_exitCode, kCrashExitCode);
	Remove(dir);
}

// A dump that never finishes costs only the deadline: the target still ends, and the late partial file goes.
void DeadlineStillTerminates() {
	const auto dir = FreshDirectory();
	Reset();
	DumpHelperOptions options = HelperOptions(dir, &HangingWriter);
	options.deadline          = std::chrono::milliseconds(150);
	const auto started        = std::chrono::steady_clock::now();
	CHECK(RunDumpHelper(FakeTarget(), options).empty());
	const auto elapsed = std::chrono::steady_clock::now() - started;
	CHECK_EQ(g_terminateCalls, 1);
	CHECK_EQ(g_writeCalls, 1);
	CHECK(elapsed >= std::chrono::milliseconds(140));
	CHECK(elapsed < std::chrono::milliseconds(3500));
	g_release = true;
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	CHECK(!AnyDumpFiles(dir));
	Remove(dir);
}

// A component of the folder that the inspector reports as a link or junction.
const wchar_t* g_linkName = nullptr;
// What the final-path probe reports for the opened dump file; empty makes it fail.
std::wstring g_finalPath;
// The inspector or the directory creator blocks until released.
bool g_blockInspect = false;

unsigned long LinkingInspector(const wchar_t* path, void*) {
	if (g_blockInspect) {
		WaitForRelease();
		return kAttributeInvalid;
	}
	const std::filesystem::path p(path);
	if (g_linkName != nullptr && p.filename() == g_linkName) {
		return kAttributeDirectory | kAttributeReparsePoint;
	}
	return GetFileAttributesW(path);
}

bool BlockingCreateDirectory(const wchar_t*) {
	WaitForRelease();
	return false;
}

bool FakeFinalPath(void*, std::wstring& out) {
	if (g_finalPath.empty()) {
		return false;
	}
	out = g_finalPath;
	return true;
}

// Fixed except drive D, so a final path on D: reads as a non-local volume.
unsigned DriveDIsRemovable(const wchar_t* root) {
	return root[0] == L'D' ? 2u : kDriveTypeFixed;
}

// A link or junction anywhere in the folder's path refuses the dump before any file is created.
void RefusesLinkedFolder() {
	for (const wchar_t* name : {L"link", L"crashdumps"}) {
		const auto dir = FreshDirectory();
		Reset();
		g_linkName                = name;
		DumpHelperOptions options = HelperOptions(dir / L"link" / L"crashdumps", &CountingWriter);
		options.inspect           = &LinkingInspector;
		CHECK(RunDumpHelper(FakeTarget(), options).empty());
		g_linkName = nullptr;
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_terminateCalls, 1);
		CHECK(!AnyDumpFiles(dir));
		Remove(dir);
	}
	// Without a link the same folder works.
	const auto dir = FreshDirectory();
	Reset();
	DumpHelperOptions options = HelperOptions(dir / L"link" / L"crashdumps", &CountingWriter);
	options.inspect           = &LinkingInspector;
	options.finalPath         = &FakeFinalPath;
	g_finalPath               = L"\\\\?\\C:\\dumps\\x.dmp";
	CHECK(!RunDumpHelper(FakeTarget(), options).empty());
	CHECK_EQ(g_writeCalls, 1);
	g_finalPath.clear();
	Remove(dir);
}

// Where the opened file really is decides: a UNC, volume, non-fixed or unknown final path deletes the file unwritten.
void RefusesRedirectedFile() {
	CHECK(IsLocalFinalPath(L"\\\\?\\C:\\dumps\\x.dmp"));
	for (const wchar_t* path : {L"\\\\?\\UNC\\server\\share\\x.dmp", L"\\\\?\\Volume{12345678-1234-1234-1234-123456789abc}\\x.dmp",
	                            L"\\\\.\\C:\\x.dmp", L"C:\\x.dmp", L"\\\\server\\share\\x.dmp", L"\\\\?\\C:", L""}) {
		CHECK(!IsLocalFinalPath(path));
	}
	CHECK(!IsLocalFinalPath(L"\\\\?\\D:\\x.dmp", &DriveDIsRemovable));
	CHECK(IsLocalFinalPath(L"\\\\?\\E:\\x.dmp", &DriveDIsRemovable));

	struct Case {
		const wchar_t* finalPath;
		bool           refused;
	};
	for (const Case& c : {Case {L"\\\\?\\UNC\\server\\share\\dumps\\x.dmp", true}, Case {L"\\\\?\\D:\\dumps\\x.dmp", true},
	                      Case {L"\\\\?\\Volume{12345678-1234-1234-1234-123456789abc}\\x.dmp", true}, Case {L"", true},
	                      Case {L"\\\\?\\C:\\dumps\\x.dmp", false}}) {
		const auto dir = FreshDirectory();
		Reset();
		DumpHelperOptions options = HelperOptions(dir, &CountingWriter);
		options.finalPath         = &FakeFinalPath;
		options.driveType         = &DriveDIsRemovable;
		g_finalPath               = c.finalPath;
		(void)RunDumpHelper(FakeTarget(), options);
		CHECK_EQ(g_terminateCalls, 1);
		CHECK_EQ(g_writeCalls, c.refused ? 0 : 1);
		// A refused file is closed and removed: nothing is left in the folder.
		CHECK_EQ(AnyDumpFiles(dir), !c.refused);
		Remove(dir);
	}
	g_finalPath.clear();
}

// Folder work that blocks cannot keep the target alive: the deadline covers it and the target still ends.
void BlockedFolderStillTerminates() {
	for (const bool blockCreate : {true, false}) {
		const auto dir = FreshDirectory();
		Reset();
		DumpHelperOptions options = HelperOptions(dir / L"deeper", &CountingWriter);
		if (blockCreate) {
			options.createDirectory = &BlockingCreateDirectory;
		} else {
			options.inspect = &LinkingInspector;
			g_blockInspect  = true;
		}
		options.deadline   = std::chrono::milliseconds(150);
		const auto started = std::chrono::steady_clock::now();
		CHECK(RunDumpHelper(FakeTarget(), options).empty());
		const auto elapsed = std::chrono::steady_clock::now() - started;
		CHECK_EQ(g_terminateCalls, 1);
		CHECK_EQ(g_writeCalls, 0);
		CHECK(elapsed >= std::chrono::milliseconds(140));
		CHECK(elapsed < std::chrono::milliseconds(3500));
		g_release = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		g_blockInspect = false;
		// The late worker finds the caller gone and writes nothing.
		CHECK_EQ(g_writeCalls, 0);
		CHECK(!AnyDumpFiles(dir));
		Remove(dir);
	}
}

// The helper ends a real target process with the crash exit code, whether the dump worked, failed or hung.
void HelperKillsTarget() {
	struct Case {
		DumpWriter writer;
		bool       hang;
	};
	for (const Case& c : {Case {&CountingWriter, false}, Case {&FailingWriter, false}, Case {&HangingWriter, true}}) {
		const auto dir = FreshDirectory();
		Reset();
		HANDLE child = StartChild(L"--sleep");
		DumpTarget target;
		target.process   = child;
		target.processId = GetProcessId(child);
		DumpHelperOptions options = HelperOptions(dir, c.writer);
		options.terminate         = nullptr; // the real TerminateProcess
		if (c.hang) {
			options.deadline = std::chrono::milliseconds(200);
		}
		(void)RunDumpHelper(target, options);
		CHECK_EQ(ExitCodeWithin(child, 10000), static_cast<unsigned long>(kCrashExitCode));
		CloseHandle(child);
		g_release = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		Remove(dir);
	}
}

// ---- Destination checked against swaps ---------------------------------------------------------------------------

struct PinProbe {
	int  renameFailed = 0;
	int  removeFailed = 0;
	int  calls        = 0;
};
PinProbe g_pin;

// While the components are held, none of them can be renamed or removed from under the walk.
void TryToSwapComponents(const std::filesystem::path& folder) {
	++g_pin.calls;
	std::filesystem::path current = folder;
	for (int level = 0; level < 2; ++level, current = current.parent_path()) {
		if (!MoveFileW(current.c_str(), (current.native() + L"_swapped").c_str())) {
			++g_pin.renameFailed;
		} else {
			MoveFileW((current.native() + L"_swapped").c_str(), current.c_str());
		}
		if (!RemoveDirectoryW(current.c_str())) {
			++g_pin.removeFailed;
		}
	}
}

void ComponentsPinned() {
	const auto dir = FreshDirectory();
	Reset();
	g_pin                     = {};
	DumpHelperOptions options = HelperOptions(dir / L"outer" / L"inner", &CountingWriter);
	options.afterWalk         = &TryToSwapComponents;
	options.finalPath         = &FakeFinalPath;
	g_finalPath               = L"\\\\?\\C:\\dumps\\x.dmp";
	CHECK(!RunDumpHelper(FakeTarget(), options).empty());
	g_finalPath.clear();
	CHECK_EQ(g_pin.calls, 1);
	CHECK_EQ(g_pin.renameFailed, 2);
	CHECK_EQ(g_pin.removeFailed, 2);
	CHECK_EQ(g_writeCalls, 1);
	// Once the helper is done the components are free again.
	CHECK(MoveFileW((dir / L"outer").c_str(), (dir / L"outer_moved").c_str()) != FALSE);
	Remove(dir);
}


// ---- Destination: write sharing and the relative create --------------------------------------------------------

struct WriteProbe {
	int calls       = 0;
	int writeDenied = 0;
	int opened      = 0;
};
WriteProbe g_write;

// While the components are held, none of them can be opened for write: that is what attaching a reparse point takes.
void TryToOpenComponentsForWrite(const std::filesystem::path& folder) {
	++g_write.calls;
	std::filesystem::path current = folder;
	for (int level = 0; level < 2; ++level, current = current.parent_path()) {
		HANDLE handle = CreateFileW(current.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (handle == INVALID_HANDLE_VALUE) {
			if (GetLastError() == ERROR_SHARING_VIOLATION) {
				++g_write.writeDenied;
			}
		} else {
			++g_write.opened;
			CloseHandle(handle);
		}
	}
}

void ComponentsNotShareableForWrite() {
	const auto dir = FreshDirectory();
	Reset();
	g_write                   = {};
	DumpHelperOptions options = HelperOptions(dir / L"outer" / L"inner", &CountingWriter);
	options.afterWalk         = &TryToOpenComponentsForWrite;
	options.finalPath         = &FakeFinalPath;
	g_finalPath               = L"\\\\?\\C:\\dumps\\x.dmp";
	CHECK(!RunDumpHelper(FakeTarget(), options).empty());
	g_finalPath.clear();
	CHECK_EQ(g_write.calls, 1);
	CHECK_EQ(g_write.opened, 0);
	CHECK_EQ(g_write.writeDenied, 2);
	CHECK_EQ(g_writeCalls, 1);
	Remove(dir);
}

std::wstring              g_createdName;
std::filesystem::path     g_createdParent;
void*                     g_createdParentHandle = nullptr;

// Wraps the real relative create, recording what it was asked to do.
void* RecordingCreate(void* parent, const wchar_t* name) {
	g_createdParentHandle = parent;
	g_createdName         = name;
	std::wstring path(1024, L'\0');
	const DWORD  length = GetFinalPathNameByHandleW(static_cast<HANDLE>(parent), path.data(), static_cast<DWORD>(path.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
	path.resize(length < path.size() ? length : 0);
	g_createdParent = path;
	return CreateFileInDirectory(parent, name);
}

// The dump file is created relative to the held handle of the verified folder: a bare name and a directory handle,
// not the folder's path a second time.
void CreatesRelativeToFolderHandle() {
	const auto dir = FreshDirectory();
	Reset();
	g_createdName.clear();
	g_createdParentHandle     = nullptr;
	DumpHelperOptions options = HelperOptions(dir / L"outer", &CountingWriter);
	options.createFile        = &RecordingCreate;
	options.finalPath         = &FakeFinalPath;
	g_finalPath               = L"\\\\?\\C:\\dumps\\x.dmp";
	const auto file           = RunDumpHelper(FakeTarget(), options);
	g_finalPath.clear();
	CHECK(!file.empty());
	CHECK(g_createdParentHandle != nullptr);
	CHECK(!g_createdName.empty());
	CHECK(g_createdName.find_first_of(L"\\/:") == std::wstring::npos);
	CHECK(file.filename() == g_createdName);
	// The handle it was given is the verified folder itself.
	std::wstring expected = (dir / L"outer").native();
	CHECK(g_createdParent.native().size() >= expected.size());
	CHECK(_wcsicmp(g_createdParent.native().c_str() + (g_createdParent.native().size() - expected.size()), expected.c_str()) == 0
	      || _wcsicmp(g_createdParent.filename().c_str(), L"outer") == 0);
	CHECK(std::filesystem::exists(file));
	Remove(dir);
}

// The primitive resolves only against the handle: renaming the folder under an open handle does not redirect it, and
// anything that is not a single new name is refused.
void RelativeCreatePrimitive() {
	const auto dir = FreshDirectory();
	std::error_code ignored;
	std::filesystem::create_directories(dir / L"folder", ignored);
	HANDLE folder = CreateFileW((dir / L"folder").c_str(), FILE_LIST_DIRECTORY | FILE_ADD_FILE | SYNCHRONIZE,
	                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	CHECK(folder != INVALID_HANDLE_VALUE);

	HANDLE first = static_cast<HANDLE>(CreateFileInDirectory(folder, L"first.dmp"));
	CHECK(first != nullptr);
	CHECK(std::filesystem::exists(dir / L"folder" / L"first.dmp"));
	CloseHandle(first);
	// A name that already exists is refused, not opened.
	CHECK(CreateFileInDirectory(folder, L"first.dmp") == nullptr);
	CHECK(CreateFileInDirectory(folder, L"FIRST.DMP") == nullptr);
	for (const wchar_t* bad : {L"", L".", L"..", L"..\\escape.dmp", L"sub\\x.dmp", L"sub/x.dmp", L"C:\\x.dmp", L"x.dmp:stream", L"\\\\?\\C:\\x.dmp"}) {
		CHECK(CreateFileInDirectory(folder, bad) == nullptr);
	}
	CHECK(CreateFileInDirectory(nullptr, L"x.dmp") == nullptr);
	CHECK(CreateFileInDirectory(folder, nullptr) == nullptr);

	// The folder is renamed while the handle is open; the next create follows the handle, not the old path.
	CHECK(MoveFileW((dir / L"folder").c_str(), (dir / L"moved").c_str()) != FALSE);
	HANDLE second = static_cast<HANDLE>(CreateFileInDirectory(folder, L"second.dmp"));
	CHECK(second != nullptr);
	CloseHandle(second);
	CHECK(std::filesystem::exists(dir / L"moved" / L"second.dmp"));
	CHECK(!std::filesystem::exists(dir / L"folder"));
	CloseHandle(folder);
	Remove(dir);
}

// A folder that something else holds open for write cannot be held under the no-write-sharing rule: no dump is
// written, and the log says why.
std::string g_busyLine;

void RecordBusyLog(const char* line) {
	g_busyLine = line;
}

void BusyFolderIsLogged() {
	const auto dir = FreshDirectory();
	Reset();
	g_busyLine.clear();
	const auto folder = dir / L"outer";
	std::error_code error;
	std::filesystem::create_directories(folder, error);
	HANDLE other = CreateFileW(folder.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
	                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
	CHECK(other != INVALID_HANDLE_VALUE);
	DumpHelperOptions options = HelperOptions(folder, &CountingWriter);
	options.log               = &RecordBusyLog;
	CHECK(RunDumpHelper(FakeTarget(), options).empty());
	CHECK_EQ(g_writeCalls, 0);
	CHECK(g_busyLine.find("OL-DUMP-FOLDER-BUSY") != std::string::npos);
	if (other != INVALID_HANDLE_VALUE) CloseHandle(other);
	Remove(dir);
}

int  g_logCalls = 0;
bool g_logSaid  = false;

void RecordLog(const char* line) {
	++g_logCalls;
	g_logSaid = std::string(line).find("OL-DUMP-LEFT-IN-PLACE") != std::string::npos;
}

bool DispositionFails(void*) {
	return false;
}

// A file that cannot be removed through its own handle is left and logged; it is never removed by path again.
void CleanupOnlyThroughHandle() {
	// Refused destination.
	{
		const auto dir = FreshDirectory();
		Reset();
		g_logCalls                = 0;
		g_logSaid                 = false;
		DumpHelperOptions options = HelperOptions(dir, &CountingWriter);
		options.finalPath         = &FakeFinalPath;
		options.setDisposition    = &DispositionFails;
		options.log               = &RecordLog;
		g_finalPath               = L"\\\\?\\UNC\\server\\share\\x.dmp";
		CHECK(RunDumpHelper(FakeTarget(), options).empty());
		g_finalPath.clear();
		CHECK_EQ(g_writeCalls, 0);
		CHECK_EQ(g_terminateCalls, 1);
		CHECK(AnyDumpFiles(dir));
		CHECK_EQ(g_logCalls, 1);
		CHECK(g_logSaid);
		Remove(dir);
	}
	// Failed write.
	{
		const auto dir = FreshDirectory();
		Reset();
		g_logCalls                = 0;
		g_logSaid                 = false;
		DumpHelperOptions options = HelperOptions(dir, &FailingWriter);
		options.setDisposition    = &DispositionFails;
		options.log               = &RecordLog;
		CHECK(RunDumpHelper(FakeTarget(), options).empty());
		CHECK_EQ(g_terminateCalls, 1);
		CHECK(AnyDumpFiles(dir));
		CHECK(g_logSaid);
		Remove(dir);
	}
}

// ---- Faulting-process side ---------------------------------------------------------------------------------------

int          g_spawnCalls = 0;
HANDLE       g_spawnEvent = nullptr;
DumpTarget   g_spawnRequest;
std::wstring g_spawnPath;
int          g_endCalls = 0;

void CountEnd() {
	++g_endCalls;
}

void* SpawnFails(const DumpTarget&, const std::filesystem::path&) {
	++g_spawnCalls;
	return nullptr;
}

void* SpawnRecording(const DumpTarget& request, const std::filesystem::path& path) {
	++g_spawnCalls;
	g_spawnRequest = request;
	g_spawnPath    = path.native();
	return g_spawnEvent;
}

void* SpawnHangs(const DumpTarget&, const std::filesystem::path&) {
	++g_spawnCalls;
	WaitForRelease();
	return nullptr;
}

CrashDumpOptions EndOptions(HelperSpawner spawn) {
	CrashDumpOptions options;
	options.helperPath = L"helper-that-does-not-exist.exe";
	options.timeout    = std::chrono::milliseconds(250);
	options.spawn      = spawn;
	options.endProcess = &CountEnd;
	return options;
}

void ResetEnd() {
	Reset();
	g_spawnCalls   = 0;
	g_endCalls     = 0;
	g_spawnRequest = {};
	g_spawnPath.clear();
	if (g_spawnEvent != nullptr) {
		CloseHandle(g_spawnEvent);
	}
	g_spawnEvent = nullptr;
}

// A helper that cannot be launched: the process ends at once, with no dump and no wait.
void EndWhenSpawnFails() {
	ResetEnd();
	CrashDumpOptions options = EndOptions(&SpawnFails);
	options.timeout          = std::chrono::seconds(30);
	const auto started       = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(options);
	CHECK_EQ(g_endCalls, 1);
	CHECK_EQ(g_spawnCalls, 1);
	CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
}

// The helper is handed what it needs to dump the faulting thread, and a helper that is done ends the wait.
void EndWhenHelperExits() {
	ResetEnd();
	g_spawnEvent = CreateEventW(nullptr, TRUE, TRUE, nullptr); // already signaled: the helper has exited
	CrashDumpOptions options = EndOptions(&SpawnRecording);
	options.timeout          = std::chrono::seconds(30);
	options.threadId         = 4242;
	options.exceptionPointers = 0x1234560;
	const auto started       = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(options);
	CHECK_EQ(g_endCalls, 1);
	CHECK_EQ(g_spawnCalls, 1);
	CHECK_EQ(g_spawnRequest.threadId, 4242ul);
	CHECK_EQ(g_spawnRequest.exceptionPointers, uintptr_t {0x1234560});
	CHECK_EQ(g_spawnRequest.processId, GetCurrentProcessId());
	CHECK(g_spawnPath == L"helper-that-does-not-exist.exe");
	CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
	g_spawnEvent = nullptr; // closed by the wait
}

// A helper that hangs costs only the bound: the process ends anyway.
void EndWhenHelperHangs() {
	ResetEnd();
	g_spawnEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); // never signaled
	const auto started = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(EndOptions(&SpawnRecording));
	const auto elapsed = std::chrono::steady_clock::now() - started;
	CHECK_EQ(g_endCalls, 1);
	CHECK(elapsed >= std::chrono::milliseconds(240));
	CHECK(elapsed < std::chrono::milliseconds(3500));
	g_spawnEvent = nullptr;
}

// Even launching the helper may block; the bound covers that too.
void EndWhenSpawnBlocks() {
	ResetEnd();
	const auto started = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(EndOptions(&SpawnHangs));
	const auto elapsed = std::chrono::steady_clock::now() - started;
	CHECK_EQ(g_endCalls, 1);
	CHECK(elapsed >= std::chrono::milliseconds(240));
	CHECK(elapsed < std::chrono::milliseconds(3500));
	g_release = true;
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

// A helper that is missing from disk is a spawn failure, not a hang: the real spawn path fails and the process ends.
void EndWhenHelperMissing() {
	ResetEnd();
	CrashDumpOptions options;
	options.helperPath = std::filesystem::temp_directory_path() / L"no_such_dump_helper.exe";
	options.timeout    = std::chrono::seconds(30);
	options.endProcess = &CountEnd;
	const auto started = std::chrono::steady_clock::now();
	EndProcessWithLocalCrashDump(options);
	CHECK_EQ(g_endCalls, 1);
	CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
}


int                   g_lookupCalls = 0;
unsigned long         g_lookupThread = 0;
std::filesystem::path g_lookupResult;

std::filesystem::path CountingLookup() {
	++g_lookupCalls;
	g_lookupThread = GetCurrentThreadId();
	return g_lookupResult;
}

// The helper's location is found when the core starts; the fault path uses it and looks nothing up.
void EndUsesPreparedHelper() {
	ResetEnd();
	g_lookupCalls  = 0;
	g_lookupResult = L"prepared-helper.exe";
	PrepareCrashDump(&CountingLookup);
	CHECK_EQ(g_lookupCalls, 1);
	CHECK_EQ(g_lookupThread, GetCurrentThreadId());

	g_spawnEvent = CreateEventW(nullptr, TRUE, TRUE, nullptr);
	CrashDumpOptions options;
	options.timeout    = std::chrono::seconds(30);
	options.spawn      = &SpawnRecording;
	options.endProcess = &CountEnd;
	EndProcessWithLocalCrashDump(options);
	CHECK_EQ(g_endCalls, 1);
	CHECK_EQ(g_spawnCalls, 1);
	CHECK(g_spawnPath == L"prepared-helper.exe");
	// Not once from the fault path.
	CHECK_EQ(g_lookupCalls, 1);
	g_spawnEvent = nullptr;

	// Nothing prepared: no lookup to fall back on, so no spawn and the process still ends.
	ResetEnd();
	g_lookupResult = std::filesystem::path();
	PrepareCrashDump(&CountingLookup);
	CHECK_EQ(g_lookupCalls, 2);
	EndProcessWithLocalCrashDump(options);
	CHECK_EQ(g_endCalls, 1);
	CHECK_EQ(g_spawnCalls, 0);
	CHECK_EQ(g_lookupCalls, 2);
}

// The helper this test runs as: reports what its inherited process handle allows, to the file the parent named. The
// parent's own handle to an event and the address of a value in its memory come in the environment.
int RightsProbeChild(int argc, char** argv) {
	HANDLE process = nullptr;
	for (int i = 1; i + 1 < argc; ++i) {
		if (std::string(argv[i]) == "--process") {
			process = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(std::strtoull(argv[i + 1], nullptr, 10)));
		}
	}
	const auto number = [](const wchar_t* name) {
		wchar_t text[64] {};
		return GetEnvironmentVariableW(name, text, static_cast<DWORD>(std::size(text))) != 0 ? static_cast<uintptr_t>(std::wcstoull(text, nullptr, 10)) : uintptr_t {0};
	};
	HANDLE      event   = reinterpret_cast<HANDLE>(number(L"OL_TEST_PROBE_EVENT"));
	const void* address = reinterpret_cast<const void*>(number(L"OL_TEST_PROBE_ADDRESS"));
	wchar_t     path[MAX_PATH * 2] {};
	if (process == nullptr || GetEnvironmentVariableW(L"OL_TEST_RIGHTS_FILE", path, static_cast<DWORD>(std::size(path))) == 0) {
		return 3;
	}
	// Copying a handle out of the game process needs PROCESS_DUP_HANDLE on the handle to it.
	HANDLE     copy         = nullptr;
	const bool canDuplicate = DuplicateHandle(process, event, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS) != FALSE;
	if (canDuplicate) {
		CloseHandle(copy);
	}
	int        value   = 0;
	SIZE_T     read    = 0;
	const bool canRead = ReadProcessMemory(process, address, &value, sizeof(value), &read) != FALSE && read == sizeof(value) && value == 0x5A5A;
	const bool canQuery = GetProcessId(process) != 0;
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out << "dup=" << canDuplicate << " read=" << canRead << " query=" << canQuery << "\n";
	return 0;
}

volatile int g_probeValue = 0x5A5A;

// The handle the helper inherits can query and read the faulting process, and cannot copy handles out of it.
void HelperHandleRights() {
	ResetEnd();
	g_spawnEvent = nullptr;
	const auto result = std::filesystem::temp_directory_path() / (L"ol_rights_" + std::to_wstring(GetCurrentProcessId()) + L".txt");
	std::error_code ignored;
	std::filesystem::remove(result, ignored);
	SetEnvironmentVariableW(L"OL_TEST_RIGHTS_FILE", result.c_str());
	HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	SetEnvironmentVariableW(L"OL_TEST_PROBE_EVENT", std::to_wstring(reinterpret_cast<uintptr_t>(event)).c_str());
	SetEnvironmentVariableW(L"OL_TEST_PROBE_ADDRESS", std::to_wstring(reinterpret_cast<uintptr_t>(&g_probeValue)).c_str());

	CrashDumpOptions options;
	options.helperPath = ThisExecutable();
	options.timeout    = std::chrono::seconds(60);
	options.endProcess = &CountEnd;
	EndProcessWithLocalCrashDump(options); // the real spawn: this very executable stands in for the helper
	CHECK_EQ(g_endCalls, 1);
	std::ifstream in(result, std::ios::binary);
	std::string   line;
	std::getline(in, line);
	CHECK(line == "dup=0 read=1 query=1");
	CloseHandle(event);
	std::filesystem::remove(result, ignored);
}

// The whole thing for real: a child takes the fault path with the real helper executable and must be gone with the
// crash exit code, quickly, whatever the dump did (the dump itself is skipped by wine's dbghelp).
void EndToEnd() {
	ResetEnd();
	const std::wstring helper = OL_DUMP_HELPER_PATH;
	const auto started = std::chrono::steady_clock::now();
	HANDLE child = StartChild(L"--fault-child \"" + helper + L"\"");
	const unsigned long code = ExitCodeWithin(child, 60000);
	CHECK_EQ(code, static_cast<unsigned long>(kCrashExitCode));
	CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(60));
	// Clean up whatever dump the child's helper left in the real per-user folder.
	const std::wstring tail = L"-" + std::to_wstring(GetProcessId(child)) + L".dmp";
	std::error_code ec;
	for (const auto& entry : std::filesystem::directory_iterator(DefaultCrashDumpDirectory(), ec)) {
		const std::wstring name = entry.path().filename().native();
		if (name.size() > tail.size() && name.compare(name.size() - tail.size(), tail.size(), tail) == 0) {
			std::filesystem::remove(entry.path(), ec);
		}
	}
	CloseHandle(child);
}

}

int main(int argc, char** argv) {
	openloader::test::DisableErrorDialogs();
	if (argc > 1 && std::string(argv[1]) == "--sleep") {
		Sleep(INFINITE);
		return 0;
	}
	if (argc > 1 && std::string(argv[1]) == "--write-dump") {
		// Started by the real spawn path with this executable standing in for the helper (HelperHandleRights).
		return RightsProbeChild(argc, argv);
	}
	if (argc > 2 && std::string(argv[1]) == "--fault-child") {
		CrashDumpOptions options;
		options.helperPath = std::filesystem::path(argv[2]);
		options.timeout    = std::chrono::seconds(30);
		EndProcessWithLocalCrashDump(options);
		return 1; // not reached: the process ends itself
	}
	const std::map<std::string, void (*)()> scenarios = {
	    {"local_dump", LocalCrashDump},
	    {"directory", DumpDirectory},
	    {"refuses_remote", RefusesRemote},
	    {"unwritable", UnwritableStillTerminates},
	    {"worker_thread", RunsOnWorkerThread},
	    {"deadline", DeadlineStillTerminates},
	    {"linked_folder", RefusesLinkedFolder},
	    {"redirected_file", RefusesRedirectedFile},
	    {"blocked_folder", BlockedFolderStillTerminates},
	    {"components_pinned", ComponentsPinned},
	    {"cleanup_through_handle", CleanupOnlyThroughHandle},
	    {"components_no_write_share", ComponentsNotShareableForWrite},
	    {"busy_folder_is_logged", BusyFolderIsLogged},
	    {"creates_relative", CreatesRelativeToFolderHandle},
	    {"relative_create_primitive", RelativeCreatePrimitive},
	    {"helper_kills_target", HelperKillsTarget},
	    {"end_spawn_fails", EndWhenSpawnFails},
	    {"end_helper_exits", EndWhenHelperExits},
	    {"end_helper_hangs", EndWhenHelperHangs},
	    {"end_spawn_blocks", EndWhenSpawnBlocks},
	    {"end_helper_missing", EndWhenHelperMissing},
	    {"end_prepared_helper", EndUsesPreparedHelper},
	    {"helper_handle_rights", HelperHandleRights},
	    {"end_to_end", EndToEnd},
	};
	if (argc > 1) {
		const auto scenario = scenarios.find(argv[1]);
		if (scenario == scenarios.end()) {
			std::fprintf(stderr, "unknown scenario '%s'\n", argv[1]);
			return 2;
		}
		scenario->second();
	} else {
		for (const auto& [name, run] : scenarios) {
			std::fprintf(stderr, "%s\n", name.c_str());
			run();
		}
	}
	std::puts("ol_core crash dump tests passed");
	return 0;
}
