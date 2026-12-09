#pragma once

// The [guards] table of OpenLoader.toml [LH-09..11, SP-03]. Kept apart from settings.cpp (which needs
// <windows.h>) so host-neutral tests can parse guard entries directly.

#include <toml++/toml.hpp>

#include <openloader_guards/guard_policy.hpp>

#include <string>
#include <vector>

namespace openloader::boot {

// Applies `[guards]` onto `out`. Every rejected key or entry adds one text to `problems`. A [[guards.sites]]
// entry with any invalid field (site, kind, check_index, threshold, safe_return, policy, return_bits) is
// skipped whole: a guard that checks the wrong argument or applies the wrong policy is worse than none.
void parseGuardsTable(const toml::table& table, guards::GuardSettings& out, std::vector<std::string>& problems);

} // namespace openloader::boot
