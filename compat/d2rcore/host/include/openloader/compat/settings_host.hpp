/*
 * settings_host.hpp -- The host side of the [d2rcore.*] mod settings the compat groups read.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_SETTINGS_HOST_HPP
#define OPENLOADER_COMPAT_SETTINGS_HOST_HPP

#include "host_sources.hpp"
#include "items_types.h"
#include "noname_types.h"
#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

namespace openloader::compat {

// A mod's d2rloader.toml on disk. An empty path means no mod is active.
class ModSettingsFile final : public ModSettingsSource {
public:
	explicit ModSettingsFile(std::filesystem::path file) : file_(std::move(file)) {}
	[[nodiscard]] std::optional<core::ConfigDocument> read() override;

private:
	std::filesystem::path file_;
};

// The values served to the compat groups; the initial ones are the shipped defaults.
struct ModSettings {
	bool                            extendedSaves                               = false;
	int32_t                         addSharedTabs                               = 0;  // unvalidated; the stash group checks the range
	uint32_t                        setMaterialsLimit                           = 99;
	uint32_t                        floorItemDisplayLimit                       = 32;
	ol::cr::items::ItemSettings     items {false, false, true, true};
	bool                            playerEnableRespec                          = false;
	bool                            playerAlwaysEnableRotwLegacyGraphicsKeybind = false;
	bool                            alwaysGenerateNewMaps                       = false;
	ol::cr::noname::AutomapSettings automap {};
	std::array<char, 32>            textLocale {};
	std::array<char, 32>            audioLocale {};
};
static_assert(std::is_trivially_copyable_v<ModSettings>, "ModSettings must stay trivially copyable for noexcept Current()");

// Everything is optional; `settings` and `log` are borrowed and must outlive Uninstall.
struct SettingsHostSources {
	ModSettingsSource* settings = nullptr;
	LogSink*           log      = nullptr;
	std::string        modSettingsFile;  // UTF-8 path of the active mod's d2rloader.toml, "" without a mod
	std::string        modDataDir;       // UTF-8 path of the active mod's data root, "" without a mod
};

struct HostBinding {
	const char*           name;
	ol_cr_binding_kind_t  kind;
	ol_cr_binding_value_t value;
};

// Serves `core.settings.*`, `svc.settings.items`, `core.config.floor_item_display_limit` and the `core.paths.mod_*`
// bindings. A file that fails to parse or holds an invalid value is rejected whole: the previous good settings stay, or
// the defaults before any good load. The save format is fixed by the first Refresh, which must precede registration.
class SettingsHost {
public:
	explicit SettingsHost(SettingsHostSources sources);
	~SettingsHost();
	SettingsHost(const SettingsHost&)            = delete;
	SettingsHost& operator=(const SettingsHost&) = delete;

	void Refresh() noexcept;

	// Makes this the host that the entries of Table() answer for; false while another host is installed.
	[[nodiscard]] bool Install() noexcept;
	void               Uninstall() noexcept;

	// Process-wide entries that answer the installed host, or the defaults while none is.
	[[nodiscard]] static std::span<const HostBinding> Table() noexcept;

	// Registers every entry of Table().
	[[nodiscard]] static bool Bind(ol_cr_bindings_t* bindings) noexcept;

	[[nodiscard]] ModSettings Current() const noexcept;

private:
	struct Entries;
	friend struct Entries;

	void Publish() noexcept;
	void Say(bool warning, const std::string& text) noexcept;

	SettingsHostSources sources_;
	mutable std::mutex  lock_;
	ModSettings         current_;
	bool                refreshed_ = false;
	bool                loaded_    = false;
	bool                installed_ = false;
};

}

#endif
