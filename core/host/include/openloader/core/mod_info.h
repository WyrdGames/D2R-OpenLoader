#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace openloader::core {

struct ModInfoMetadata {
	std::string name;
	std::string savepath;
	std::string version;
	std::string description;
	std::string author;
	std::string website;
	bool        found = false;
};

[[nodiscard]] ModInfoMetadata ParseModInfoJson(std::string_view json);
[[nodiscard]] ModInfoMetadata LoadModInfo(const std::filesystem::path& gameRoot, std::wstring_view activeMod);

}
