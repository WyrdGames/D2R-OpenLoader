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
	bool                    finished = false;
	bool                    written  = false;
};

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

std::filesystem::path WriteLocalCrashDump(const CrashDumpOptions& options) noexcept {
	try {
		const std::filesystem::path folder = options.directory.empty() ? DefaultCrashDumpDirectory() : options.directory;
		if (folder.empty() || !IsLocalDumpDirectory(folder, options.driveType)) {
			return {};
		}
		std::error_code ignored;
		std::filesystem::create_directories(folder, ignored);
		const std::filesystem::path file = folder / DumpFileName();
		const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle == INVALID_HANDLE_VALUE) {
			return {};
		}
		const DumpWriter writer = options.writeDump != nullptr ? options.writeDump : &WriteMiniDump;
		const auto       job    = std::make_shared<DumpJob>();
		try {
			// MiniDumpWriteDump suspends the other threads, so it must not run on the faulting one.
			std::thread([job, writer, handle, file] {
				const bool ok = writer(handle);
				CloseHandle(handle);
				if (!ok) {
					DeleteFileW(file.c_str());
				}
				std::lock_guard lock(job->mutex);
				job->written  = ok;
				job->finished = true;
				job->done.notify_all();
			}).detach();
		} catch (...) {
			CloseHandle(handle);
			DeleteFileW(file.c_str());
			return {};
		}
		std::unique_lock lock(job->mutex);
		if (!job->done.wait_for(lock, options.timeout, [&] { return job->finished; }) || !job->written) {
			return {};
		}
		return file;
	} catch (...) {
		return {};
	}
}

void EndProcessWithLocalCrashDump(const CrashDumpOptions& options) noexcept {
	(void)WriteLocalCrashDump(options);
	const ProcessEnder end = options.endProcess != nullptr ? options.endProcess : &EndThisProcess;
	end();
}

}
