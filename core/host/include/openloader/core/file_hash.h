#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace openloader::core {

[[nodiscard]] std::optional<std::string> Sha256OfFile(const std::filesystem::path& path);

} // namespace openloader::core
