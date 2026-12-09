#pragma once

#include <openloader/core/core.h>

#include <filesystem>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::test {

// Keeps crashes and abort from opening dialogs that would stall CTest.
void DisableErrorDialogs();

// Wine 9 lacks CopyFile2, which std::filesystem::copy_file needs; this uses CopyFileW.
void CopyFile(const std::filesystem::path& from, const std::filesystem::path& to);

[[noreturn]] void Fail(const char* file, int line, const std::string& message);

// Lines written by fixture plugins through D2RLTestRecord, in call order.
std::vector<std::string> Records();
void ClearRecords();
bool HasRecord(std::string_view line);
// Index of the first record starting with the prefix, or -1.
int FindRecord(std::string_view prefix);

// Returns a copy: LoadedPlugins returns by value, so a pointer into it
// would dangle once the temporary vector is gone.
[[nodiscard]] std::optional<core::LoadedPlugin> FindLoaded(const std::vector<core::LoadedPlugin>& plugins, std::string_view id);

}

#define CHECK(condition)                                                        \
	do {                                                                        \
		if (!(condition)) {                                                     \
			::openloader::test::Fail(__FILE__, __LINE__, "check failed: " #condition); \
		}                                                                       \
	} while (false)

// Holds copies: a reference into a temporary (for example an element of a
// returned vector) would dangle past the declaration.
#define CHECK_EQ(actual, expected)                                                                             \
	do {                                                                                                       \
		const auto  check_actual_   = (actual);                                                                \
		const auto  check_expected_ = (expected);                                                              \
		if (!(check_actual_ == check_expected_)) {                                                             \
			::openloader::test::Fail(__FILE__, __LINE__, "check failed: " #actual " == " #expected);                  \
		}                                                                                                      \
	} while (false)
