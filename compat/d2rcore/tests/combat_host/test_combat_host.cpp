/*
 * test_combat_host.cpp -- The core.combat provider against fake mod settings, files, strings, log and fault sources.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"

#include "openloader/compat/combat_host.hpp"

#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" void ol_cr_register_combat(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);

using namespace openloader::compat;
using openloader::core::ConfigDocument;

namespace {

struct FakeSettings final : ModSettingsSource {
	std::optional<ConfigDocument> document;
	bool                          throws = false;
	int                           reads  = 0;
	std::optional<ConfigDocument> read() override {
		++reads;
		if (throws) throw std::runtime_error("settings source failed");
		return document;
	}
	void set(const char* toml) { document = ConfigDocument::Parse(toml); }
};

struct FakeFiles final : ModFileProbe {
	std::set<std::string> present;
	int                   probes = 0;
	bool exists(std::string_view path) override {
		++probes;
		return present.count(std::string(path)) != 0;
	}
};

struct FakeStrings final : StringSource {
	std::map<std::string, std::string> table;
	bool                               throws = false;
	int                                calls  = 0;
	std::optional<std::string> lookup(std::string_view key) override {
		++calls;
		if (throws) throw std::runtime_error("strings source failed");
		const auto it = table.find(std::string(key));
		if (it == table.end()) return std::nullopt;
		return it->second;
	}
};

struct FakeLog final : LogSink {
	std::vector<std::string> infos, warns, errors;
	bool                     throws = false;
	void info(const char* t) override { if (throws) throw std::runtime_error("log failed"); infos.emplace_back(t); }
	void warn(const char* t) override { if (throws) throw std::runtime_error("log failed"); warns.emplace_back(t); }
	void error(const char* t) override { if (throws) throw std::runtime_error("log failed"); errors.emplace_back(t); }
	bool has(const std::vector<std::string>& v, const char* part) const {
		for (const auto& s : v) if (s.find(part) != std::string::npos) return true;
		return false;
	}
};

struct FakeEncounters final : EncounterSource {
	bool         havePolicy = false;
	CrModifierPolicy policy {};
	bool         herald = false;
	bool         throws = false;
	int          calls  = 0;
	bool applied_policy(void*, void*, CrModifierPolicy& out) override {
		++calls;
		if (throws) throw std::runtime_error("encounters failed");
		out = policy;
		return havePolicy;
	}
	bool consume_pending_herald(void*, void*) override {
		++calls;
		if (throws) throw std::runtime_error("encounters failed");
		return herald;
	}
};

struct FakeMonPet final : MonPetSource {
	CrMonPetTable rows {};
	bool          evaluates = false;
	int32_t       value     = 0;
	CrMonPetTable* table(uint8_t bank) override { return bank == 3 ? &rows : nullptr; }
	bool evaluate(uint8_t, uint32_t, const CrResolvers*, int32_t* out) override {
		if (!evaluates) return false;
		*out = value;
		return true;
	}
};

struct FakeFaults final : FaultHandler {
	bool                gameplay = false;
	int                 ended    = 0;
	std::string         where;
	const void*         pointers = nullptr;
	bool in_gameplay() noexcept override { return gameplay; }
	void end_process(const char* w, const void* p) noexcept override {
		++ended;
		where    = w ? w : "";
		pointers = p;
	}
};

constexpr const char* kBothRules =
    "[d2rcore.game_rules]\naura_enchanted_selection = \"3.2\"\nbind_demon_curse_selection = \"3.2\"\n";

struct Rig {
	FakeSettings   settings;
	FakeFiles      files;
	FakeStrings    strings;
	FakeLog        log;
	FakeEncounters encounters;
	FakeMonPet     monpet;
	FakeFaults     faults;

	CombatHostSources sources() {
		return {&settings, &files, &strings, &log, &encounters, &monpet, &faults};
	}
};

CrCombatCore* core() { return CombatHost::Table(); }

void test_vanilla_without_a_mod() {
	Rig rig;
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32());
	CR_CHECK(!core()->bind_rules_32());
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK_EQ(rig.files.probes, 1);
	CR_CHECK(!core()->consume_pending_herald(nullptr, nullptr));
	CR_CHECK(core()->applied_policy(nullptr, nullptr) == nullptr);
	CR_CHECK(rig.log.errors.empty());
	CR_CHECK(rig.log.warns.empty());
}

void test_vanilla_without_sources_or_host() {
	CR_CHECK(!core()->aura_rules_32());
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(core()->strings_lookup("x") == nullptr);
	core()->log_info("nobody listens");
	CombatHost bare(CombatHostSources {});
	CR_CHECK(bare.Install());
	bare.Refresh();
	CR_CHECK(!core()->aura_rules_32());
	CR_CHECK(!core()->bind_rules_32());
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(core()->strings_lookup("x") == nullptr);
	CR_CHECK(core()->applied_policy(nullptr, nullptr) == nullptr);
	CR_CHECK(!core()->consume_pending_herald(nullptr, nullptr));
	CR_CHECK(core()->monpet_table(3) == nullptr);
	int32_t v = 7;
	CrResolvers r {};
	CR_CHECK(!core()->monpet_evaluate(3, 0, &r, &v));
	core()->log_info("still nobody");
}

void test_rule_switches() {
	struct Case { const char* toml; bool aura; bool bind; };
	const Case cases[] = {
	    {"[d2rcore.game_rules]\naura_enchanted_selection = \"3.1\"\n", false, true},
	    {"[d2rcore.game_rules]\nbind_demon_curse_selection = \"3.1\"\n", true, false},
	    {kBothRules, true, true},
	    {"[d2rcore.game_rules]\naura_enchanted_selection = \"3.1\"\nbind_demon_curse_selection = \"3.1\"\n", false, false},
	    {"", true, true},
	    {"[d2rcore.game_rules]\n", true, true},
	};
	for (const Case& c : cases) {
		Rig rig;
		rig.settings.set(c.toml);
		CombatHost host(rig.sources());
		CR_CHECK(host.Install());
		host.Refresh();
		CR_CHECK_EQ(core()->aura_rules_32(), c.aura);
		CR_CHECK_EQ(core()->bind_rules_32(), c.bind);
		CR_CHECK(rig.log.warns.empty());
	}
}

void test_rule_values_that_are_not_versions() {
	for (const char* toml : {"[d2rcore.game_rules]\naura_enchanted_selection = \"3.3\"\n",
	                         "[d2rcore.game_rules]\naura_enchanted_selection = 32\n",
	                         "[d2rcore.game_rules]\naura_enchanted_selection = true\n"}) {
		Rig rig;
		rig.settings.set(toml);
		CombatHost host(rig.sources());
		CR_CHECK(host.Install());
		host.Refresh();
		CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
		CR_CHECK(rig.log.has(rig.log.warns, "incorrect, invalid, or badly formatted"));
		CR_CHECK(rig.log.has(rig.log.warns, "aura_enchanted_selection"));
		CR_CHECK(rig.log.has(rig.log.warns, "default settings"));
	}
}

// One bad key rejects the whole file: the other rule does not take its own value either.
void test_a_mixed_file_is_rejected_whole() {
	Rig rig;
	rig.settings.set("[d2rcore.game_rules]\naura_enchanted_selection = \"3.3\"\nbind_demon_curse_selection = \"3.1\"\n");
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(core()->aura_rules_32());
	CR_CHECK(core()->bind_rules_32());
	CR_CHECK_EQ(rig.log.warns.size(), 2u);
}

// A reload that hits a bad file keeps the previous good rules, as the shipped loader does.
void test_a_bad_reload_keeps_the_previous_rules() {
	Rig rig;
	rig.settings.set("[d2rcore.game_rules]\naura_enchanted_selection = \"3.1\"\nbind_demon_curse_selection = \"3.1\"\n");
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32() && !core()->bind_rules_32());
	rig.settings.set("[d2rcore.game_rules]\naura_enchanted_selection = \"3.3\"\n");
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32() && !core()->bind_rules_32());
	CR_CHECK(rig.log.has(rig.log.warns, "previous working settings"));
	rig.settings.set("[d2rcore.game_rules\n");
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32() && !core()->bind_rules_32());
	rig.settings.set(kBothRules);
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
	rig.settings.document.reset();
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32() && !core()->bind_rules_32());
	rig.settings.set("[d2rcore.game_rules\n");
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
}

void test_rules_follow_a_reload() {
	Rig rig;
	rig.settings.set(kBothRules);
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
	rig.settings.set("[d2rcore.game_rules]\nbind_demon_curse_selection = \"3.1\"\n");
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && !core()->bind_rules_32());
	rig.settings.set(kBothRules);
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
	rig.settings.document.reset();
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32() && !core()->bind_rules_32());
}

void test_unparseable_settings_use_the_defaults() {
	Rig rig;
	rig.settings.set("[d2rcore.game_rules\naura_enchanted_selection = \"3.1\"\n");
	rig.files.present.insert(CombatHost::kDebugMarker);
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32());
	CR_CHECK(rig.log.has(rig.log.warns, "d2rloader.toml is incorrect, invalid, or badly formatted"));
	CR_CHECK_EQ(rig.log.warns.size(), 2u);
	CR_CHECK(core()->mod_disabled_debug());
}

void test_debug_marker_without_a_settings_source() {
	Rig rig;
	rig.files.present.insert(CombatHost::kDebugMarker);
	CombatHostSources src = rig.sources();
	src.settings = nullptr;
	CombatHost host(src);
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(core()->mod_disabled_debug());
	CR_CHECK(!core()->aura_rules_32());
	CR_CHECK(rig.log.has(rig.log.infos, "Active mod disabled D2RLoader debug functionality."));
}

void test_debug_marker() {
	Rig rig;
	rig.settings.set("");
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(rig.log.infos.empty());

	rig.files.present.insert(CombatHost::kDebugMarker);
	host.Refresh();
	CR_CHECK(core()->mod_disabled_debug());
	CR_CHECK_EQ(rig.log.infos.size(), 1u);
	CR_CHECK(rig.log.has(rig.log.infos, "Active mod disabled D2RLoader debug functionality."));
	host.Refresh();
	CR_CHECK_EQ(rig.log.infos.size(), 1u);

	rig.files.present.clear();
	host.Refresh();
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(rig.log.has(rig.log.infos, "Active mod debug-disable marker cleared."));
	CR_CHECK_EQ(rig.log.infos.size(), 2u);

	rig.files.present.insert(CombatHost::kDebugMarker);
	host.Refresh();
	CR_CHECK(core()->mod_disabled_debug());
	rig.settings.document.reset();
	rig.files.present.clear();  // the probe answers false once no mod is active
	host.Refresh();
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(rig.log.has(rig.log.infos, "marker cleared"));
}

void test_strings() {
	Rig rig;
	rig.strings.table["ChronicleModifierRange"] = "%s to %s";
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	const char* a = core()->strings_lookup("ChronicleModifierRange");
	CR_CHECK(a && std::strcmp(a, "%s to %s") == 0);
	const char* missing = core()->strings_lookup("NoSuchKey");
	CR_CHECK(missing && missing[0] == '\0');
	CR_CHECK(core()->strings_lookup(nullptr) == nullptr);
	rig.strings.table["newline"] = "\n";
	rig.strings.table["ItemStats1l"] = "Damage: %d";
	const char* nl    = core()->strings_lookup("newline");
	const char* label = core()->strings_lookup("ItemStats1l");
	CR_CHECK(std::strcmp(nl, "\n") == 0 && std::strcmp(label, "Damage: %d") == 0);
	core()->log_info("one line");
	CR_CHECK(rig.log.has(rig.log.infos, "one line"));
}

void test_encounters_and_monpet() {
	Rig rig;
	rig.encounters.havePolicy = true;
	rig.encounters.policy     = {0x5u, 4, 1, 2};
	rig.encounters.herald     = true;
	rig.monpet.rows.row_count = 2;
	rig.monpet.evaluates       = true;
	rig.monpet.value           = 42;
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	CrModifierPolicy* p = core()->applied_policy(nullptr, nullptr);
	CR_CHECK(p && p->allowedAuraMask == 5u && p->maxAuraLevel == 4 && p->minAuras == 1 && p->maxAuras == 2);
	CR_CHECK(core()->consume_pending_herald(nullptr, nullptr));
	CR_CHECK(core()->monpet_table(3) == &rig.monpet.rows);
	CR_CHECK(core()->monpet_table(0) == nullptr);
	int32_t out = 0;
	CrResolvers r {};
	CR_CHECK(core()->monpet_evaluate(3, 0, &r, &out) && out == 42);
	CR_CHECK(!core()->monpet_evaluate(3, 0, nullptr, &out));
	rig.encounters.havePolicy = false;
	rig.encounters.herald     = false;
	CR_CHECK(core()->applied_policy(nullptr, nullptr) == nullptr);
	CR_CHECK(!core()->consume_pending_herald(nullptr, nullptr));
}

void test_fault_outside_gameplay_fails_closed() {
	Rig rig;
	rig.settings.set(kBothRules);
	rig.strings.table["k"] = "v";
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();

	rig.strings.throws = true;
	CR_CHECK(core()->strings_lookup("k") == nullptr);
	CR_CHECK_EQ(rig.faults.ended, 0);
	CR_CHECK_EQ(rig.log.errors.size(), 1u);
	CR_CHECK(rig.log.has(rig.log.errors, "strings source faulted"));
	CR_CHECK(rig.log.has(rig.log.errors, "strings source failed"));
	rig.strings.throws = false;
	const int calls = rig.strings.calls;
	CR_CHECK(core()->strings_lookup("k") == nullptr);
	CR_CHECK_EQ(rig.strings.calls, calls);
	CR_CHECK(core()->aura_rules_32());

	host.Refresh();
	const char* again = core()->strings_lookup("k");
	CR_CHECK(again && std::strcmp(again, "v") == 0);

	rig.encounters.throws = true;
	CR_CHECK(!core()->consume_pending_herald(nullptr, nullptr));
	CR_CHECK(core()->applied_policy(nullptr, nullptr) == nullptr);
	CR_CHECK_EQ(rig.encounters.calls, 1);
	CR_CHECK_EQ(rig.faults.ended, 0);
}

void test_settings_fault_during_refresh() {
	Rig rig;
	rig.settings.set(kBothRules);
	rig.files.present.insert(CombatHost::kDebugMarker);
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->mod_disabled_debug());

	rig.settings.throws = true;
	host.Refresh();
	CR_CHECK(!core()->aura_rules_32());
	CR_CHECK(!core()->bind_rules_32());
	CR_CHECK(!core()->mod_disabled_debug());
	CR_CHECK(rig.log.has(rig.log.errors, "mod settings source faulted"));
	CR_CHECK_EQ(rig.faults.ended, 0);

	rig.settings.throws = false;
	host.Refresh();
	CR_CHECK(core()->aura_rules_32() && core()->bind_rules_32() && core()->mod_disabled_debug());
}

void test_fault_during_gameplay_ends_the_process() {
	Rig rig;
	rig.strings.throws = true;
	rig.faults.gameplay = true;
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	CR_CHECK(core()->strings_lookup("k") == nullptr);
	CR_CHECK_EQ(rig.faults.ended, 1);
	CR_CHECK(rig.faults.where.find("strings source failed") != std::string::npos);
	CR_CHECK(rig.faults.pointers == nullptr);
	CR_CHECK(rig.log.has(rig.log.errors, "writing a local crash dump"));

	rig.settings.throws = true;
	rig.faults.gameplay = true;
	host.Refresh();
	CR_CHECK_EQ(rig.faults.ended, 2);
}

void test_log_fault_does_not_recurse() {
	Rig rig;
	rig.log.throws = true;
	rig.strings.table["k"] = "v";
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	core()->log_info("x");
	core()->log_info("y");
	CR_CHECK_EQ(rig.faults.ended, 0);
	rig.log.throws = false;
	CR_CHECK(core()->strings_lookup("k") != nullptr);
	host.Refresh();
	rig.log.throws = true;
	rig.faults.gameplay = true;
	core()->log_info("z");
	CR_CHECK_EQ(rig.faults.ended, 1);
}

void test_install_is_exclusive() {
	Rig rig;
	CombatHost a(rig.sources());
	CombatHost b(rig.sources());
	CR_CHECK(a.Install());
	CR_CHECK(a.Install());
	CR_CHECK(!b.Install());
	a.Uninstall();
	CR_CHECK(b.Install());
	b.Refresh();
	rig.settings.set(kBothRules);
	b.Refresh();
	CR_CHECK(core()->aura_rules_32());
	b.Uninstall();
	CR_CHECK(!core()->aura_rules_32());
}

const char* g_missing_text = "missing text";
const char* fake_lookup_by_key(const char* ns, const char* key, bool) {
	if (std::strcmp(ns, "d2r") != 0) return nullptr;
	return std::strcmp(key, "known") == 0 ? "known text" : nullptr;
}

void test_binding_strings() {
	ol::cr::Bindings b;
	BindingStringSource none(b.get());
	CR_CHECK_EQ(*none.lookup("known"), std::string());
	b.set_fn("game.fn.string_lookup_by_key", reinterpret_cast<void (*)(void)>(&fake_lookup_by_key));
	BindingStringSource source(b.get());
	CR_CHECK_EQ(*source.lookup("known"), std::string("known text"));
	CR_CHECK_EQ(*source.lookup("other"), std::string());
	b.set_var("game.var.missing_string_text", &g_missing_text);
	CR_CHECK_EQ(*source.lookup("other"), std::string("missing text"));
}

int g_errors = 0;
void count_error(const char*) { ++g_errors; }

void test_registration_logs_no_error_once_bound() {
	ol::cr::Bindings b;
	ol::cr::ExportTable exports;
	b.set_fn("core.log.error", reinterpret_cast<void (*)(void)>(&count_error));
	g_errors = 0;
	ol_cr_register_combat(exports.get(), b.get());
	CR_CHECK_EQ(g_errors, 1);

	Rig rig;
	CombatHost host(rig.sources());
	CR_CHECK(host.Install());
	b.set_var("core.combat", CombatHost::Table());
	ol::cr::ExportTable bound;
	g_errors = 0;
	ol_cr_register_combat(bound.get(), b.get());
	CR_CHECK_EQ(g_errors, 0);
}

#if defined(_WIN32)
void test_structured_fault() {
	struct Crashing final : StringSource {
		std::optional<std::string> lookup(std::string_view) override {
			*static_cast<volatile int*>(nullptr) = 1;
			return std::nullopt;
		}
	};
	Rig        rig;
	Crashing   crashing;
	auto       sources = rig.sources();
	sources.strings    = &crashing;
	CombatHost host(sources);
	CR_CHECK(host.Install());
	CR_CHECK(core()->strings_lookup("k") == nullptr);
	CR_CHECK(rig.log.has(rig.log.errors, "structured exception"));
	CR_CHECK_EQ(rig.faults.ended, 0);

	host.Refresh();
	rig.faults.gameplay = true;
	CR_CHECK(core()->strings_lookup("k") == nullptr);
	CR_CHECK_EQ(rig.faults.ended, 1);
	CR_CHECK(rig.faults.pointers != nullptr);
}
#endif

}

int main() {
	test_vanilla_without_a_mod();
	test_vanilla_without_sources_or_host();
	test_rule_switches();
	test_rule_values_that_are_not_versions();
	test_rules_follow_a_reload();
	test_unparseable_settings_use_the_defaults();
	test_a_mixed_file_is_rejected_whole();
	test_a_bad_reload_keeps_the_previous_rules();
	test_debug_marker_without_a_settings_source();
	test_debug_marker();
	test_strings();
	test_encounters_and_monpet();
	test_fault_outside_gameplay_fails_closed();
	test_settings_fault_during_refresh();
	test_fault_during_gameplay_ends_the_process();
	test_log_fault_does_not_recurse();
	test_install_is_exclusive();
	test_binding_strings();
	test_registration_logs_no_error_once_bound();
#if defined(_WIN32)
	test_structured_fault();
#endif
	std::printf("combat_host: %d/%d tests passed\n", cr_test::g_tests_run - cr_test::g_tests_failed, cr_test::g_tests_run);
	return cr_test::g_tests_failed ? 1 : 0;
}
