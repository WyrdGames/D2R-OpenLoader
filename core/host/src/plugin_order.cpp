#include <openloader/core/plugin_order.h>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace openloader::core {

namespace {

std::string JoinChain(const std::vector<std::string>& chain) {
	std::string text;
	for (size_t i = 0; i < chain.size(); ++i) {
		text += i == 0 ? "" : " -> ";
		text += chain[i];
	}
	return text;
}

}

OrderResult OrderPlugins(const std::vector<OrderInput>& plugins, const std::vector<std::string>& loadOrder) {
	OrderResult result;

	std::vector<OrderCandidate> candidates;
	candidates.reserve(plugins.size());
	for (const auto& plugin : plugins) {
		candidates.push_back(OrderCandidate {plugin.id, D2RL::LoadScope::Global});
	}
	const CandidateSelection selection = SelectAndOrderCandidates(candidates, loadOrder);
	result.dropped                     = selection.dropped;
	for (const auto& [index, reason] : selection.dropped) {
		(void)reason;
		OrderIssue issue;
		issue.kind = OrderIssueKind::DuplicateId;
		issue.id   = plugins[index].id;
		issue.text = "OL-ORDER-DUPLICATE " + issue.id;
		result.issues.push_back(std::move(issue));
	}
	for (const auto& entry : selection.unmatched) {
		OrderIssue issue;
		issue.kind = OrderIssueKind::UnmatchedOrderEntry;
		issue.id   = entry;
		issue.text = "OL-ORDER-UNMATCHED " + entry;
		result.issues.push_back(std::move(issue));
	}

	// Nodes are the kept plugins, numbered by their load_order position.
	const std::vector<size_t>& base = selection.ordered;
	std::map<std::string, size_t> position; // id -> index in `base`
	for (size_t i = 0; i < base.size(); ++i) {
		position.emplace(plugins[base[i]].id, i);
	}
	const size_t n = base.size();
	std::vector<std::vector<size_t>> edges(n); // node -> the nodes it depends on
	std::vector<bool>                unavailable(n, false);
	for (size_t node = 0; node < n; ++node) {
		for (const std::string& dependency : plugins[base[node]].dependsOn) {
			const auto found = position.find(dependency);
			if (found == position.end()) {
				OrderIssue issue;
				issue.kind  = OrderIssueKind::MissingDependency;
				issue.id    = plugins[base[node]].id;
				issue.other = dependency;
				issue.text  = "OL-ORDER-MISSING " + issue.id + " requires " + dependency;
				result.issues.push_back(std::move(issue));
				unavailable[node] = true;
			} else if (std::find(edges[node].begin(), edges[node].end(), found->second) == edges[node].end()) {
				edges[node].push_back(found->second);
			}
		}
	}

	// Cycles: a node is on one when a walk along dependencies returns to it.
	// The smallest node of each cycle starts the walk so the report is stable; a node is entered
	// once per walk (unvisited/on-path/dead), so dense graphs stay polynomial.
	std::vector<bool> inCycle(n, false);
	std::set<std::vector<size_t>> reported;
	for (size_t start = 0; start < n; ++start) {
		std::vector<size_t> path;
		std::vector<bool>   seen(n, false);
		std::function<bool(size_t)> walk = [&](size_t node) -> bool {
			path.push_back(node);
			seen[node] = true;
			for (const size_t next : edges[node]) {
				if (next == start) {
					return true;
				}
				if (next > start && !seen[next] && walk(next)) {
					return true;
				}
			}
			path.pop_back();
			return false;
		};
		if (!walk(start)) {
			continue;
		}
		for (const size_t node : path) {
			inCycle[node] = true;
		}
		if (reported.insert(path).second) {
			OrderIssue issue;
			issue.kind = OrderIssueKind::DependencyCycle;
			issue.id   = plugins[base[start]].id;
			for (const size_t node : path) {
				issue.chain.push_back(plugins[base[node]].id);
			}
			issue.chain.push_back(plugins[base[start]].id);
			issue.text = "OL-ORDER-CYCLE " + JoinChain(issue.chain);
			result.issues.push_back(std::move(issue));
		}
	}
	for (size_t node = 0; node < n; ++node) {
		unavailable[node] = unavailable[node] || inCycle[node];
	}

	// A plugin that depends on one that cannot load cannot load either.
	for (bool changed = true; changed;) {
		changed = false;
		for (size_t node = 0; node < n; ++node) {
			if (unavailable[node]) {
				continue;
			}
			for (const size_t dependency : edges[node]) {
				if (!unavailable[dependency]) {
					continue;
				}
				unavailable[node] = true;
				changed           = true;
				OrderIssue issue;
				issue.kind  = OrderIssueKind::BlockedByDependency;
				issue.id    = plugins[base[node]].id;
				issue.other = plugins[base[dependency]].id;
				issue.text  = "OL-ORDER-BLOCKED " + issue.id + " requires " + issue.other;
				result.issues.push_back(std::move(issue));
				break;
			}
		}
	}

	// Stable topological order: always the earliest load_order position whose
	// dependencies are already placed.
	std::vector<bool> placed(n, false);
	for (size_t round = 0; round < n; ++round) {
		size_t pick = n;
		for (size_t node = 0; node < n && pick == n; ++node) {
			if (placed[node] || unavailable[node]) {
				continue;
			}
			const bool ready = std::all_of(edges[node].begin(), edges[node].end(), [&](size_t d) { return placed[d]; });
			if (ready) {
				pick = node;
			}
		}
		if (pick == n) {
			break;
		}
		placed[pick] = true;
		result.ordered.push_back(base[pick]);
	}
	for (size_t node = 0; node < n; ++node) {
		if (unavailable[node]) {
			result.excluded.push_back(base[node]);
		}
	}
	return result;
}

}
