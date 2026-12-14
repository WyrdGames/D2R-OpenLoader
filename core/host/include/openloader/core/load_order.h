#pragma once

#include <D2RLPlugin/lifecycle.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

// Checks a [d2rloader.plugins] load_order array.
// Returns an empty string when valid, otherwise the reference reason text.
[[nodiscard]] std::string ValidateLoadOrder(const std::vector<std::string>& entries);

// True when the order names at least one plugin id. An empty order or one that
// contains only "*" keeps the direct per-scope activation path.
[[nodiscard]] bool HasExplicitPluginIds(const std::vector<std::string>& entries) noexcept;

enum class LoadOrderParseStatus { Absent, Valid, Invalid };

struct LoadOrderParseResult {
	LoadOrderParseStatus     status = LoadOrderParseStatus::Absent;
	std::vector<std::string> entries;
	std::string              error;
};

// Reads load_order from the [d2rloader.plugins] table of a mod-local
// d2rloader.toml. The whole document is parsed with toml++ like the reference
// core; a syntax error anywhere makes the result Invalid with the
// toml++ message ("<description>\n\t(error occurred at line L, column C)").
[[nodiscard]] LoadOrderParseResult ParseLoadOrderToml(std::string_view toml);

// What a mod's d2rloader.toml says about extension loading.
struct ModLoaderTomlResult {
	LoadOrderParseResult loadOrder;
	// [d2rloader.advanced] suppress_global_extensions; false when absent or not a boolean.
	bool        suppressGlobalExtensions = false;
	std::string suppressError;        // non-empty when the key is present but not a boolean
};

// Parses the document once for both keys. A syntax error is reported through
// loadOrder (Invalid) and leaves suppress_global_extensions false.
[[nodiscard]] ModLoaderTomlResult ParseModLoaderToml(std::string_view toml);

// [d2rloader.advanced] keys that only the global d2rloader.toml may grant; empty when absent or unusable.
struct GlobalLoaderTomlResult {
	std::optional<bool>      allowModExtensions;
	std::optional<uint32_t>  entityPoolMb;
	std::vector<std::string> warnings;
};

// For <game>/d2rloader/config/d2rloader.toml only; never pass it a mod's d2rloader.toml.
[[nodiscard]] GlobalLoaderTomlResult ParseGlobalLoaderToml(std::string_view tomlText);

struct OrderCandidate {
	std::string     id;
	D2RL::LoadScope scope = D2RL::LoadScope::Mod;
};

enum class DropReason {
	SameScopeDuplicate, // "Another plugin with this id was discovered"
	ModSelected,        // "mod version selected by active mod"
};

struct CandidateSelection {
	std::vector<size_t>                         ordered;   // indices into the input, activation order
	std::vector<std::pair<size_t, DropReason>>  dropped;
	std::vector<std::string>                    unmatched; // load_order entries without a candidate
};

// Selection and ordering used when load_order names an id (LoadStartupPlugins,
//). Input is in discovery order: enabled mod scope first, then
// global. The first same-scope candidate with an id wins and the mod candidate
// wins a cross-scope duplicate. Ids before "*" run first in list order,
// unlisted candidates run in discovery order, ids after "*" run last in list
// order. Without "*", unlisted candidates follow the listed ones.
[[nodiscard]] CandidateSelection SelectAndOrderCandidates(const std::vector<OrderCandidate>& candidates,
                                                          const std::vector<std::string>&    loadOrder);

}
