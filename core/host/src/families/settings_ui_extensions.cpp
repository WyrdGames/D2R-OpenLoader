#include <openloader/core/settings_ui.h>

#include <openloader/core/core.h>
#include <openloader/core/discovery.h>
#include <openloader/core/log.h>
#include <openloader/core/plugin_settings_store.h>
#include <openloader/core/settings_ui_layout.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core::settings_ui {

static_assert(kMaxExtensionPluginSettingSlots == kMaxPluginSettingSlots,
              "the Extensions layout must carry one row set per plugin setting slot");

namespace {

constexpr std::string_view kPluginSettingKeyPrefix = "PluginSetting_";
constexpr std::string_view kEditPluginSettingAction = "EditPluginSetting_";
constexpr size_t           kMaxPluginHelpText       = 320;

[[nodiscard]] std::optional<size_t> ParseSlotIndex(std::string_view text) noexcept {
	size_t     slot = 0;
	const auto res  = std::from_chars(text.data(), text.data() + text.size(), slot);
	if (text.empty() || res.ec != std::errc {} || res.ptr != text.data() + text.size() || slot >= kMaxPluginSettingSlots) {
		return std::nullopt;
	}
	return slot;
}

[[nodiscard]] std::optional<size_t> ParseSlotKey(std::string_view key, std::string_view prefix) noexcept {
	if (!key.starts_with(prefix)) {
		return std::nullopt;
	}
	return ParseSlotIndex(key.substr(prefix.size()));
}

[[nodiscard]] std::string SlotName(const char* prefix, size_t slot, const char* suffix = "") {
	char name[64] {};
	std::snprintf(name, sizeof(name), "%s%zu%s", prefix, slot, suffix);
	return name;
}

[[nodiscard]] bool HasFlag(const PluginSettingDescriptor& desc, uint32_t flag) noexcept {
	return (desc.flags & flag) != 0;
}

[[nodiscard]] std::string SlotLabel(const PluginSettingDescriptor& desc) {
	std::string out = desc.label.empty() ? desc.key : desc.label;
	if (HasFlag(desc, OL_SETTING_FLAG_RESTART)) {
		out += " *";
	}
	if (HasFlag(desc, OL_SETTING_FLAG_READONLY)) {
		out += " [Read-Only]";
	}
	return out;
}

[[nodiscard]] bool IsEditingSlot(const PluginSettingsDraftState& drafts, const PluginSettingsPage& page,
                                 const PluginSettingDescriptor& desc) noexcept {
	return drafts.editing && drafts.editingPageId == page.pageId && drafts.editingKey == desc.key;
}

[[nodiscard]] std::string PluginHelpText(const PluginSettingsDraftState& drafts) {
	if (drafts.editing) {
		return "Type value and press Enter to confirm, or Esc to cancel.";
	}
	std::string out;
	for (size_t i = 0; i < kMaxPluginSettingSlots; ++i) {
		const PluginSettingDescriptor* desc = drafts.SlotSetting(i);
		if (desc == nullptr || desc->help.empty()) {
			continue;
		}
		if (!out.empty()) {
			out += "  |  ";
		}
		out += (desc->label.empty() ? desc->key : desc->label) + ": " + desc->help;
	}
	if (out.size() > kMaxPluginHelpText) {
		out.resize(kMaxPluginHelpText - 3);
		while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) {
			out.pop_back();
		}
		if (!out.empty() && static_cast<unsigned char>(out.back()) >= 0xC0) {
			out.pop_back();
		}
		out += "...";
	}
	return out;
}

void SetChildText(const NativeUiWidgetBindings& b, void* container, const char* name, std::string_view text) noexcept {
	if (void* widget = FindChild(b, container, name); widget != nullptr) {
		SetTextBoxText(b, widget, text);
	}
}

void ShowChild(const NativeUiWidgetBindings& b, void* container, const char* name, bool show) noexcept {
	if (void* widget = FindChild(b, container, name); widget != nullptr) {
		SetWidgetVisible(b, widget, show);
	}
}

// A shown button stays active even when disabled so controller focus does not dead-end on it.
void ShowButton(const NativeUiWidgetBindings& b, void* container, const char* name, bool show, bool enabled) noexcept {
	if (void* btn = FindChild(b, container, name); btn != nullptr) {
		SetWidgetVisible(b, btn, show);
		SetWidgetEnabled(b, btn, show);
		SetButtonEnabled(b, btn, show && enabled);
	}
}

void SetCarousel(const NativeUiWidgetBindings& b, void* container, std::string_view baseName, std::string_view value,
                 bool arrowsEnabled) noexcept {
	const std::string base(baseName);
	ShowButton(b, container, (base + "Left").c_str(), true, arrowsEnabled);
	ShowButton(b, container, (base + "Right").c_str(), true, arrowsEnabled);
	SetChildText(b, container, (base + "Value").c_str(), value);
}

[[nodiscard]] std::string SlotValueText(const PluginSettingsDraftState& drafts, const PluginSettingsPage& page,
                                        const PluginSettingDescriptor& desc) {
	if (desc.kind == OL_SETTING_HEADER) {
		return {};
	}
	const std::string display = drafts.FormatSettingDisplayValue(page, desc);
	if (desc.kind == OL_SETTING_BOOL) {
		return display == "true" ? "ON" : "OFF";
	}
	if (!PluginSettingsDraftState::IsFreeEntrySetting(desc)) {
		return display;
	}
	return (IsEditingSlot(drafts, page, desc) ? "[TYPING] " : "[EDIT] ") + display;
}

void SyncPluginSettingsWidgets(const NativeUiWidgetBindings& b, void* container,
                               const PluginSettingsDraftState& drafts) {
	const PluginSettingsPage* page     = drafts.ActivePage();
	const bool                hasPages = page != nullptr;

	std::string title = "No plugin settings";
	if (hasPages) {
		title = page->title;
		if (drafts.pages.size() > 1) {
			title += " (" + std::to_string(drafts.selectedPageIndex + 1) + "/" + std::to_string(drafts.pages.size()) + ")";
		}
	}
	SetCarousel(b, container, "ExtPlgPage", title, drafts.pages.size() > 1);

	const size_t sections = hasPages ? drafts.PaginationPageCount() : 1;
	const size_t section  = hasPages ? drafts.paginationIndex + 1 : 1;
	SetCarousel(b, container, "ExtPlgSection", std::to_string(section) + " / " + std::to_string(sections), sections > 1);

	SetCheckboxPairState(b, container, "ExtPlgShowAdvanced", drafts.showAdvanced,
	                     hasPages && drafts.ActivePageHasAdvancedSettings());

	const std::string help = hasPages ? PluginHelpText(drafts) : std::string {};
	ShowChild(b, container, "ExtPlgHelpRow", !help.empty());
	if (!help.empty()) {
		SetChildText(b, container, "ExtPlgHelp", help);
	}

	const bool restartNote =
		hasPages && std::any_of(page->settings.begin(), page->settings.end(), [](const PluginSettingDescriptor& d) {
			return HasFlag(d, OL_SETTING_FLAG_RESTART);
		});
	ShowChild(b, container, "ExtPlgRestartNoteRow", restartNote);

	for (size_t i = 0; i < kMaxPluginSettingSlots; ++i) {
		const PluginSettingDescriptor* desc = hasPages ? drafts.SlotSetting(i) : nullptr;
		ShowChild(b, container, SlotName("ExtPlgSlotRow", i).c_str(), desc != nullptr);
		if (desc == nullptr) {
			continue;
		}
		const std::string base     = SlotName("ExtPlgSlot", i);
		const bool        editable = desc->kind != OL_SETTING_HEADER && !HasFlag(*desc, OL_SETTING_FLAG_READONLY);
		SetChildText(b, container, (base + "Label").c_str(),
		             desc->kind == OL_SETTING_HEADER ? desc->label : SlotLabel(*desc));
		SetCarousel(b, container, base, SlotValueText(drafts, *page, *desc), editable);
	}
}

struct PatchEntry {
	bool        isMod = false;
	std::string filename;
};

[[nodiscard]] bool IsPatchExtension(std::string_view ext) noexcept {
	return EqualsIgnoreAsciiCase(ext, ".toml") || EqualsIgnoreAsciiCase(ext, ".json")
	       || EqualsIgnoreAsciiCase(ext, ".patch");
}

void CollectPatches(const std::filesystem::path& directory, bool isMod, std::vector<PatchEntry>& out) {
	if (directory.empty()) {
		return;
	}
	std::error_code ec;
	if (!std::filesystem::is_directory(directory, ec) || ec) {
		return;
	}
	std::vector<std::string> names;
	std::filesystem::directory_iterator it(directory, ec);
	if (ec) {
		return;
	}
	for (const auto& entry : it) {
		std::error_code entryEc;
		if (!entry.is_regular_file(entryEc) || entryEc) {
			continue;
		}
		const std::string ext = Narrow(entry.path().extension().native());
		if (!IsPatchExtension(ext)) {
			continue;
		}
		names.push_back(Narrow(entry.path().filename().native()));
	}
	std::sort(names.begin(), names.end());
	for (std::string& name : names) {
		out.push_back({isMod, std::move(name)});
	}
}

[[nodiscard]] std::string FormatPluginKind(const LoadedPlugin& plugin) {
	if (plugin.kind == PluginKind::OpenApi) {
		return "OpenAPI";
	}
	if (plugin.abi != 0) {
		return "Compat ABI " + std::to_string(plugin.abi);
	}
	return "Compat ABI";
}

[[nodiscard]] std::string FormatPluginTitle(const LoadedPlugin& plugin) {
	const std::string_view name =
		!plugin.name.empty() ? std::string_view(plugin.name)
		                     : (!plugin.id.empty() ? std::string_view(plugin.id) : std::string_view("(unnamed)"));
	std::string out(name);
	if (!plugin.version.empty()) {
		out += ' ';
		out += plugin.version;
	}
	out += plugin.faulted ? " [Faulted]" : " [Loaded]";
	return out;
}

[[nodiscard]] std::string FormatPluginMeta(const LoadedPlugin& plugin) {
	std::string out;
	out.reserve(96);
	out += plugin.scope == D2RL::LoadScope::Mod ? "Mod" : "Global";
	out += " | ";
	out += FormatPluginKind(plugin);
	out += " | ";
	out += !plugin.author.empty() ? plugin.author : "Unknown";
	return out;
}

struct ExtensionScopes {
	bool        hasMod = false;
	ScopeLayout globalScope;
	ScopeLayout modScope;
};

[[nodiscard]] bool IsEditingSlotIndex(const PluginSettingsDraftState& drafts, size_t slot) noexcept {
	const PluginSettingsPage*      page = drafts.ActivePage();
	const PluginSettingDescriptor* desc = drafts.SlotSetting(slot);
	return page != nullptr && desc != nullptr && IsEditingSlot(drafts, *page, *desc);
}

void ToggleInlineEdit(PluginSettingsDraftState& drafts, size_t slot) {
	if (IsEditingSlotIndex(drafts, slot)) {
		(void)drafts.CommitInlineEdit();
	} else {
		(void)drafts.BeginInlineEdit(slot);
	}
}

// A slot is one carousel: a bool flips either way, and a free-entry value opens for typing with < while > still steps numbers.
void StepPluginSlot(PluginSettingsDraftState& drafts, size_t slot, int delta) {
	const PluginSettingDescriptor* desc = drafts.SlotSetting(slot);
	if (desc == nullptr || delta == 0) {
		return;
	}
	if (desc->kind == OL_SETTING_BOOL) {
		(void)drafts.ToggleBool(slot);
	} else if (!PluginSettingsDraftState::IsFreeEntrySetting(*desc)) {
		(void)drafts.StepSetting(slot, delta);
	} else if (delta < 0 || IsEditingSlotIndex(drafts, slot) || desc->kind == OL_SETTING_STRING) {
		ToggleInlineEdit(drafts, slot);
	} else {
		(void)drafts.StepSetting(slot, delta);
	}
}

[[nodiscard]] ExtensionScopes ResolveExtensionScopes(const SettingsUiRuntimeContext& ctx) {
	LoaderSettings scopeSettings {};
	scopeSettings.gameDirectory = ctx.gameRoot;
	scopeSettings.activeMod     = Narrow(ctx.activeMod);

	ExtensionScopes scopes;
	scopes.hasMod      = !ctx.activeMod.empty();
	scopes.globalScope = ResolveScope(scopeSettings, D2RL::LoadScope::Global);
	if (scopes.hasMod) {
		scopes.modScope = ResolveScope(scopeSettings, D2RL::LoadScope::Mod);
	}
	return scopes;
}

}

void SyncExtensionsTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer, const SettingsUiRuntimeContext& ctx,
                              const PluginSettingsDraftState& pluginDrafts) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		SyncPluginSettingsWidgets(b, tabContainer, pluginDrafts);

		const ExtensionScopes scopes = ResolveExtensionScopes(ctx);

		ShowButton(b, tabContainer, "ExtOpenModPluginsBtn", true, scopes.hasMod);
		ShowButton(b, tabContainer, "ExtOpenGlobalPluginsBtn", true, true);
		ShowButton(b, tabContainer, "ExtOpenModPatchesBtn", true, scopes.hasMod);
		ShowButton(b, tabContainer, "ExtOpenGlobalPatchesBtn", true, true);

		const auto plugins = ctx.core.LoadedPlugins();
		if (void* emptyRow = FindChild(b, tabContainer, "ExtPluginsEmptyRow"); emptyRow != nullptr) {
			SetWidgetVisible(b, emptyRow, plugins.empty());
		}
		if (plugins.empty()) {
			if (void* emptyText = FindChild(b, tabContainer, "ExtPluginsEmpty"); emptyText != nullptr) {
				SetTextBoxText(b, emptyText, "No plugins loaded.");
			}
		}

		for (size_t i = 0; i < kMaxExtensionSlots; ++i) {
			char rowName[32] {};
			char nameWidget[32] {};
			char metaWidget[32] {};
			std::snprintf(rowName, sizeof(rowName), "ExtPluginRow%zu", i);
			std::snprintf(nameWidget, sizeof(nameWidget), "ExtPluginName%zu", i);
			std::snprintf(metaWidget, sizeof(metaWidget), "ExtPluginMeta%zu", i);

			void* row = FindChild(b, tabContainer, rowName);
			if (i < plugins.size()) {
				SetWidgetVisible(b, row, true);
				if (void* w = FindChild(b, tabContainer, nameWidget); w != nullptr) {
					SetTextBoxText(b, w, FormatPluginTitle(plugins[i]));
				}
				if (void* w = FindChild(b, tabContainer, metaWidget); w != nullptr) {
					std::string meta = FormatPluginMeta(plugins[i]);
					if (i + 1 == kMaxExtensionSlots && plugins.size() > kMaxExtensionSlots) {
						meta += " (+" + std::to_string(plugins.size() - kMaxExtensionSlots) + " more)";
					}
					SetTextBoxText(b, w, meta);
				}
			} else {
				SetWidgetVisible(b, row, false);
			}
		}

		const std::filesystem::path globalPatchesDir = scopes.globalScope.loaderDirectory / L"patches";
		const std::filesystem::path modPatchesDir =
			scopes.hasMod ? (scopes.modScope.loaderDirectory / L"patches") : std::filesystem::path {};

		std::vector<PatchEntry> patches;
		if (scopes.hasMod) {
			CollectPatches(modPatchesDir, true, patches);
		}
		CollectPatches(globalPatchesDir, false, patches);

		if (void* emptyRow = FindChild(b, tabContainer, "ExtPatchesEmptyRow"); emptyRow != nullptr) {
			SetWidgetVisible(b, emptyRow, patches.empty());
		}
		if (patches.empty()) {
			if (void* emptyText = FindChild(b, tabContainer, "ExtPatchesEmpty"); emptyText != nullptr) {
				SetTextBoxText(b, emptyText, "No patches found.");
			}
		}

		for (size_t i = 0; i < kMaxExtensionSlots; ++i) {
			char rowName[32] {};
			char nameWidget[32] {};
			char scopeWidget[32] {};
			std::snprintf(rowName, sizeof(rowName), "ExtPatchRow%zu", i);
			std::snprintf(nameWidget, sizeof(nameWidget), "ExtPatchName%zu", i);
			std::snprintf(scopeWidget, sizeof(scopeWidget), "ExtPatchScope%zu", i);

			void* row = FindChild(b, tabContainer, rowName);
			if (i < patches.size()) {
				SetWidgetVisible(b, row, true);
				if (void* w = FindChild(b, tabContainer, nameWidget); w != nullptr) {
					SetTextBoxText(b, w, patches[i].filename);
				}
				if (void* w = FindChild(b, tabContainer, scopeWidget); w != nullptr) {
					std::string scopeText = patches[i].isMod ? "[Mod]" : "[Global]";
					if (i + 1 == kMaxExtensionSlots && patches.size() > kMaxExtensionSlots) {
						scopeText += " (+" + std::to_string(patches.size() - kMaxExtensionSlots) + ")";
					}
					SetTextBoxText(b, w, scopeText);
				}
			} else {
				SetWidgetVisible(b, row, false);
			}
		}
	} catch (...) {
	}
}

bool HandleExtensionsToggle(PluginSettingsDraftState& pluginDrafts, std::string_view key) noexcept {
	const std::optional<size_t> slot = ParseSlotKey(key, kPluginSettingKeyPrefix);
	if (key != "PluginShowAdvanced" && !slot) {
		return false;
	}
	try {
		if (slot) {
			(void)pluginDrafts.ToggleBool(*slot);
		} else {
			(void)pluginDrafts.ToggleShowAdvanced();
		}
	} catch (...) {
	}
	return true;
}

bool HandleExtensionsStep(PluginSettingsDraftState& pluginDrafts, std::string_view key, int delta) noexcept {
	const std::optional<size_t> slot = ParseSlotKey(key, kPluginSettingKeyPrefix);
	if (key != "PluginPage" && key != "PluginSection" && !slot) {
		return false;
	}
	try {
		if (slot) {
			StepPluginSlot(pluginDrafts, *slot, delta);
		} else if (key == "PluginPage") {
			(void)pluginDrafts.StepSelectedPage(delta);
		} else {
			(void)pluginDrafts.StepPagination(delta);
		}
	} catch (...) {
	}
	return true;
}

bool HandleExtensionsSetPluginDraft(PluginSettingsDraftState& pluginDrafts, std::string_view slotAndValue) noexcept {
	const size_t sep = slotAndValue.find(':');
	if (sep == std::string_view::npos) {
		return false;
	}
	const std::optional<size_t> slot = ParseSlotIndex(slotAndValue.substr(0, sep));
	if (!slot) {
		return false;
	}
	try {
		const PluginSettingsPage*      page = pluginDrafts.ActivePage();
		const PluginSettingDescriptor* desc = pluginDrafts.SlotSetting(*slot);
		if (page == nullptr || desc == nullptr || desc->kind == OL_SETTING_HEADER) {
			return false;
		}
		return pluginDrafts.SetDraftValueDirect(page->pageId, desc->key, std::string(slotAndValue.substr(sep + 1)));
	} catch (...) {
		return false;
	}
}

bool HandleExtensionsAction(const SettingsUiRuntimeContext& ctx, PluginSettingsDraftState& pluginDrafts,
                            std::string_view action) noexcept {
	if (const std::optional<size_t> slot = ParseSlotKey(action, kEditPluginSettingAction)) {
		try {
			ToggleInlineEdit(pluginDrafts, *slot);
		} catch (...) {
		}
		return true;
	}
	if (action.starts_with(kEditPluginSettingAction)) {
		return true;
	}
	try {
		if (action != "OpenModPlugins" && action != "OpenGlobalPlugins" && action != "OpenModPatches"
		    && action != "OpenGlobalPatches") {
			return false;
		}
		const ExtensionScopes scopes = ResolveExtensionScopes(ctx);
		if (action == "OpenModPlugins") {
			if (scopes.hasMod) {
				OpenShellPath(scopes.modScope.pluginDirectory);
			}
			return true;
		}
		if (action == "OpenGlobalPlugins") {
			OpenShellPath(scopes.globalScope.pluginDirectory);
			return true;
		}
		if (action == "OpenModPatches") {
			if (scopes.hasMod) {
				OpenShellPath(scopes.modScope.loaderDirectory / L"patches");
			}
			return true;
		}
		if (action == "OpenGlobalPatches") {
			OpenShellPath(scopes.globalScope.loaderDirectory / L"patches");
			return true;
		}
	} catch (...) {
	}
	return false;
}

}
