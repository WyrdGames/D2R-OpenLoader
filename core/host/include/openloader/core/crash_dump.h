#pragma once

#include <filesystem>

namespace openloader::core {

// Writes a minidump of this process into `directory` (the current directory
// when empty) and returns its path, or an empty path when the dump could not be
// written. The file stays on this machine; nothing is sent.
[[nodiscard]] std::filesystem::path WriteLocalCrashDump(const std::filesystem::path& directory) noexcept;

// WriteLocalCrashDump, then ends the process at once. It does not run the
// unhandled-exception filter or fail-fast, so no error-reporting path starts.
void EndProcessWithLocalCrashDump(const std::filesystem::path& directory) noexcept;

}
