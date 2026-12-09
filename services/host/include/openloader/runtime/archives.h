#pragma once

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
};

[[nodiscard]] ArchiveDiscoveryResult DiscoverArchives(
	const std::filesystem::path& pluginDir,
	const std::filesystem::path& sessionDir);

bool ExtractArchive(const std::filesystem::path& archivePath,
                    const std::filesystem::path& mountDir,
                    std::string& error);

void CleanupMountDir(const std::filesystem::path& mountDir);

} // namespace openloader::runtime
