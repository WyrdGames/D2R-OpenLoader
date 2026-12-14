#include <openloader/core/config.h>
#include <openloader/core/load_order.h>
#include <openloader/core/plugin_id.h>
#include <openloader/core/settings.h>

#include <algorithm>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>

// The reference core links toml++ v3 (parser code of v3.3.0/v3.4.0, vendored
// here as v3.4.0) with exceptions and without unreleased TOML features;
// third_party/tomlplusplus/CMakeLists.txt sets both for every target.
#include <toml++/toml.hpp>

namespace openloader::core {

namespace {

constexpr std::string_view LoadOrderKey      = "d2rloader.plugins.load_order";
constexpr std::string_view LoadOrderTypeText = "d2rloader.plugins.load_order must be an array of plugin id strings";
constexpr std::string_view SuppressGlobalKey = "d2rloader.advanced.suppress_global_extensions";

std::string AsciiLower(std::string text) {
	for (char& c : text) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c + ('a' - 'A'));
		}
	}
	return text;
}

struct LoadOrderValue {
	bool                     isStringArray = false;
	std::vector<std::string> entries;
};

struct SuppressValue {
	bool isBoolean = false;
	bool value     = false;
};

struct FlattenedValues {
	std::optional<LoadOrderValue> loadOrder;
	std::optional<SuppressValue>  suppressGlobal;
};

// The settings map flatten: walks a table in key order, joins the key
// path with '.', descends into every table (inline tables included) and stores
// one entry per other value under the lowercased path. Dates and times get no
// entry. A later spelling of the same lowercased path overwrites an earlier
// one, so the last one in toml++ key order is what the lookup finds.
void FlattenSettings(const toml::table& table, const std::string& prefix, FlattenedValues& values) {
	for (const auto& [key, node] : table) {
		std::string path = prefix;
		if (!path.empty()) {
			path += '.';
		}
		path += key.str();
		if (const toml::table* child = node.as_table()) {
			FlattenSettings(*child, path, values);
			continue;
		}
		if (node.is_date() || node.is_time() || node.is_date_time()) {
			continue;
		}
		const std::string lowered = AsciiLower(path);
		if (lowered == SuppressGlobalKey) {
			const toml::value<bool>* flag = node.as_boolean();
			values.suppressGlobal         = SuppressValue {flag != nullptr, flag != nullptr && flag->get()};
			continue;
		}
		if (lowered != LoadOrderKey) {
			continue;
		}
		LoadOrderValue candidate;
		if (const toml::array* array = node.as_array()) {
			candidate.isStringArray = true;
			for (const toml::node& element : *array) {
				const auto* text = element.as_string();
				if (text == nullptr) {
					candidate.isStringArray = false;
					candidate.entries.clear();
					break;
				}
				candidate.entries.push_back(text->get());
			}
		}
		values.loadOrder = std::move(candidate);
	}
}

}

std::string ValidateLoadOrder(const std::vector<std::string>& entries) {
	bool                  sawStar = false;
	std::set<std::string> seen;
	for (const auto& entry : entries) {
		if (entry == "*") {
			if (sawStar) {
				return "contains '*' more than once";
			}
			sawStar = true;
			continue;
		}
		if (!IsValidPluginId(entry)) {
			return "contains invalid plugin id '" + entry + "'";
		}
		if (!seen.insert(entry).second) {
			return "contains duplicate plugin id '" + entry + "'";
		}
	}
	return {};
}

bool HasExplicitPluginIds(const std::vector<std::string>& entries) noexcept {
	return std::any_of(entries.begin(), entries.end(), [](const std::string& entry) { return entry != "*"; });
}

ModLoaderTomlResult ParseModLoaderToml(std::string_view text) {
	ModLoaderTomlResult result;
	FlattenedValues     values;
	try {
		// The parser runs with an empty source path, so messages name no file.
		const toml::table document = toml::parse(text, std::string_view {});
		FlattenSettings(document, {}, values);
	} catch (const toml::parse_error& error) {
		// The error formatter streams the parse_error: the description, then
		// "\n\t(error occurred at line L, column C)".
		std::ostringstream message;
		message << error;
		result.loadOrder.status = LoadOrderParseStatus::Invalid;
		result.loadOrder.error  = message.str();
		return result;
	}
	if (values.suppressGlobal) {
		if (values.suppressGlobal->isBoolean) {
			result.suppressGlobalExtensions = values.suppressGlobal->value;
		} else {
			result.suppressError = std::string(SuppressGlobalKey) + " must be true or false";
		}
	}
	if (!values.loadOrder) {
		return result;
	}
	if (!values.loadOrder->isStringArray) {
		result.loadOrder.status = LoadOrderParseStatus::Invalid;
		result.loadOrder.error  = std::string(LoadOrderTypeText);
		return result;
	}
	const std::string error = ValidateLoadOrder(values.loadOrder->entries);
	if (!error.empty()) {
		result.loadOrder.status = LoadOrderParseStatus::Invalid;
		result.loadOrder.error  = std::string(LoadOrderKey) + " " + error;
		return result;
	}
	result.loadOrder.status  = LoadOrderParseStatus::Valid;
	result.loadOrder.entries = std::move(values.loadOrder->entries);
	return result;
}

LoadOrderParseResult ParseLoadOrderToml(std::string_view text) {
	return ParseModLoaderToml(text).loadOrder;
}

GlobalLoaderTomlResult ParseGlobalLoaderToml(std::string_view tomlText) {
	GlobalLoaderTomlResult result;
	const ConfigDocument   document = ConfigDocument::Parse(tomlText);
	if (!document.ok()) {
		result.warnings.push_back(document.error());
		return result;
	}

	const auto note = [&](std::string_view key, ConfigStatus status) {
		if (status != ConfigStatus::Missing) {
			result.warnings.push_back(std::string(key) + ": " + DescribeConfigStatus(status) + "; ignored");
		}
	};

	if (const auto allowMod = document.GetBool("d2rloader.advanced.allow_mod_extensions"); allowMod.ok()) {
		result.allowModExtensions = allowMod.value;
	} else {
		note("d2rloader.advanced.allow_mod_extensions", allowMod.status);
	}
	if (const auto pool = document.GetInt("d2rloader.advanced.entity_pool_mb"); pool.ok()) {
		result.entityPoolMb = ClampEntityPoolMb("d2rloader.advanced.entity_pool_mb", pool.value, result.warnings);
	} else {
		note("d2rloader.advanced.entity_pool_mb", pool.status);
	}
	return result;
}

CandidateSelection SelectAndOrderCandidates(const std::vector<OrderCandidate>& candidates,
                                            const std::vector<std::string>&    loadOrder) {
	CandidateSelection selection;

	// Keep the first candidate per id; a mod candidate beats a global one.
	std::unordered_map<std::string, size_t> chosen;
	std::vector<size_t>                     kept;
	for (size_t i = 0; i < candidates.size(); ++i) {
		const auto& candidate = candidates[i];
		const auto  existing  = chosen.find(candidate.id);
		if (existing == chosen.end()) {
			chosen.emplace(candidate.id, i);
			kept.push_back(i);
			continue;
		}
		const auto& winner = candidates[existing->second];
		if (winner.scope == candidate.scope) {
			selection.dropped.emplace_back(i, DropReason::SameScopeDuplicate);
		} else if (candidate.scope == D2RL::LoadScope::Mod) {
			// Only reachable when a caller lists global before mod.
			selection.dropped.emplace_back(existing->second, DropReason::ModSelected);
			kept.erase(std::find(kept.begin(), kept.end(), existing->second));
			existing->second = i;
			kept.push_back(i);
		} else {
			selection.dropped.emplace_back(i, DropReason::ModSelected);
		}
	}
	std::sort(kept.begin(), kept.end());

	const auto star = std::find(loadOrder.begin(), loadOrder.end(), "*");
	std::unordered_map<std::string, size_t> listedPosition;
	for (auto it = loadOrder.begin(); it != loadOrder.end(); ++it) {
		if (*it != "*") {
			listedPosition.emplace(*it, static_cast<size_t>(it - loadOrder.begin()));
		}
	}

	std::vector<size_t> unlisted;
	for (const size_t index : kept) {
		if (!listedPosition.contains(candidates[index].id)) {
			unlisted.push_back(index);
		}
	}

	auto appendListed = [&](auto first, auto last) {
		for (auto it = first; it != last; ++it) {
			const auto match = chosen.find(*it);
			if (match == chosen.end()) {
				selection.unmatched.push_back(*it);
			} else {
				selection.ordered.push_back(match->second);
			}
		}
	};

	if (star == loadOrder.end()) {
		appendListed(loadOrder.begin(), loadOrder.end());
		selection.ordered.insert(selection.ordered.end(), unlisted.begin(), unlisted.end());
	} else {
		appendListed(loadOrder.begin(), star);
		selection.ordered.insert(selection.ordered.end(), unlisted.begin(), unlisted.end());
		appendListed(star + 1, loadOrder.end());
	}
	return selection;
}

}
