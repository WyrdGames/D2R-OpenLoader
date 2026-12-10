// SPDX-License-Identifier: LGPL-3.0-or-later
#include "openloader/compat/combat_host.hpp"

#include "guarded_call.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstdio>
#include <exception>
#include <iterator>
#include <type_traits>
#include <utility>
#include <vector>

namespace openloader::compat {

namespace {

enum Level : int { LevelInfo, LevelWarn, LevelError };

constexpr const char* kGroupNames[] = {"mod settings", "strings", "encounters", "MonPet", "log"};

std::atomic<CombatHost*> g_active {nullptr};

struct Switches {
	bool aura     = false;
	bool bind     = false;
	bool debug    = false;
	bool modRules = false;  // a mod with a settings document is active
	bool rejected = false;  // that document is unusable as a whole
};

using Notes = std::vector<std::pair<int, std::string>>;

// The shipped built-in defaults set both rules to "3.2" and a mod's d2rloader.toml only overrides them, so a missing key is
// "3.2" and only "3.1" turns a rule off. Any other value fails the shipped validation, which rejects the whole file.
enum class Rule { On, Off, Invalid };

Rule ReadRule(const core::ConfigDocument& document, const char* key, std::string& problem) {
	const auto value = document.GetString(key);
	if (value.status == core::ConfigStatus::Missing) {
		return Rule::On;
	}
	if (value.ok() && value.value == "3.1") {
		return Rule::Off;
	}
	if (value.ok() && value.value == "3.2") {
		return Rule::On;
	}
	problem = std::string(key) + " must be \"3.1\" or \"3.2\"";
	return Rule::Invalid;
}

}

struct CombatHost::Entries {
	static CombatHost* Active() noexcept { return g_active.load(std::memory_order_acquire); }

	static bool AuraRules32() {
		const CombatHost* host = Active();
		return host && host->AuraRules32();
	}
	static bool BindRules32() {
		const CombatHost* host = Active();
		return host && host->BindRules32();
	}
	static bool ModDisabledDebug() {
		const CombatHost* host = Active();
		return host && host->ModDisabledDebug();
	}
	static CrMonPetTable* MonPetTable(uint8_t bank) {
		CombatHost* host = Active();
		if (!host || !host->sources_.monpet) {
			return nullptr;
		}
		return host->Guarded<CrMonPetTable*>(Group::MonPet, nullptr, [&] { return host->sources_.monpet->table(bank); });
	}
	static bool MonPetEvaluate(uint8_t bank, uint32_t offset, const CrResolvers* resolvers, int32_t* out) {
		CombatHost* host = Active();
		if (!host || !host->sources_.monpet || !resolvers || !out) {
			return false;
		}
		return host->Guarded<bool>(Group::MonPet, false,
		                           [&] { return host->sources_.monpet->evaluate(bank, offset, resolvers, out); });
	}
	static CrModifierPolicy* AppliedPolicy(void* game, void* monster) {
		CombatHost* host = Active();
		return host ? host->AppliedPolicy(game, monster) : nullptr;
	}
	static bool ConsumePendingHerald(void* game, void* missile) {
		CombatHost* host = Active();
		if (!host || !host->sources_.encounters) {
			return false;
		}
		return host->Guarded<bool>(Group::Encounters, false,
		                           [&] { return host->sources_.encounters->consume_pending_herald(game, missile); });
	}
	static void LogInfo(const char* text) {
		CombatHost* host = Active();
		if (host && text) {
			host->Say(LevelInfo, text);
		}
	}
	static const char* StringsLookup(const char* key) {
		CombatHost* host = Active();
		return host ? host->Lookup(key) : nullptr;
	}
};

CrCombatCore* CombatHost::Table() noexcept {
	static CrCombatCore table {
		&Entries::AuraRules32,    &Entries::BindRules32,          &Entries::MonPetTable,
		&Entries::MonPetEvaluate, &Entries::AppliedPolicy,        &Entries::ConsumePendingHerald,
		&Entries::ModDisabledDebug, &Entries::LogInfo,            &Entries::StringsLookup,
	};
	return &table;
}

CombatHost::CombatHost(CombatHostSources sources) noexcept : sources_(sources) {}

CombatHost::~CombatHost() {
	Uninstall();
}

bool CombatHost::Install() noexcept {
	CombatHost* none = nullptr;
	if (!g_active.compare_exchange_strong(none, this, std::memory_order_acq_rel)) {
		return none == this;
	}
	installed_ = true;
	return true;
}

void CombatHost::Uninstall() noexcept {
	if (!installed_) {
		return;
	}
	CombatHost* self = this;
	g_active.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
	installed_ = false;
}

template <typename R, typename F>
R CombatHost::Guarded(Group group, R vanilla, F&& call) noexcept {
	if (failed_[static_cast<size_t>(group)].load(std::memory_order_acquire)) {
		return vanilla;
	}
	struct Thunk {
		std::remove_reference_t<F>* call;
		R*                          result;
	};
	R            result = vanilla;
	Thunk        thunk {&call, &result};
	FaultContext context {this, group};
	try {
		const bool completed = detail::RunGuarded(
		    [](void* p) {
			    auto* t   = static_cast<Thunk*>(p);
			    *t->result = (*t->call)();
		    },
		    &thunk,
		    [](unsigned long code, const void* pointers, void* p) noexcept -> int {
			    return OnStructuredFault(code, pointers, p);
		    },
		    &context);
		if (!completed) {
			result = vanilla;
		}
	} catch (const std::exception& e) {
		result = vanilla;
		Fault(group, e.what(), nullptr);
	} catch (...) {
		result = vanilla;
		Fault(group, "an unknown exception", nullptr);
	}
	return result;
}

int CombatHost::OnStructuredFault(unsigned long code, const void* exceptionPointers, void* context) noexcept {
	auto* c = static_cast<FaultContext*>(context);
	char  what[48];
	std::snprintf(what, sizeof what, "structured exception 0x%08lx", code);
	c->host->Fault(c->group, what, exceptionPointers);
	return 1;
}

void CombatHost::Fault(Group group, const char* what, const void* exceptionPointers) noexcept {
	bool gameplay = false;
	try {
		gameplay = sources_.faults && sources_.faults->in_gameplay();
	} catch (...) {
	}
	failed_[static_cast<size_t>(group)].store(true, std::memory_order_release);
	if (group != Group::Log) {
		char line[320];
		std::snprintf(line, sizeof line,
		              gameplay ? "Combat host: the %s source faulted in %s during gameplay; writing a local crash dump and ending the process."
		                       : "Combat host: the %s source faulted in %s and is stopped; its entries answer the vanilla values until the next refresh.",
		              kGroupNames[static_cast<size_t>(group)], what ? what : "?");
		Say(LevelError, line);
	}
	if (gameplay) {
		try {
			sources_.faults->end_process(what, exceptionPointers);
		} catch (...) {
		}
	}
}

void CombatHost::Say(int level, const char* text) noexcept {
	LogSink* sink = sources_.log;
	if (!sink) {
		return;
	}
	Guarded<bool>(Group::Log, false, [&] {
		switch (level) {
		case LevelError: sink->error(text); break;
		case LevelWarn:  sink->warn(text); break;
		default:         sink->info(text); break;
		}
		return true;
	});
}

void CombatHost::Refresh() noexcept {
	for (auto& flag : failed_) {
		flag.store(false, std::memory_order_release);
	}
	Notes notes;
	const Switches read = Guarded(Group::Mod, Switches {}, [&] {
		Switches out;
		if (sources_.settings) {
			const std::optional<core::ConfigDocument> document = sources_.settings->read();
			if (document) {
				out.modRules = true;
				std::string problem;
				if (!document->ok()) {
					problem = document->error();
				} else {
					const Rule aura = ReadRule(*document, kAuraRulesKey, problem);
					const Rule bind = ReadRule(*document, kBindRulesKey, problem);
					out.aura = aura == Rule::On;
					out.bind = bind == Rule::On;
					out.rejected = aura == Rule::Invalid || bind == Rule::Invalid;
				}
				if (!document->ok() || out.rejected) {
					out.rejected = true;
					notes.emplace_back(LevelWarn, "d2rloader.toml is incorrect, invalid, or badly formatted (" + problem + ").");
				}
			}
		}
		// The file probe only answers for the active mod, so it runs whenever it is wired.
		out.debug = sources_.files && sources_.files->exists(kDebugMarker);
		return out;
	});
	// A rejected file changes no rule: the previous good ones stay, and before any good load the defaults ("3.2") apply.
	if (read.rejected) {
		if (!rulesLoaded_.load(std::memory_order_relaxed)) {
			auraRules32_.store(true, std::memory_order_relaxed);
			bindRules32_.store(true, std::memory_order_relaxed);
			notes.emplace_back(LevelWarn, "The default settings are active.");
		} else {
			notes.emplace_back(LevelWarn, "The previous working settings are still active.");
		}
	} else {
		auraRules32_.store(read.aura, std::memory_order_relaxed);
		bindRules32_.store(read.bind, std::memory_order_relaxed);
		rulesLoaded_.store(read.modRules, std::memory_order_relaxed);
	}
	const bool wasDebug = modDisabledDebug_.exchange(read.debug, std::memory_order_relaxed);
	if (read.debug && !wasDebug) {
		Say(LevelInfo, "Active mod disabled D2RLoader debug functionality.");
	} else if (!read.debug && wasDebug) {
		Say(LevelInfo, "Active mod debug-disable marker cleared.");
	}
	for (const auto& [level, text] : notes) {
		Say(level, text.c_str());
	}
}

const char* CombatHost::Lookup(const char* key) noexcept {
	if (!key || !sources_.strings) {
		return nullptr;
	}
	// The caller uses the text before it asks again; a short ring per thread keeps a few answers apart.
	thread_local std::string ring[8];
	thread_local unsigned    next = 0;
	return Guarded<const char*>(Group::Strings, nullptr, [&]() -> const char* {
		std::string& slot = ring[next++ % std::size(ring)];
		slot              = sources_.strings->lookup(key).value_or(std::string());
		return slot.c_str();
	});
}

CrModifierPolicy* CombatHost::AppliedPolicy(void* game, void* monster) noexcept {
	if (!sources_.encounters) {
		return nullptr;
	}
	thread_local CrModifierPolicy slot {};
	return Guarded<CrModifierPolicy*>(Group::Encounters, nullptr, [&]() -> CrModifierPolicy* {
		CrModifierPolicy found {};
		if (!sources_.encounters->applied_policy(game, monster, found)) {
			return nullptr;
		}
		slot = found;
		return &slot;
	});
}

std::optional<std::string> BindingStringSource::lookup(std::string_view key) {
	using LookupFn = const char* (*)(const char*, const char*, bool);
	const auto fn  = reinterpret_cast<LookupFn>(ol_cr_bindings_get_fn(bindings_, "game.fn.string_lookup_by_key"));
	const std::string name(key);
	if (const char* text = fn ? fn("d2r", name.c_str(), true) : nullptr) {
		return std::string(text);
	}
	const auto** missing = static_cast<const char**>(ol_cr_bindings_get_var(bindings_, "game.var.missing_string_text"));
	if (missing && *missing) {
		return std::string(*missing);
	}
	return std::string();
}

}
