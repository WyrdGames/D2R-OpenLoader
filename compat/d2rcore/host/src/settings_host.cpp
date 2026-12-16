// SPDX-License-Identifier: LGPL-3.0-or-later
#include "openloader/compat/settings_host.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <exception>
#include <limits>
#include <string_view>
#include <utility>

namespace openloader::compat {

namespace {

std::atomic<SettingsHost*> g_active {nullptr};

alignas(std::atomic_ref<uint32_t>::required_alignment) uint32_t g_floorLimit = ModSettings {}.floorItemDisplayLimit;

constexpr std::size_t kLocaleBufferSize = 32;
std::mutex            g_publishLock;
char                  g_textLocale[kLocaleBufferSize]  = {};
char                  g_audioLocale[kLocaleBufferSize] = {};

void CopyLocale(std::array<char, kLocaleBufferSize>& dst, std::string_view src) noexcept {
	const std::size_t n = (std::min)(src.size(), kLocaleBufferSize - 1);
	std::memcpy(dst.data(), src.data(), n);
	std::memset(dst.data() + n, 0, kLocaleBufferSize - n);
}

void CopyLocale(char (&dst)[kLocaleBufferSize], const std::array<char, kLocaleBufferSize>& src) noexcept {
	std::memcpy(dst, src.data(), kLocaleBufferSize);
	dst[kLocaleBufferSize - 1] = '\0';
}

static_assert(std::is_trivially_copyable_v<ol::cr::noname::LocaleCode>);
static_assert(sizeof(ol::cr::noname::LocaleCode::value) == kLocaleBufferSize);

ol::cr::noname::LocaleCode ToLocaleCode(const std::array<char, kLocaleBufferSize>& src) noexcept {
	ol::cr::noname::LocaleCode out {};
	CopyLocale(out.value, src);
	return out;
}

class Reader {
public:
	explicit Reader(const core::ConfigDocument& document) : document_(document) {}

	void Bool(const char* key, bool& out) {
		const auto value = document_.GetBool(key);
		if (Accept(key, value.status, "true or false")) {
			out = value.value;
		}
	}

	template <typename T>
	void Int(const char* key, int64_t min, int64_t max, T& out) {
		const auto value = document_.GetInt(key, min, max);
		if (Accept(key, value.status, "an integer in range")) {
			out = static_cast<T>(value.value);
		}
	}

	void LocaleString(const char* key, std::array<char, kLocaleBufferSize>& out) {
		const auto value = document_.GetString(key);
		if (Accept(key, value.status, "a string")) {
			if (value.value.size() > kLocaleBufferSize - 1) {
				Reject(key, "a string of at most " + std::to_string(kLocaleBufferSize - 1) + " characters");
				return;
			}
			CopyLocale(out, value.value);
		}
	}

	void SaveFormat(const char* key, bool& extended) {
		const auto value = document_.GetString(key);
		if (value.status == core::ConfigStatus::Missing) {
			return;
		}
		if (value.ok() && (value.value == "retail" || value.value == "extended")) {
			extended = value.value == "extended";
		} else {
			Reject(key, "\"retail\" or \"extended\"");
		}
	}

	[[nodiscard]] const std::string& problem() const noexcept { return problem_; }

private:
	bool Accept(const char* key, core::ConfigStatus status, const char* expected) {
		if (status == core::ConfigStatus::Ok) {
			return true;
		}
		if (status != core::ConfigStatus::Missing) {
			Reject(key, expected);
		}
		return false;
	}

	void Reject(const char* key, std::string_view expected) {
		if (problem_.empty()) {
			problem_ = std::string(key) + " must be " + std::string(expected);
		}
	}

	const core::ConfigDocument& document_;
	std::string                 problem_;
};

bool Parse(const core::ConfigDocument& document, ModSettings& out, std::string& problem) {
	if (!document.ok()) {
		problem = document.error();
		return false;
	}
	constexpr int64_t kU32Max = (std::numeric_limits<uint32_t>::max)();
	Reader            read(document);
	read.SaveFormat("d2rcore.save_format.mode", out.extendedSaves);
	read.Int("d2rcore.stash.add_shared_tabs", (std::numeric_limits<int32_t>::min)(),
	         (std::numeric_limits<int32_t>::max)(), out.addSharedTabs);
	read.Int("d2rcore.stash.set_materials_limit", 0, kU32Max, out.setMaterialsLimit);
	read.Int("d2rcore.items.floor_item_display_limit", 0, kU32Max, out.floorItemDisplayLimit);
	read.Bool("d2rcore.items.show_ground_sockets", out.items.show_ground_sockets);
	read.Bool("d2rcore.items.display_item_levels", out.items.display_item_levels);
	read.Bool("d2rcore.items.item_stat_ranges", out.items.item_stat_ranges);
	read.Bool("d2rcore.items.maximum_sockets", out.items.maximum_sockets);
	read.Bool("d2rcore.player.enable_respec", out.playerEnableRespec);
	read.Bool("d2rcore.player.always_enable_rotw_legacy_graphics_keybind", out.playerAlwaysEnableRotwLegacyGraphicsKeybind);
	read.Bool("d2rcore.automap.show_area_name", out.automap.show_area_name);
	read.Bool("d2rcore.automap.show_game_version", out.automap.show_game_version);
	read.Bool("d2rcore.automap.show_game_difficulty", out.automap.show_game_difficulty);
	read.Bool("d2rcore.automap.show_game_ip_address", out.automap.show_game_ip_address);
	read.Bool("d2rcore.automap.show_game_type_expansion", out.automap.show_game_type_expansion);
	read.Bool("d2rcore.automap.show_game_id", out.automap.show_game_id);
	read.Bool("d2rcore.automap.show_current_mod", out.automap.show_current_mod);
	read.Bool("rl.always_generate_new_maps", out.alwaysGenerateNewMaps);
	read.Bool("d2rloader.always_generate_new_maps", out.alwaysGenerateNewMaps);
	read.LocaleString("rl.text_locale", out.textLocale);
	read.LocaleString("d2rcore.locale.text_locale", out.textLocale);
	read.LocaleString("d2rloader.text_locale", out.textLocale);
	read.LocaleString("rl.audio_locale", out.audioLocale);
	read.LocaleString("d2rcore.locale.audio_locale", out.audioLocale);
	read.LocaleString("d2rloader.audio_locale", out.audioLocale);
	problem = read.problem();
	return problem.empty();
}

}

std::optional<core::ConfigDocument> ModSettingsFile::read() {
	if (file_.empty()) {
		return std::nullopt;
	}
	return core::ConfigDocument::ReadFile(file_);
}

struct SettingsHost::Entries {
	static ModSettings Now() noexcept {
		const SettingsHost* host = g_active.load(std::memory_order_acquire);
		return host ? host->Current() : ModSettings {};
	}
	static bool                        SaveFormatExtended() { return Now().extendedSaves; }
	static int32_t                     AddSharedTabs() { return Now().addSharedTabs; }
	static uint32_t                    SetMaterialsLimit() { return Now().setMaterialsLimit; }
	static ol::cr::items::ItemSettings     Items() { return Now().items; }
	static bool                            PlayerEnableRespec() { return Now().playerEnableRespec; }
	static bool                            PlayerAlwaysEnableRotwLegacyGraphicsKeybind() { return Now().playerAlwaysEnableRotwLegacyGraphicsKeybind; }
	static bool                            AlwaysGenerateNewMaps() { return Now().alwaysGenerateNewMaps; }
	static ol::cr::noname::AutomapSettings Automap() { return Now().automap; }
	static const char* ModSettingsPath() {
		const SettingsHost* host = g_active.load(std::memory_order_acquire);
		return host ? host->sources_.modSettingsFile.c_str() : "";
	}
	static const char* ModDataDir() {
		const SettingsHost* host = g_active.load(std::memory_order_acquire);
		return host ? host->sources_.modDataDir.c_str() : "";
	}
	static const char* ModName() {
		const SettingsHost* host = g_active.load(std::memory_order_acquire);
		return host ? host->sources_.modName.c_str() : "";
	}
	static bool DebugMode() {
		const SettingsHost* host = g_active.load(std::memory_order_acquire);
		return host ? host->sources_.debugMode : true;
	}
	static ol::cr::noname::LocaleCode TextLocale() { return ToLocaleCode(Now().textLocale); }
	static ol::cr::noname::LocaleCode AudioLocale() { return ToLocaleCode(Now().audioLocale); }
};

namespace {

template <typename F>
HostBinding Function(const char* name, F* f) noexcept {
	ol_cr_binding_value_t value {};
	value.fn = reinterpret_cast<void (*)(void)>(f);
	return {name, OL_CR_BIND_FN, value};
}

HostBinding Variable(const char* name, void* address) noexcept {
	ol_cr_binding_value_t value {};
	value.var = address;
	return {name, OL_CR_BIND_VAR, value};
}

}

std::span<const HostBinding> SettingsHost::Table() noexcept {
	static const HostBinding table[] = {
		Function("core.settings.save_format_extended", &Entries::SaveFormatExtended),
		Function("core.settings.add_shared_tabs", &Entries::AddSharedTabs),
		Function("core.settings.stash_set_materials_limit", &Entries::SetMaterialsLimit),
		Function("svc.settings.items", &Entries::Items),
		Function("core.paths.mod_settings_file", &Entries::ModSettingsPath),
		Function("core.paths.mod_data_dir", &Entries::ModDataDir),
		Function("core.mod.name", &Entries::ModName),
		Variable("core.config.floor_item_display_limit", &g_floorLimit),
		Function("core.settings.player_enable_respec", &Entries::PlayerEnableRespec),
		Function("core.settings.player_always_enable_rotw_legacy_graphics_keybind", &Entries::PlayerAlwaysEnableRotwLegacyGraphicsKeybind),
		Function("core.settings.always_generate_new_maps", &Entries::AlwaysGenerateNewMaps),
		Function("core.settings.automap", &Entries::Automap),
		Function("core.settings.text_locale", &Entries::TextLocale),
		Function("core.settings.audio_locale", &Entries::AudioLocale),
		Function("core.settings.debug_mode", &Entries::DebugMode),
		Variable("core.config.text_locale", g_textLocale),
		Variable("core.config.audio_locale", g_audioLocale),
	};
	return table;
}

bool SettingsHost::Bind(ol_cr_bindings_t* bindings) noexcept {
	bool bound = bindings != nullptr;
	for (const HostBinding& entry : Table()) {
		bound = bound && ol_cr_bindings_set(bindings, entry.name, entry.kind, entry.value);
	}
	return bound;
}

SettingsHost::SettingsHost(SettingsHostSources sources) : sources_(std::move(sources)) {}

SettingsHost::~SettingsHost() {
	Uninstall();
}

bool SettingsHost::Install() noexcept {
	const std::lock_guard<std::mutex> guard(g_publishLock);
	SettingsHost*                     none = nullptr;
	if (!g_active.compare_exchange_strong(none, this, std::memory_order_acq_rel)) {
		return none == this;
	}
	installed_           = true;
	const ModSettings snap = Current();
	std::atomic_ref<uint32_t>(g_floorLimit).store(snap.floorItemDisplayLimit, std::memory_order_relaxed);
	CopyLocale(g_textLocale, snap.textLocale);
	CopyLocale(g_audioLocale, snap.audioLocale);
	return true;
}

void SettingsHost::Uninstall() noexcept {
	const std::lock_guard<std::mutex> guard(g_publishLock);
	if (!installed_) {
		return;
	}
	SettingsHost* self = this;
	g_active.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
	installed_ = false;
	std::atomic_ref<uint32_t>(g_floorLimit).store(ModSettings {}.floorItemDisplayLimit, std::memory_order_relaxed);
	std::memset(g_textLocale, 0, sizeof(g_textLocale));
	std::memset(g_audioLocale, 0, sizeof(g_audioLocale));
}

ModSettings SettingsHost::Current() const noexcept {
	const std::lock_guard<std::mutex> guard(lock_);
	return current_;
}

void SettingsHost::Publish() noexcept {
	const std::lock_guard<std::mutex> guard(g_publishLock);
	if (installed_ && g_active.load(std::memory_order_acquire) == this) {
		const ModSettings snap = Current();
		std::atomic_ref<uint32_t>(g_floorLimit).store(snap.floorItemDisplayLimit, std::memory_order_relaxed);
		CopyLocale(g_textLocale, snap.textLocale);
		CopyLocale(g_audioLocale, snap.audioLocale);
	}
}

void SettingsHost::Say(bool warning, const std::string& text) noexcept {
	if (!sources_.log) {
		return;
	}
	try {
		warning ? sources_.log->warn(text.c_str()) : sources_.log->info(text.c_str());
	} catch (...) {
	}
}

void SettingsHost::Refresh() noexcept {
	try {
		ModSettings next;
		std::string problem;
		bool        modActive = false;
		bool        good      = true;
		if (sources_.settings) {
			try {
				if (const std::optional<core::ConfigDocument> document = sources_.settings->read()) {
					modActive = true;
					good      = Parse(*document, next, problem);
				}
			} catch (const std::exception& e) {
				good    = false;
				problem = e.what();
			}
		}
		bool keptPrevious  = false;
		bool formatChanged = false;
		{
			const std::lock_guard<std::mutex> guard(lock_);
			if (!good) {
				keptPrevious = loaded_;
				next         = loaded_ ? current_ : ModSettings {};
			}
			if (refreshed_ && next.extendedSaves != current_.extendedSaves) {
				formatChanged      = true;
				next.extendedSaves = current_.extendedSaves;
			}
			current_   = next;
			refreshed_ = true;
			loaded_    = good ? modActive : loaded_;
		}
		Publish();
		if (!good) {
			Say(true, "d2rloader.toml is incorrect, invalid, or badly formatted (" + problem + ").");
			Say(true, keptPrevious ? "The previous working settings are still active." : "The default settings are active.");
		}
		if (formatChanged) {
			Say(true, "[d2rcore.save_format] mode changed; restart the game to apply it.");
		}
	} catch (...) {
		Say(true, "d2rloader.toml could not be read; the settings are unchanged.");
	}
}

}
