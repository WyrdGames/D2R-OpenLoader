#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <shlobj.h>

#include <openloader/core/crash_dump.h>

#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openloader::core {

namespace {

std::wstring DumpFileName(unsigned long processId) {
	SYSTEMTIME now {};
	GetSystemTime(&now);
	wchar_t name[96] {};
	std::swprintf(name, std::size(name), L"openloader-crash-%04u%02u%02u-%02u%02u%02u-%lu.dmp", now.wYear, now.wMonth, now.wDay,
	              now.wHour, now.wMinute, now.wSecond, processId);
	return name;
}

bool WriteMiniDump(void* fileHandle, const DumpTarget& target) {
	MINIDUMP_EXCEPTION_INFORMATION exception {};
	if (target.exceptionPointers != 0 && target.threadId != 0) {
		exception.ThreadId          = target.threadId;
		exception.ExceptionPointers = reinterpret_cast<PEXCEPTION_POINTERS>(target.exceptionPointers);
		exception.ClientPointers    = TRUE; // the pointers are in the target's address space
	}
	return MiniDumpWriteDump(static_cast<HANDLE>(target.process), target.processId, static_cast<HANDLE>(fileHandle),
	                         static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
	                         exception.ThreadId != 0 ? &exception : nullptr, nullptr, nullptr) != FALSE;
}

void EndTarget(const DumpTarget& target, const DumpHelperOptions& options) {
	if (options.terminate != nullptr) {
		options.terminate(target, kCrashExitCode);
		return;
	}
	TerminateProcess(static_cast<HANDLE>(target.process), kCrashExitCode);
}

// Shared with the worker thread, which may outlive a timed-out wait.
struct DumpJob {
	std::mutex              mutex;
	std::condition_variable done;
	bool                    finished  = false;
	bool                    abandoned = false; // the caller stopped waiting
	std::filesystem::path   result;
};

bool MakeDirectory(const DumpHelperOptions& options, const std::filesystem::path& path) {
	return options.createDirectory != nullptr ? options.createDirectory(path.c_str()) : CreateDirectoryW(path.c_str(), nullptr) != FALSE;
}

bool ProbeFinalPath(const DumpHelperOptions& options, void* handle, std::wstring& out) {
	if (options.finalPath != nullptr) {
		return options.finalPath(handle, out);
	}
	std::wstring buffer(1024, L'\0');
	for (int attempt = 0; attempt < 2; ++attempt) {
		const DWORD length = GetFinalPathNameByHandleW(static_cast<HANDLE>(handle), buffer.data(), static_cast<DWORD>(buffer.size()),
		                                               FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
		if (length == 0) {
			return false;
		}
		if (length < buffer.size()) {
			buffer.resize(length);
			out = std::move(buffer);
			return true;
		}
		buffer.assign(static_cast<size_t>(length) + 1, L'\0');
	}
	return false;
}

void Log(const DumpHelperOptions& options, const char* line) {
	if (options.log != nullptr) {
		options.log(line);
	} else {
		OutputDebugStringA(line);
	}
}

// Closes the handle after marking the very file it opened for deletion, so a redirected path cannot make the delete
// land elsewhere. If that fails the file stays: the path is never resolved a second time to try again.
void DiscardDumpFile(HANDLE handle, const DumpHelperOptions& options) {
	bool marked = false;
	if (options.setDisposition != nullptr) {
		marked = options.setDisposition(handle);
	} else {
		FILE_DISPOSITION_INFO info {};
		info.DeleteFile = TRUE;
		marked          = SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info)) != FALSE;
	}
	CloseHandle(handle);
	if (!marked) {
		Log(options, "OL-DUMP-LEFT-IN-PLACE a refused or failed crash dump file could not be removed through its handle");
	}
}

// Every component of the folder, held open until the dump file exists and has been checked.
class HeldDirectories {
public:
	HeldDirectories() = default;
	HeldDirectories(const HeldDirectories&) = delete;
	HeldDirectories& operator=(const HeldDirectories&) = delete;
	~HeldDirectories() {
		for (HANDLE handle : handles_) {
			CloseHandle(handle);
		}
	}
	void Add(HANDLE handle) { handles_.push_back(handle); }

private:
	std::vector<HANDLE> handles_;
};

// A link or junction is opened as itself (not followed). No FILE_SHARE_DELETE: while the handle is open the component
// cannot be renamed, replaced or removed, so what was checked is still what the path means.
HANDLE OpenDirectoryHandle(const std::filesystem::path& path) {
	return CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
	                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

unsigned long HandleAttributes(const DumpHelperOptions& options, const std::filesystem::path& path, HANDLE handle) {
	if (options.inspect != nullptr) {
		return options.inspect(path.c_str(), handle);
	}
	FILE_ATTRIBUTE_TAG_INFO info {};
	if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info))) {
		return kAttributeInvalid;
	}
	return info.FileAttributes;
}

// Walks the folder from its drive root one component at a time, creating what is missing and keeping each component
// open. A component that is a link, a junction or not a directory refuses the whole folder.
bool OpenDirectoryChain(const DumpHelperOptions& options, const std::filesystem::path& folder, HeldDirectories& held) {
	std::filesystem::path current = folder.root_path();
	for (const auto& part : folder.relative_path()) {
		if (part.empty() || part == L"." || part == L"..") {
			return false;
		}
		current /= part;
		HANDLE handle = OpenDirectoryHandle(current);
		if (handle == INVALID_HANDLE_VALUE) {
			const DWORD error = GetLastError();
			if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
				return false;
			}
			// Somebody else may make it between the open and the create; the open below decides.
			(void)MakeDirectory(options, current);
			handle = OpenDirectoryHandle(current);
			if (handle == INVALID_HANDLE_VALUE) {
				return false;
			}
		}
		const unsigned long attributes = HandleAttributes(options, current, handle);
		if (attributes == kAttributeInvalid || (attributes & kAttributeReparsePoint) != 0 || (attributes & kAttributeDirectory) == 0) {
			CloseHandle(handle);
			return false;
		}
		held.Add(handle);
	}
	return true;
}

bool Abandoned(const std::shared_ptr<DumpJob>& job) {
	std::lock_guard lock(job->mutex);
	return job->abandoned;
}

// Everything that touches the file system. Runs on the worker thread; returns the dump's path or empty.
std::filesystem::path WriteDumpOnWorker(const DumpTarget& target, const DumpHelperOptions& options, const std::shared_ptr<DumpJob>& job) {
	const std::filesystem::path folder = options.directory.empty() ? DefaultCrashDumpDirectory() : options.directory;
	if (folder.empty() || !IsLocalDumpDirectory(folder, options.driveType)) {
		return {};
	}
	HeldDirectories held;
	if (!OpenDirectoryChain(options, folder, held) || Abandoned(job)) {
		return {};
	}
	if (options.afterWalk != nullptr) {
		options.afterWalk(folder);
	}
	const std::filesystem::path file = folder / DumpFileName(target.processId);
	const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return {};
	}
	// The components are still held, so the path cannot have changed meaning; check where the file really is anyway.
	std::wstring finalPath;
	if (!ProbeFinalPath(options, handle, finalPath) || !IsLocalFinalPath(finalPath, options.driveType) || Abandoned(job)) {
		DiscardDumpFile(handle, options);
		return {};
	}
	const DumpWriter writer = options.writeDump != nullptr ? options.writeDump : &WriteMiniDump;
	const bool       ok     = writer(handle, target) && !Abandoned(job);
	if (!ok) {
		DiscardDumpFile(handle, options);
		return {};
	}
	CloseHandle(handle);
	return file;
}

}

std::filesystem::path DefaultCrashDumpDirectory() {
	PWSTR known = nullptr;
	if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &known)) || known == nullptr) {
		CoTaskMemFree(known);
		return {};
	}
	std::filesystem::path local(known);
	CoTaskMemFree(known);
	return local / L"OpenLoader" / L"crashdumps";
}

bool IsLocalDumpDirectory(const std::filesystem::path& directory, DriveTypeProbe driveType) noexcept {
	try {
		const std::wstring text = directory.native();
		// Drive-letter roots only: no UNC, device or relative paths.
		if (text.size() < 3 || text[1] != L':' || !((text[0] >= L'A' && text[0] <= L'Z') || (text[0] >= L'a' && text[0] <= L'z'))
		    || (text[2] != L'\\' && text[2] != L'/')) {
			return false;
		}
		const std::wstring root = text.substr(0, 2) + L"\\";
		const unsigned     type = driveType != nullptr ? driveType(root.c_str()) : GetDriveTypeW(root.c_str());
		return type == kDriveTypeFixed;
	} catch (...) {
		return false;
	}
}

bool IsLocalFinalPath(const std::wstring& finalPath, DriveTypeProbe driveType) noexcept {
	try {
		// GetFinalPathNameByHandleW with a DOS volume name gives \\?\X:\...; \\?\UNC\..., \\?\Volume{...} and the rest are not local drives.
		if (finalPath.size() < 7 || finalPath.compare(0, 4, L"\\\\?\\") != 0) {
			return false;
		}
		const wchar_t letter = finalPath[4];
		if (!((letter >= L'A' && letter <= L'Z') || (letter >= L'a' && letter <= L'z')) || finalPath[5] != L':' || finalPath[6] != L'\\') {
			return false;
		}
		const std::wstring root = std::wstring(1, letter) + L":\\";
		const unsigned     type = driveType != nullptr ? driveType(root.c_str()) : GetDriveTypeW(root.c_str());
		return type == kDriveTypeFixed;
	} catch (...) {
		return false;
	}
}

std::filesystem::path RunDumpHelper(const DumpTarget& target, const DumpHelperOptions& options) noexcept {
	std::filesystem::path result;
	bool                  timedOut = false;
	std::shared_ptr<DumpJob> job;
	try {
		job = std::make_shared<DumpJob>();
		// MiniDumpWriteDump suspends the target's threads; this process is not one of them. The worker keeps the
		// deadline enforceable even if a file system call hangs.
		std::thread([job, target, options] {
			std::filesystem::path file;
			try {
				file = WriteDumpOnWorker(target, options, job);
			} catch (...) {
			}
			std::lock_guard lock(job->mutex);
			job->result   = std::move(file);
			job->finished = true;
			job->done.notify_all();
		}).detach();
		std::unique_lock lock(job->mutex);
		if (job->done.wait_for(lock, options.deadline, [&] { return job->finished; })) {
			result = job->result;
		} else {
			job->abandoned = true;
			timedOut       = true;
		}
	} catch (...) {
	}
	// Whatever the dump did, or failed to do, the target ends here.
	try {
		EndTarget(target, options);
	} catch (...) {
	}
	if (timedOut && job) {
		// With the target gone the writer returns; give the worker a moment to remove a partial file.
		try {
			std::unique_lock lock(job->mutex);
			(void)job->done.wait_for(lock, std::chrono::seconds(2), [&] { return job->finished; });
		} catch (...) {
		}
	}
	return result;
}

namespace {

bool ParseNumber(const wchar_t* text, unsigned long long& out) {
	if (text == nullptr || *text == L'\0') {
		return false;
	}
	wchar_t* end = nullptr;
	out          = std::wcstoull(text, &end, 10);
	return end != nullptr && *end == L'\0';
}

}

int DumpHelperMain(int argc, wchar_t** argv) noexcept {
	DumpTarget target;
	bool       write = false;
	for (int i = 1; i < argc; ++i) {
		const std::wstring arg = argv[i];
		unsigned long long value = 0;
		if (arg == L"--write-dump") {
			write = true;
		} else if (i + 1 < argc && (arg == L"--process" || arg == L"--thread" || arg == L"--exception") && ParseNumber(argv[i + 1], value)) {
			if (arg == L"--process") {
				target.process = reinterpret_cast<void*>(static_cast<uintptr_t>(value));
			} else if (arg == L"--thread") {
				target.threadId = static_cast<unsigned long>(value);
			} else {
				target.exceptionPointers = static_cast<uintptr_t>(value);
			}
			++i;
		} else {
			return 2;
		}
	}
	if (!write || target.process == nullptr) {
		return 2;
	}
	target.processId = GetProcessId(static_cast<HANDLE>(target.process));
	(void)RunDumpHelper(target);
	return 0;
}

}
