#pragma once

#include <string_view>

namespace openloader::internal {

// One folder name; Windows strips trailing dots and spaces, so such a name could mean another folder or the parent.
[[nodiscard]] constexpr bool IsValidModName(std::string_view name) noexcept {
	return !name.empty() && name.back() != '.' && name.back() != ' ' && name.find_first_of("/\\:") == std::string_view::npos;
}

}
