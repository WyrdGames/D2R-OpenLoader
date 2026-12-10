#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <shlobj.h>

#include <openloader/core/crash_dump.h>

#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace openloader::core {

namespace {

constexpr UINT kCrashExitCode = 0xD2F0;

std::wstring DumpFileName() {
	SYSTEMTIME now {};
	GetSystemTime(&now);
	wchar_t name[96] {};
	std::swprintf(name, std::size(name), L"openloader-crash-%04u%02u%02u-%02u%02u%02u-%lu.dmp", now.wYear, now.wMonth, now.wDay,
	              now.wHour, now.wMinute, now.wSecond, GetCurrentProcessId());
	return name;
}

bool WriteMiniDump(void* fileHandle) {
	return MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), static_cast<HANDLE>(fileHandle),
	                         static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory), nullptr, nullptr,
	                         nullptr) != FALSE;
}

void EndThisProcess() {
	TerminateProcess(GetCurrentProcess(), kCrashExitCode);
}

// Shared with the helper thread, which may outlive a timed-out wait.
struct DumpJob {
	std::mutex              mutex;
	std::condition_variable done;
	bool                    finished  = false;
	bool                    abandoned = false; // the caller stopped waiting
	std::filesystem::path   result;
};

unsigned long ProbeAttributes(const CrashDumpOptions& options, const std::filesystem::path& path) {
	return options.attributes != nullptr ? options.attributes(path.c_str()) : GetFileAttributesW(path.c_str());
}

bool MakeDirectory(const CrashDumpOptions& options, const std::filesystem::path& path) {
	return options.createDirectory != nullptr ? options.createDirectory(path.c_str()) : CreateDirectoryW(path.c_str(), nullptr) != FALSE;
}

bool ProbeFinalPath(const CrashDumpOptions& options, void* handle, std::wstring& out) {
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

// Closes the handle and removes the very file it opened, so a redirected path cannot make the delete land elsewhere.
void DiscardDumpFile(HANDLE handle, const std::filesystem::path& file) {
	FILE_DISPOSITION_INFO info {};
	info.DeleteFile = TRUE;
	const bool marked = SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info)) != FALSE;
	CloseHandle(handle);
	if (!marked) {
		DeleteFileW(file.c_str());
	}
}

// Walks the folder from its drive root one component at a time, creating what is missing. A component that is a link,
// a junction or not a directory refuses the whole folder.
bool PrepareDumpDirectory(const CrashDumpOptions& options, const std::filesystem::path& folder) {
	const std::filesystem::path root = folder.root_path();
	std::filesystem::path       current = root;
	for (const auto& part : folder.relative_path()) {
		if (part.empty() || part == L"." || part == L"..") {
			return false;
		}
		current /= part;
		unsigned long attributes = ProbeAttributes(options, current);
		if (attributes == kAttributeInvalid) {
			// Somebody else may make it between the probe and the create; the probe below decides.
			(void)MakeDirectory(options, current);
			attributes = ProbeAttributes(options, current);
		}
		if (attributes == kAttributeInvalid || (attributes & kAttributeReparsePoint) != 0 || (attributes & kAttributeDirectory) == 0) {
			return false;
		}
	}
	return true;
}

bool Abandoned(const std::shared_ptr<DumpJob>& job) {
	std::lock_guard lock(job->mutex);
	return job->abandoned;
}

// Everything that touches the file system. Runs on the helper thread; returns the dump's path or empty.
std::filesystem::path WriteDumpOnHelper(const CrashDumpOptions& options, const std::shared_ptr<DumpJob>& job) {
	const std::filesystem::path folder = options.directory.empty() ? DefaultCrashDumpDirectory() : options.directory;
	if (folder.empty() || !IsLocalDumpDirectory(folder, options.driveType) || !PrepareDumpDirectory(options, folder) || Abandoned(job)) {
		return {};
	}
	const std::filesystem::path file = folder / DumpFileName();
	const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return {};
	}
	// The folder looked local, but a link swapped in meanwhile could still have sent the file elsewhere: check where it is.
	std::wstring finalPath;
	if (!ProbeFinalPath(options, handle, finalPath) || !IsLocalFinalPath(finalPath, options.driveType) || Abandoned(job)) {
		DiscardDumpFile(handle, file);
		return {};
	}
	const DumpWriter writer = options.writeDump != nullptr ? options.writeDump : &WriteMiniDump;
	const bool       ok     = writer(handle);
	if (!ok) {
		DiscardDumpFile(handle, file);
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

std::filesystem::path WriteLocalCrashDump(const CrashDumpOptions& options) noexcept {
	try {
		const auto job = std::make_shared<DumpJob>();
		try {
			// MiniDumpWriteDump suspends the other threads, so it must not run on the faulting one; neither may anything
			// else that can block, so the helper does the folder lookup, directory creation and file open too.
			std::thread([job, options] {
				std::filesystem::path file;
				try {
					file = WriteDumpOnHelper(options, job);
				} catch (...) {
				}
				std::lock_guard lock(job->mutex);
				job->result   = std::move(file);
				job->finished = true;
				job->done.notify_all();
			}).detach();
		} catch (...) {
			return {};
		}
		std::unique_lock lock(job->mutex);
		if (!job->done.wait_for(lock, options.timeout, [&] { return job->finished; })) {
			job->abandoned = true;
			return {};
		}
		return job->result;
	} catch (...) {
		return {};
	}
}

void EndProcessWithLocalCrashDump(const CrashDumpOptions& options) noexcept {
	try {
		(void)WriteLocalCrashDump(options);
	} catch (...) {
	}
	// Whatever the dump did, or failed to do, the process ends here.
	const ProcessEnder end = options.endProcess != nullptr ? options.endProcess : &EndThisProcess;
	end();
}

}
