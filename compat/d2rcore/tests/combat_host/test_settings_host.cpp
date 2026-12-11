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
	uint32_t floorLimit() const {
		auto* p = static_cast<uint32_t*>(ol_cr_bindings_get_var(bindings.get(), "core.config.floor_item_display_limit"));
		CR_CHECK(p != nullptr);
		return p ? *p : 0;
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
}

void test_mod_values_are_served() {
	Source source;
	Log log;
	source.text = kModFile;
	const Served served;
	{
		SettingsHost host(SettingsHostSources {&source, &log, "mod.toml", "mod-data"});
		host.Refresh();
		CR_CHECK(host.Install());
		CR_CHECK(served.extended());
		CR_CHECK_EQ(served.tabs(), 2);
		CR_CHECK_EQ(served.materials(), 200u);
		CR_CHECK(!served.items().item_stat_ranges);
		CR_CHECK(served.items().show_ground_sockets);
		CR_CHECK_EQ(served.floorLimit(), 64u);
		CR_CHECK(std::strcmp(served.fn<const char*()>("core.paths.mod_settings_file")(), "mod.toml") == 0);
		CR_CHECK(std::strcmp(served.fn<const char*()>("core.paths.mod_data_dir")(), "mod-data") == 0);

		SettingsHost other(SettingsHostSources {});
		CR_CHECK(!other.Install());
	}
	CR_CHECK(!served.extended());
	CR_CHECK_EQ(served.floorLimit(), 32u);
}

void test_invalid_file_is_rejected_whole() {
	for (const char* bad : {"[d2rcore.save_format]\nmode = \"Extended\"\n", "[d2rcore.stash]\nadd_shared_tabs = \"2\"\n",
	                        "not toml ="}) {
		Source source;
		Log log;
		source.text = bad;
		SettingsHost host(SettingsHostSources {&source, &log, {}, {}});
		host.Refresh();
		CR_CHECK(!host.Current().extendedSaves);
		CR_CHECK_EQ(host.Current().addSharedTabs, 0);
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

} // namespace

int main() {
	test_defaults_without_a_host();
	test_mod_values_are_served();
	test_invalid_file_is_rejected_whole();
	test_save_format_is_fixed_by_the_first_refresh();
	test_mod_settings_file();
	std::fprintf(stderr, "Tests: %d assertions, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
	return cr_test::g_tests_failed ? 1 : 0;
}
