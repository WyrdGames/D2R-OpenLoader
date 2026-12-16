// SPDX-License-Identifier: LGPL-3.0-or-later
#include "cr_harness.hpp"
#include "openloader/compat/settings_host.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using openloader::compat::LogSink;
using openloader::compat::ModSettingsFile;
using openloader::compat::ModSettingsSource;
using openloader::compat::SettingsHost;
using openloader::compat::SettingsHostSources;
using openloader::core::ConfigDocument;

namespace {

struct Source final : ModSettingsSource {
	std::optional<std::string> text;
	std::optional<ConfigDocument> read() override {
		if (!text) {
			return std::nullopt;
		}
		return ConfigDocument::Parse(*text);
	}
};

struct Log final : LogSink {
	std::vector<std::string> lines;
	void info(const char* t) override { lines.emplace_back(t); }
	void warn(const char* t) override { lines.emplace_back(t); }
	void error(const char* t) override { lines.emplace_back(t); }
	bool has(const char* part) const {
		for (const std::string& l : lines) {
			if (l.find(part) != std::string::npos) {
				return true;
			}
		}
		return false;
	}
};

struct Served {
	std::unique_ptr<ol_cr_bindings_t, void (*)(ol_cr_bindings_t*)> bindings {ol_cr_bindings_create(), &ol_cr_bindings_destroy};

	Served() { CR_CHECK(SettingsHost::Bind(bindings.get())); }

	template <typename F>
	F* fn(const char* name) const {
		void* p = ol_cr_bindings_get_fn(bindings.get(), name);
		CR_CHECK(p != nullptr);
		return reinterpret_cast<F*>(p);
	}
	bool extended() const { return fn<bool()>("core.settings.save_format_extended")(); }
	int32_t tabs() const { return fn<int32_t()>("core.settings.add_shared_tabs")(); }
	uint32_t materials() const { return fn<uint32_t()>("core.settings.stash_set_materials_limit")(); }
	ol::cr::items::ItemSettings items() const { return fn<ol::cr::items::ItemSettings()>("svc.settings.items")(); }
	bool playerEnableRespec() const { return fn<bool()>("core.settings.player_enable_respec")(); }
	bool playerLegacyKeybind() const {
		return fn<bool()>("core.settings.player_always_enable_rotw_legacy_graphics_keybind")();
	}
	bool alwaysGenerateNewMaps() const { return fn<bool()>("core.settings.always_generate_new_maps")(); }
	ol::cr::noname::AutomapSettings automap() const {
		return fn<ol::cr::noname::AutomapSettings()>("core.settings.automap")();
	}
	const char* modName() const { return fn<const char*()>("core.mod.name")(); }
	bool debugMode() const { return fn<bool()>("core.settings.debug_mode")(); }
	ol::cr::noname::LocaleCode textLocaleValue() const {
		return fn<ol::cr::noname::LocaleCode()>("core.settings.text_locale")();
	}
	ol::cr::noname::LocaleCode audioLocaleValue() const {
		return fn<ol::cr::noname::LocaleCode()>("core.settings.audio_locale")();
	}
	uint32_t floorLimit() const {
		auto* p = static_cast<uint32_t*>(ol_cr_bindings_get_var(bindings.get(), "core.config.floor_item_display_limit"));
		CR_CHECK(p != nullptr);
		return p ? *p : 0;
	}
	const char* textLocale() const {
		auto* p = static_cast<const char*>(ol_cr_bindings_get_var(bindings.get(), "core.config.text_locale"));
		CR_CHECK(p != nullptr);
		return p ? p : "";
	}
	const char* audioLocale() const {
		auto* p = static_cast<const char*>(ol_cr_bindings_get_var(bindings.get(), "core.config.audio_locale"));
		CR_CHECK(p != nullptr);
		return p ? p : "";
	}
};

constexpr const char* kModFile = R"(
[d2rcore.save_format]
mode = "extended"
[d2rcore.stash]
add_shared_tabs = 2
set_materials_limit = 200
[d2rcore.items]
item_stat_ranges = false
show_ground_sockets = true
floor_item_display_limit = 64
[d2rcore.player]
enable_respec = true
always_enable_rotw_legacy_graphics_keybind = true
[d2rcore.automap]
show_area_name = false
show_game_version = true
show_game_difficulty = false
show_game_ip_address = false
show_game_type_expansion = true
show_game_id = false
show_current_mod = false
[d2rloader]
always_generate_new_maps = true
text_locale = "jaJP"
audio_locale = "koKR"
)";

void test_defaults_without_a_host() {
	const Served served;
	CR_CHECK(!served.extended());
	CR_CHECK_EQ(served.tabs(), 0);
	CR_CHECK_EQ(served.materials(), 99u);
	CR_CHECK(served.items().item_stat_ranges);
	CR_CHECK(served.items().maximum_sockets);
	CR_CHECK(!served.items().show_ground_sockets);
	CR_CHECK_EQ(served.floorLimit(), 32u);
	CR_CHECK(!served.playerEnableRespec());
	CR_CHECK(!served.playerLegacyKeybind());
	CR_CHECK(!served.alwaysGenerateNewMaps());
	const auto am = served.automap();
	CR_CHECK(am.show_area_name);
	CR_CHECK(!am.show_game_version);
	CR_CHECK(am.show_game_difficulty);
	CR_CHECK(am.show_game_ip_address);
	CR_CHECK(!am.show_game_type_expansion);
	CR_CHECK(am.show_game_id);
	CR_CHECK(am.show_current_mod);
	CR_CHECK(std::strcmp(served.modName(), "") == 0);
	CR_CHECK(served.debugMode());
	CR_CHECK(std::strcmp(served.textLocale(), "") == 0);
	CR_CHECK(std::strcmp(served.audioLocale(), "") == 0);
	const auto textLoc  = served.textLocaleValue();
	const auto audioLoc = served.audioLocaleValue();
	CR_CHECK(std::strcmp(textLoc.value, "") == 0);
	CR_CHECK(textLoc.value[sizeof(textLoc.value) - 1] == '\0');
	CR_CHECK(std::strcmp(audioLoc.value, "") == 0);
	CR_CHECK(audioLoc.value[sizeof(audioLoc.value) - 1] == '\0');
}

void test_mod_values_are_served() {
	Source source;
	Log log;
	source.text = kModFile;
	const Served served;
	{
		SettingsHost host(SettingsHostSources {&source, &log, "mod.toml", "mod-data", "sample-mod"});
		host.Refresh();
		CR_CHECK(host.Install());
		CR_CHECK(served.extended());
		CR_CHECK_EQ(served.tabs(), 2);
		CR_CHECK_EQ(served.materials(), 200u);
		CR_CHECK(!served.items().item_stat_ranges);
		CR_CHECK(served.items().show_ground_sockets);
		CR_CHECK_EQ(served.floorLimit(), 64u);
		CR_CHECK(served.playerEnableRespec());
		CR_CHECK(served.playerLegacyKeybind());
		CR_CHECK(served.alwaysGenerateNewMaps());
		const auto am = served.automap();
		CR_CHECK(!am.show_area_name);
		CR_CHECK(am.show_game_version);
		CR_CHECK(!am.show_game_difficulty);
		CR_CHECK(!am.show_game_ip_address);
		CR_CHECK(am.show_game_type_expansion);
		CR_CHECK(!am.show_game_id);
		CR_CHECK(!am.show_current_mod);
		CR_CHECK(std::strcmp(served.textLocale(), "jaJP") == 0);
		CR_CHECK(std::strcmp(served.audioLocale(), "koKR") == 0);
		CR_CHECK(std::strcmp(served.textLocaleValue().value, "jaJP") == 0);
		CR_CHECK(std::strcmp(served.audioLocaleValue().value, "koKR") == 0);
		CR_CHECK(std::strcmp(served.fn<const char*()>("core.paths.mod_settings_file")(), "mod.toml") == 0);
		CR_CHECK(std::strcmp(served.fn<const char*()>("core.paths.mod_data_dir")(), "mod-data") == 0);
		CR_CHECK(std::strcmp(served.modName(), "sample-mod") == 0);

		source.text = "[d2rloader]\ntext_locale = \"frFR\"\naudio_locale = \"deDE\"\n";
		host.Refresh();
		CR_CHECK(!served.playerEnableRespec());
		CR_CHECK(!served.alwaysGenerateNewMaps());
		CR_CHECK(served.automap().show_area_name);
		CR_CHECK(std::strcmp(served.textLocale(), "frFR") == 0);
		CR_CHECK(std::strcmp(served.audioLocale(), "deDE") == 0);
		CR_CHECK(std::strcmp(served.textLocaleValue().value, "frFR") == 0);
		CR_CHECK(std::strcmp(served.audioLocaleValue().value, "deDE") == 0);

		SettingsHost other(SettingsHostSources {});
		CR_CHECK(!other.Install());
	}
	CR_CHECK(!served.extended());
	CR_CHECK_EQ(served.floorLimit(), 32u);
	CR_CHECK(!served.playerEnableRespec());
	CR_CHECK(!served.playerLegacyKeybind());
	CR_CHECK(!served.alwaysGenerateNewMaps());
	CR_CHECK(served.automap().show_area_name);
	CR_CHECK(!served.automap().show_game_version);
	CR_CHECK(std::strcmp(served.modName(), "") == 0);
	CR_CHECK(served.debugMode());
	CR_CHECK(std::strcmp(served.textLocale(), "") == 0);
	CR_CHECK(std::strcmp(served.audioLocale(), "") == 0);
	CR_CHECK(std::strcmp(served.textLocaleValue().value, "") == 0);
	CR_CHECK(std::strcmp(served.audioLocaleValue().value, "") == 0);
}

void test_alias_and_canonical_precedence() {
	Source source;
	Log log;
	const Served served;
	SettingsHost host(SettingsHostSources {&source, &log, {}, {}});
	CR_CHECK(host.Install());

	source.text = R"(
[rl]
always_generate_new_maps = true
text_locale = "frFR"
audio_locale = "esES"
)";
	host.Refresh();
	CR_CHECK(served.alwaysGenerateNewMaps());
	CR_CHECK(std::strcmp(served.textLocale(), "frFR") == 0);
	CR_CHECK(std::strcmp(served.audioLocale(), "esES") == 0);
	CR_CHECK(std::strcmp(served.textLocaleValue().value, "frFR") == 0);
	CR_CHECK(std::strcmp(served.audioLocaleValue().value, "esES") == 0);

	source.text = R"(
[rl]
always_generate_new_maps = true
text_locale = "frFR"
audio_locale = "esES"
[d2rcore.locale]
text_locale = "deDE"
audio_locale = "itIT"
)";
	host.Refresh();
	CR_CHECK(served.alwaysGenerateNewMaps());
	CR_CHECK(std::strcmp(served.textLocale(), "deDE") == 0);
	CR_CHECK(std::strcmp(served.audioLocale(), "itIT") == 0);
	CR_CHECK(std::strcmp(served.textLocaleValue().value, "deDE") == 0);
	CR_CHECK(std::strcmp(served.audioLocaleValue().value, "itIT") == 0);

	source.text = R"(
[rl]
always_generate_new_maps = true
text_locale = "frFR"
audio_locale = "esES"
[d2rcore.locale]
text_locale = "deDE"
audio_locale = "itIT"
[d2rloader]
always_generate_new_maps = false
text_locale = "ptBR"
audio_locale = "plPL"
)";
	host.Refresh();
	CR_CHECK(!served.alwaysGenerateNewMaps());
	CR_CHECK(std::strcmp(served.textLocale(), "ptBR") == 0);
	CR_CHECK(std::strcmp(served.audioLocale(), "plPL") == 0);
	CR_CHECK(std::strcmp(served.textLocaleValue().value, "ptBR") == 0);
	CR_CHECK(std::strcmp(served.audioLocaleValue().value, "plPL") == 0);
}

void test_invalid_file_is_rejected_whole() {
	for (const char* bad : {
	         "[d2rcore.save_format]\nmode = \"Extended\"\n",
	         "[d2rcore.stash]\nadd_shared_tabs = \"2\"\n",
	         "[d2rcore.player]\nenable_respec = \"true\"\n",
	         "[d2rcore.automap]\nshow_area_name = 1\n",
	         "[d2rloader]\nalways_generate_new_maps = \"yes\"\n",
	         "[d2rloader]\ntext_locale = 42\n",
	         "[d2rcore.locale]\naudio_locale = true\n",
	         "[d2rloader]\ntext_locale = \"01234567890123456789012345678901\"\n",
	         "not toml =",
	     }) {
		Source source;
		Log log;
		source.text = bad;
		SettingsHost host(SettingsHostSources {&source, &log, {}, {}});
		host.Refresh();
		CR_CHECK(!host.Current().extendedSaves);
		CR_CHECK_EQ(host.Current().addSharedTabs, 0);
		CR_CHECK(!host.Current().playerEnableRespec);
		CR_CHECK(host.Current().textLocale[0] == '\0');
		CR_CHECK(log.has("badly formatted"));
		CR_CHECK(log.has("The default settings are active."));
	}
	Source source;
	Log log;
	source.text = kModFile;
	SettingsHost host(SettingsHostSources {&source, &log, {}, {}});
	host.Refresh();
	source.text = "[d2rcore.items]\nitem_stat_ranges = 1\n";
	host.Refresh();
	CR_CHECK_EQ(host.Current().addSharedTabs, 2);
	CR_CHECK(host.Current().playerEnableRespec);
	CR_CHECK(host.Current().alwaysGenerateNewMaps);
	CR_CHECK(!host.Current().automap.show_area_name);
	CR_CHECK(std::strcmp(host.Current().textLocale.data(), "jaJP") == 0);
	CR_CHECK(std::strcmp(host.Current().audioLocale.data(), "koKR") == 0);
	CR_CHECK(log.has("The previous working settings are still active."));
}

void test_save_format_is_fixed_by_the_first_refresh() {
	Source source;
	Log log;
	source.text = kModFile;
	SettingsHost host(SettingsHostSources {&source, &log, {}, {}});
	host.Refresh();
	source.text = "[d2rcore.stash]\nadd_shared_tabs = 3\n";
	host.Refresh();
	CR_CHECK(host.Current().extendedSaves);
	CR_CHECK_EQ(host.Current().addSharedTabs, 3);
	CR_CHECK(log.has("restart the game"));
}

void test_mod_settings_file() {
	CR_CHECK(!ModSettingsFile({}).read().has_value());
	const auto missing = ModSettingsFile("ol_no_such_d2rloader.toml").read();
	CR_CHECK(missing && missing->ok() && missing->fileMissing());
}

void test_mod_name_and_locale_value_bindings() {
	static_assert(std::is_trivially_copyable_v<ol::cr::noname::LocaleCode>);
	Source       source;
	Log          log;
	const Served served;

	{
		SettingsHost host(SettingsHostSources {&source, &log, "mod.toml", "mod-data"});
		CR_CHECK(host.Install());
		CR_CHECK(std::strcmp(served.modName(), "") == 0);
		CR_CHECK(std::strcmp(served.textLocaleValue().value, "") == 0);
		CR_CHECK(std::strcmp(served.audioLocaleValue().value, "") == 0);
	}

	{
		SettingsHost host(SettingsHostSources {&source, &log, "mod.toml", "mod-data", "test-mod"});
		source.text = "[d2rloader]\ntext_locale = \"0123456789012345678901234567890\"\naudio_locale = \"zhTW\"\n";
		host.Refresh();
		CR_CHECK(host.Install());
		CR_CHECK(std::strcmp(served.modName(), "test-mod") == 0);

		const auto text1  = served.textLocaleValue();
		const auto audio1 = served.audioLocaleValue();
		CR_CHECK(std::strcmp(text1.value, "0123456789012345678901234567890") == 0);
		CR_CHECK(text1.value[sizeof(text1.value) - 1] == '\0');
		CR_CHECK(std::strcmp(audio1.value, "zhTW") == 0);
		CR_CHECK(audio1.value[sizeof(audio1.value) - 1] == '\0');

		source.text = "[d2rloader]\ntext_locale = \"enUS\"\naudio_locale = \"0123456789012345678901234567890\"\n";
		host.Refresh();
		const auto text2  = served.textLocaleValue();
		const auto audio2 = served.audioLocaleValue();
		CR_CHECK(std::strcmp(text2.value, "enUS") == 0);
		CR_CHECK(text2.value[sizeof(text2.value) - 1] == '\0');
		CR_CHECK(std::strcmp(audio2.value, "0123456789012345678901234567890") == 0);
		CR_CHECK(audio2.value[sizeof(audio2.value) - 1] == '\0');

		source.text = "[d2rloader]\n";
		host.Refresh();
		CR_CHECK(std::strcmp(served.textLocaleValue().value, "") == 0);
		CR_CHECK(std::strcmp(served.audioLocaleValue().value, "") == 0);
	}

	CR_CHECK(std::strcmp(served.modName(), "") == 0);
	CR_CHECK(std::strcmp(served.textLocaleValue().value, "") == 0);
	CR_CHECK(std::strcmp(served.audioLocaleValue().value, "") == 0);
}

void test_debug_mode_binding() {
	const Served served;
	CR_CHECK(served.debugMode());
	{
		SettingsHost host(SettingsHostSources {});
		CR_CHECK(host.Install());
		CR_CHECK(served.debugMode());
	}
	{
		SettingsHostSources sources {};
		sources.debugMode = false;
		SettingsHost host(sources);
		CR_CHECK(host.Install());
		CR_CHECK(!served.debugMode());
	}
	CR_CHECK(served.debugMode());
	{
		SettingsHostSources sources {};
		sources.debugMode = true;
		SettingsHost host(sources);
		CR_CHECK(host.Install());
		CR_CHECK(served.debugMode());
	}
}

} // namespace

int main() {
	test_defaults_without_a_host();
	test_mod_values_are_served();
	test_alias_and_canonical_precedence();
	test_invalid_file_is_rejected_whole();
	test_save_format_is_fixed_by_the_first_refresh();
	test_mod_settings_file();
	test_mod_name_and_locale_value_bindings();
	test_debug_mode_binding();
	std::fprintf(stderr, "Tests: %d assertions, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
	return cr_test::g_tests_failed ? 1 : 0;
}
