#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>

namespace openloader::core {

struct ApprovalFile {
	bool present = false;
	bool parsed = false;
	std::string error;
	std::unordered_map<std::string, std::string> entries;
};

[[nodiscard]] ApprovalFile LoadApprovalFile(const std::filesystem::path& path);
[[nodiscard]] bool IsApproved(const ApprovalFile& file, const std::string& sha256Hex);

} // namespace openloader::core
