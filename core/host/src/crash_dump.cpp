#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/crash_dump.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace openloader::core {

namespace {

// The inherited handle carries the access the dump and the final kill need, and nothing that lets the helper (or anything
// that reaches its handle) copy handles out of the game process.
static_assert((kHelperProcessAccess & PROCESS_DUP_HANDLE) == 0, "the helper's handle must not allow duplicating handles");
static_assert(kHelperProcessAccess == (PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_TERMINATE), "kHelperProcessAccess drifted");

// Found once, at core startup. The fault path only reads it: looking a module up from the faulting thread can wait on the
// loader lock, which the faulting thread or another one may hold for good.
std::mutex            g_preparedMutex;
std::filesystem::path g_preparedHelper;

void EndThisProcess() {
	TerminateProcess(GetCurrentProcess(), kCrashExitCode);
}

// The helper ships next to the module this code is in.
std::filesystem::path DefaultHelperPath() {
	HMODULE module = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        reinterpret_cast<LPCWSTR>(&DefaultHelperPath), &module)) {
		return {};
	}
	std::wstring path(MAX_PATH, L'\0');
	for (;;) {
		const DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
		if (length == 0) {
			return {};
		}
		if (length < path.size()) {
			path.resize(length);
			break;
		}
		path.resize(path.size() * 2);
	}
	return std::filesystem::path(path).parent_path() / L"openloader-dump.exe";
}

// Launches the helper with one inherited handle: this process, with just the access the dump and the final kill need.
void* SpawnHelper(const DumpTarget& request, const std::filesystem::path& helperPath) {
	HANDLE self = GetCurrentProcess();
	HANDLE inherited = nullptr;
	if (!DuplicateHandle(self, self, self, &inherited, kHelperProcessAccess, TRUE, 0)) {
		return nullptr;
	}
	void*  process = nullptr;
	SIZE_T listSize = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &listSize);
	std::vector<unsigned char> storage(listSize);
	auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
	if (listSize != 0 && InitializeProcThreadAttributeList(list, 1, 0, &listSize)) {
		// Only that handle is inherited, not every inheritable handle in the process.
		if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited, sizeof(inherited), nullptr, nullptr)) {
			STARTUPINFOEXW startup {};
			startup.StartupInfo.cb = sizeof(startup);
			startup.lpAttributeList = list;
			std::wstring command = L"\"" + helperPath.native() + L"\" --write-dump --process "
			                       + std::to_wstring(static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(inherited))) + L" --thread "
			                       + std::to_wstring(request.threadId) + L" --exception " + std::to_wstring(static_cast<unsigned long long>(request.exceptionPointers));
			PROCESS_INFORMATION info {};
			if (CreateProcessW(helperPath.c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
			                   nullptr, nullptr, &startup.StartupInfo, &info)) {
				CloseHandle(info.hThread);
				process = info.hProcess;
			}
		}
		DeleteProcThreadAttributeList(list);
	}
	CloseHandle(inherited);
	return process;
}

// Shared with the spawning thread, which may outlive a timed-out wait.
struct SpawnJob {
	std::mutex              mutex;
	std::condition_variable done;
	bool                    finished = false;
	void*                   helper   = nullptr;
};

}

void PrepareCrashDump(HelperPathLookup lookup) noexcept {
	try {
		std::filesystem::path found = lookup != nullptr ? lookup() : DefaultHelperPath();
		std::lock_guard       lock(g_preparedMutex);
		g_preparedHelper = std::move(found);
	} catch (...) {
	}
}

void EndProcessWithLocalCrashDump(const CrashDumpOptions& options) noexcept {
	try {
		const auto start = std::chrono::steady_clock::now();
		// No module or path lookup from here until the wait has started: the helper is the one PrepareCrashDump found.
		std::filesystem::path helperPath = options.helperPath;
		if (helperPath.empty()) {
			std::lock_guard lock(g_preparedMutex);
			helperPath = g_preparedHelper;
		}
		const auto job   = std::make_shared<SpawnJob>();
		DumpTarget request;
		request.processId         = GetCurrentProcessId();
		request.threadId          = options.threadId;
		request.exceptionPointers = options.exceptionPointers;
		const HelperSpawner spawn = options.spawn != nullptr ? options.spawn : &SpawnHelper;
		try {
			// Even starting a process can block, so that happens off this thread too, inside the same bound.
			std::thread([job, request, spawn, path = std::move(helperPath)] {
				void* helper = nullptr;
				try {
					helper = path.empty() ? nullptr : spawn(request, path);
				} catch (...) {
				}
				std::lock_guard lock(job->mutex);
				job->helper   = helper;
				job->finished = true;
				job->done.notify_all();
			}).detach();
			void* helper = nullptr;
			{
				std::unique_lock lock(job->mutex);
				if (job->done.wait_for(lock, options.timeout, [&] { return job->finished; })) {
					helper = job->helper;
				}
			}
			if (helper != nullptr) {
				// The helper ends this process itself when it is done; this is only the backstop.
				const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
				const auto left    = options.timeout > elapsed ? options.timeout - elapsed : std::chrono::milliseconds(0);
				(void)WaitForSingleObject(static_cast<HANDLE>(helper), static_cast<DWORD>(left.count()));
				CloseHandle(static_cast<HANDLE>(helper));
			}
		} catch (...) {
		}
	} catch (...) {
	}
	// No dump, a helper that failed, hung or never started: the process ends all the same.
	const ProcessEnder end = options.endProcess != nullptr ? options.endProcess : &EndThisProcess;
	end();
}

}
