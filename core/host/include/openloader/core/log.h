#pragma once

#include <D2RLPlugin/lifecycle.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

enum class LogLevel { Info, Warn, Error };

// Receives loader and plugin log lines. Implementations must be thread safe.
class LogSink {
public:
	virtual ~LogSink() = default;
	virtual void Write(LogLevel level, std::string_view message) noexcept = 0;
};

// Writes to OutputDebugString and stderr.
LogSink& DefaultLogSink() noexcept;

enum class LoadEventKind {
	ScopeDisabled,     // A scope was skipped by settings or by the active mod.
	ScopeError,        // The scope directory could not be enumerated.
	Rejected,          // Manifest, export or metadata checks failed.
	Failed,            // Windows could not load the DLL, or activation failed.
	Skipped,           // A mod copy of the same id replaces this candidate.
	Discarded,         // load_order selection dropped a duplicate candidate.
	OrderEntryUnmatched,
	DependencyIssue,   // A declared dependency is missing, cyclic or did not load.
	Loaded,
};

struct LoadEvent {
	LoadEventKind              kind {};
	std::wstring               path;
	std::optional<D2RL::LoadScope> scope;
	std::string                id;
	std::string                title;
	std::string                detail;
};

struct LoadReport {
	std::vector<LoadEvent> events;

	[[nodiscard]] auto Count(LoadEventKind kind) const noexcept -> size_t;
	// Finds the first event of the kind whose path ends with the given file name.
	[[nodiscard]] auto FindByFile(LoadEventKind kind, std::wstring_view fileName) const noexcept -> const LoadEvent*;
	[[nodiscard]] auto FindById(LoadEventKind kind, std::string_view id) const noexcept -> const LoadEvent*;
};

std::string Narrow(std::wstring_view text);
std::wstring Widen(std::string_view text);

}
