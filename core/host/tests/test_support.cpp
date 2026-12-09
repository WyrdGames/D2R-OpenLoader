#include "test_support.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdlib>
#include <mutex>

namespace openloader::test {

namespace {

std::mutex& RecordMutex() {
	static std::mutex mutex;
	return mutex;
}

std::vector<std::string>& RecordStore() {
	static std::vector<std::string> records;
	return records;
}

}

void DisableErrorDialogs() {
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

void CopyFile(const std::filesystem::path& from, const std::filesystem::path& to) {
	if (!CopyFileW(from.c_str(), to.c_str(), FALSE)) {
		Fail(__FILE__, __LINE__, "CopyFileW failed: " + to.string());
	}
}

void Fail(const char* file, int line, const std::string& message) {
	std::fprintf(stderr, "%s(%d): %s\n", file, line, message.c_str());
	std::fflush(stderr);
	std::exit(1);
}

std::vector<std::string> Records() {
	std::lock_guard lock(RecordMutex());
	return RecordStore();
}

void ClearRecords() {
	std::lock_guard lock(RecordMutex());
	RecordStore().clear();
}

bool HasRecord(std::string_view line) {
	for (const auto& record : Records()) {
		if (record == line) {
			return true;
		}
	}
	return false;
}

int FindRecord(std::string_view prefix) {
	const auto records = Records();
	for (size_t i = 0; i < records.size(); ++i) {
		if (std::string_view(records[i]).substr(0, prefix.size()) == prefix) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

std::optional<core::LoadedPlugin> FindLoaded(const std::vector<core::LoadedPlugin>& plugins, std::string_view id) {
	for (const auto& plugin : plugins) {
		if (plugin.id == id) {
			return plugin;
		}
	}
	return std::nullopt;
}

}

// Fixture plugins resolve this export from the host executable.
extern "C" __declspec(dllexport) void __cdecl D2RLTestRecord(const char* line) {
	std::lock_guard lock(openloader::test::RecordMutex());
	openloader::test::RecordStore().emplace_back(line != nullptr ? line : "");
	std::printf("  record: %s\n", line != nullptr ? line : "");
}
