#pragma once

#include <openloader/core/load_order.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace openloader::core {

// [LH-07] Orders discovered plugins by load_order, then by declared
// dependencies. A plugin loads after every plugin it depends on; when
// load_order and a dependency disagree the dependency wins. Plugins that cannot
// load (a dependency that is not installed, a cycle, or a dependency on such a
// plugin) are left out and reported; the rest still load.
struct OrderInput {
	std::string              id;
	std::vector<std::string> dependsOn;
	D2RL::LoadScope          scope = D2RL::LoadScope::Global;
};

enum class OrderIssueKind {
	UnmatchedOrderEntry,  // load_order names a plugin that is not installed
	DuplicateId,          // a second plugin with an id that is already taken
	MissingDependency,    // `id` depends on `other`, which is not installed
	DependencyCycle,      // `chain` is a cycle, first id repeated at the end
	BlockedByDependency   // `id` depends on `other`, which cannot load
};

struct OrderIssue {
	OrderIssueKind           kind {};
	std::string              id;
	std::string              other;
	std::vector<std::string> chain;
	std::string              text; // the log line, "OL-ORDER-..." prefixed
};

struct OrderResult {
	std::vector<size_t>                       ordered;  // indices into the input, load order
	std::vector<size_t>                       excluded; // indices left out for a dependency problem
	std::vector<std::pair<size_t, DropReason>> dropped; // duplicates
	std::vector<OrderIssue>                   issues;
};

[[nodiscard]] OrderResult OrderPlugins(const std::vector<OrderInput>& plugins, const std::vector<std::string>& loadOrder);

}
