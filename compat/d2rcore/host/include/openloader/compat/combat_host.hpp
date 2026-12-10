/*
 * combat_host.hpp -- The host side of the combat group's core.combat table.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_COMBAT_HOST_HPP
#define OPENLOADER_COMPAT_COMBAT_HOST_HPP

#include "combat_core.hpp"

#include <openloader/core/config.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

struct ol_cr_bindings;

namespace openloader::compat {

// The active mod's d2rloader.toml. No value means no mod is active; an active mod without the file gives an empty document.
class ModSettingsSource {
public:
	virtual ~ModSettingsSource() = default;
	[[nodiscard]] virtual std::optional<core::ConfigDocument> read() = 0;
};

// Files of the active mod's resource view, by path relative to the mod root. Asked on every Refresh; with no mod active it
// answers false.
class ModFileProbe {
public:
	virtual ~ModFileProbe() = default;
	[[nodiscard]] virtual bool exists(std::string_view relativePath) = 0;
};

// Localized text of a key in the game's `d2r` namespace. No value means the key is missing.
class StringSource {
public:
	virtual ~StringSource() = default;
	[[nodiscard]] virtual std::optional<std::string> lookup(std::string_view key) = 0;
};

class LogSink {
public:
	virtual ~LogSink() = default;
	virtual void info(const char* text) = 0;
	virtual void warn(const char* text) = 0;
	virtual void error(const char* text) = 0;
};

// The Encounter service: the modifier policy it recorded for a monster, and the test-spawn herald it holds for a missile.
class EncounterSource {
public:
	virtual ~EncounterSource() = default;
	[[nodiscard]] virtual bool applied_policy(void* game, void* monster, CrModifierPolicy& out) = 0;
	[[nodiscard]] virtual bool consume_pending_herald(void* game, void* missile) = 0;
};

// The loaded MonPet table of a bank and the evaluator of its compiled formulas. The table stays valid until the next call.
class MonPetSource {
public:
	virtual ~MonPetSource() = default;
	[[nodiscard]] virtual CrMonPetTable* table(uint8_t bank) = 0;
	[[nodiscard]] virtual bool evaluate(uint8_t bank, uint32_t offset, const CrResolvers* resolvers, int32_t* out) = 0;
};

// Plugin-fault ruling: a fault during gameplay ends the process with a local crash dump that is sent nowhere;
// a fault outside gameplay stops the faulted source and the host answers the vanilla values.
class FaultHandler {
public:
	virtual ~FaultHandler() = default;
	[[nodiscard]] virtual bool in_gameplay() noexcept = 0;
	// `exceptionPointers` is the structured exception of the fault, or null for a C++ exception.
	virtual void end_process(const char* where, const void* exceptionPointers) noexcept = 0;
};

// Reads strings through the compat core's own game bindings, the way the other groups localize: the key lookup in the
// `d2r` namespace, then the game's missing-string text, then an empty string.
class BindingStringSource final : public StringSource {
public:
	explicit BindingStringSource(const ol_cr_bindings* bindings) noexcept : bindings_(bindings) {}
	[[nodiscard]] std::optional<std::string> lookup(std::string_view key) override;

private:
	const ol_cr_bindings* bindings_;
};

// Every source is optional and borrowed; the host keeps them alive until Uninstall. A missing source gives the vanilla answer
// of its entries.
struct CombatHostSources {
	ModSettingsSource* settings   = nullptr;
	ModFileProbe*      files      = nullptr;
	StringSource*      strings    = nullptr;
	LogSink*           log        = nullptr;
	EncounterSource*   encounters = nullptr;
	MonPetSource*      monpet     = nullptr;
	FaultHandler*      faults     = nullptr;
};

// The provider behind the `core.combat` binding. With no mod active (no settings document) the rule switches are the vanilla
// rules. With a mod active, a rule the mod leaves out is on, as the shipped defaults set it. A file that fails to parse or
// holds an invalid rule value is rejected whole: the previous good rules stay, or the defaults before any good load. The rule
// switches and the debug marker are read by Refresh, which the host calls when a mod's data loads and on every data reload.
class CombatHost {
public:
	static constexpr const char* kAuraRulesKey = "d2rcore.game_rules.aura_enchanted_selection";
	static constexpr const char* kBindRulesKey = "d2rcore.game_rules.bind_demon_curse_selection";
	static constexpr const char* kDebugMarker  = "data/global/.DISABLE_DEBUG";

	explicit CombatHost(CombatHostSources sources) noexcept;
	~CombatHost();
	CombatHost(const CombatHost&)            = delete;
	CombatHost& operator=(const CombatHost&) = delete;

	// Re-reads the mod settings and the debug marker and lets every faulted source run again.
	void Refresh() noexcept;

	// Makes this the host that the table of Table() answers for; false while another host is installed.
	[[nodiscard]] bool Install() noexcept;
	void               Uninstall() noexcept;

	// The value of the `core.combat` binding. It names process-wide functions that answer the installed host, or the
	// vanilla values while none is.
	[[nodiscard]] static CrCombatCore* Table() noexcept;

	[[nodiscard]] bool AuraRules32() const noexcept { return auraRules32_.load(std::memory_order_relaxed); }
	[[nodiscard]] bool BindRules32() const noexcept { return bindRules32_.load(std::memory_order_relaxed); }
	[[nodiscard]] bool ModDisabledDebug() const noexcept { return modDisabledDebug_.load(std::memory_order_relaxed); }

private:
	enum class Group : uint8_t { Mod, Strings, Encounters, MonPet, Log, Count };
	struct Entries;
	friend struct Entries;
	struct FaultContext {
		CombatHost* host;
		Group       group;
	};

	template <typename R, typename F>
	R Guarded(Group group, R vanilla, F&& call) noexcept;
	void Fault(Group group, const char* what, const void* exceptionPointers) noexcept;
	void Say(int level, const char* text) noexcept;
	static int OnStructuredFault(unsigned long code, const void* exceptionPointers, void* context) noexcept;

	const char*       Lookup(const char* key) noexcept;
	CrModifierPolicy* AppliedPolicy(void* game, void* monster) noexcept;

	CombatHostSources                                          sources_;
	std::atomic<bool>                                          auraRules32_ {false};
	std::atomic<bool>                                          bindRules32_ {false};
	std::atomic<bool>                                          rulesLoaded_ {false};
	std::atomic<bool>                                          modDisabledDebug_ {false};
	std::atomic<bool>                                          failed_[static_cast<size_t>(Group::Count)] {};
	bool                                                       installed_ = false;
};

}

#endif
