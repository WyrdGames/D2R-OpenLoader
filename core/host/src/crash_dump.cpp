#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>

#include <openloader/core/crash_dump.h>

#include <cstdio>
#include <ctime>
#include <string>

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

}

std::filesystem::path WriteLocalCrashDump(const std::filesystem::path& directory) noexcept {
	try {
		std::filesystem::path folder = directory.empty() ? std::filesystem::current_path() : directory;
		std::error_code       ignored;
		std::filesystem::create_directories(folder, ignored);
		const std::filesystem::path file = folder / DumpFileName();
		const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle == INVALID_HANDLE_VALUE) {
			return {};
		}
		const BOOL written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), handle,
		                                       static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
		                                       nullptr, nullptr, nullptr);
		CloseHandle(handle);
		if (!written) {
			DeleteFileW(file.c_str());
			return {};
		}
		return file;
	} catch (...) {
		return {};
	}
}

void EndProcessWithLocalCrashDump(const std::filesystem::path& directory) noexcept {
	(void)WriteLocalCrashDump(directory);
	TerminateProcess(GetCurrentProcess(), kCrashExitCode);
}

}
