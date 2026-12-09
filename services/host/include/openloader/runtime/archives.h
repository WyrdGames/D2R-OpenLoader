#pragma once

#include <openloader/core/log.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace openloader::runtime {

struct ArchiveEntry {
	std::filesystem::path archivePath;
	std::string pluginId;
	std::string sha256;
	std::filesystem::path mountDir;
	std::filesystem::path pluginDll;
};

struct ArchiveDiscoveryResult {
	std::vector<ArchiveEntry> archives;
	std::vector<std::string> errors;
	std::vector<std::string> skipped; // archive file names refused by the approval file
};

// Hashes every .zip in pluginDir, skips archives the approval file does not list
// (OL-HOST [ARCHIVE-NOT-APPROVED] at WARN) and extracts the rest under sessionDir/<id>.
// approvalPath empty: no approval file, every archive is approved [SP-02].
[[nodiscard]] ArchiveDiscoveryResult DiscoverArchives(
	const std::filesystem::path& pluginDir,
	const std::filesystem::path& sessionDir,
	const std::filesystem::path& approvalPath,
	core::LogSink* log = nullptr);

// Store-only ZIP extraction. Validates the whole central directory (no encryption, no data
// descriptors, no symlinks, store sizes equal and within the 64 MiB / 256 MiB caps, no path
// traversal or NUL in names) before writing, and clears mountDir first.
bool ExtractArchive(const std::filesystem::path& archivePath,
                    const std::filesystem::path& mountDir,
                    std::string& error);

void CleanupMountDir(const std::filesystem::path& mountDir);

} // namespace openloader::runtime
