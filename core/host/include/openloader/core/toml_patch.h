#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace openloader::core {

using TomlPatchValue = std::variant<bool, int64_t, double, std::string>;

struct TomlPatchEntry {
	std::string    section;
	std::string    key;
	TomlPatchValue value;
};

[[nodiscard]] bool PatchTomlText(std::string_view original, std::span<const TomlPatchEntry> edits, std::string& out, std::string& error);
[[nodiscard]] bool WritePatchedTomlAtomic(const std::filesystem::path& path, std::span<const TomlPatchEntry> edits, std::string& error);

}
