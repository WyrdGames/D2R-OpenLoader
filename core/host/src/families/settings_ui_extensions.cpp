#include <openloader/core/settings_ui.h>

#include <openloader/core/core.h>
#include <openloader/core/discovery.h>
#include <openloader/core/log.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core::settings_ui {

namespace {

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

void SyncExtensionsTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer,
                              const SettingsUiRuntimeContext& ctx) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		const ExtensionScopes scopes = ResolveExtensionScopes(ctx);

		if (void* btn = FindChild(b, tabContainer, "ExtOpenModPluginsBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, scopes.hasMod);
			SetButtonEnabled(b, btn, scopes.hasMod);
		}
		if (void* btn = FindChild(b, tabContainer, "ExtOpenGlobalPluginsBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, true);
			SetButtonEnabled(b, btn, true);
		}
		if (void* btn = FindChild(b, tabContainer, "ExtOpenModPatchesBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, scopes.hasMod);
			SetButtonEnabled(b, btn, scopes.hasMod);
		}
		if (void* btn = FindChild(b, tabContainer, "ExtOpenGlobalPatchesBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, true);
			SetButtonEnabled(b, btn, true);
		}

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

bool HandleExtensionsAction(const SettingsUiRuntimeContext& ctx, std::string_view action) noexcept {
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
