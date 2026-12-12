#include <openloader/core/settings_ui.h>

#include <openloader/core/core.h>
#include <openloader/core/discovery.h>
#include <openloader/core/log.h>

#include <algorithm>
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

void RenderPluginCard(const SettingsUiImGui& ui, const LoadedPlugin& plugin, int index) {
	if (ui.pushIdInt != nullptr) {
		ui.pushIdInt(index);
	}

	const char*       title   = !plugin.name.empty() ? plugin.name.c_str() : (!plugin.id.empty() ? plugin.id.c_str() : "(unnamed)");
	const char*       version = !plugin.version.empty() ? plugin.version.c_str() : "-";
	const char*       author  = !plugin.author.empty() ? plugin.author.c_str() : "Unknown";
	const char*       scope   = plugin.scope == D2RL::LoadScope::Mod ? "Mod" : "Global";
	const std::string kind    = FormatPluginKind(plugin);

	std::string metaLine;
	metaLine.reserve(128);
	metaLine += "Author: ";
	metaLine += author;
	metaLine += "  |  Scope: ";
	metaLine += scope;
	metaLine += "  |  ";
	metaLine += kind;

	const UiVec2 avail      = ui.GetContentRegionAvail();
	const float  wrapWidth  = avail.x > 48.0f ? (avail.x - 24.0f) : 240.0f;
	const float  measuredH  = ui.CalcTextSize("Ag").y;
	const float  lineHeight = measuredH > 0.0f ? measuredH : 16.0f;

	float cardHeight = (lineHeight * 2.0f) + 30.0f;
	if (!plugin.description.empty()) {
		const UiVec2 descSize = ui.CalcTextSize(plugin.description.c_str(), nullptr, false, wrapWidth);
		const float  descH    = descSize.y > 0.0f ? descSize.y : lineHeight;
		cardHeight += descH + 8.0f;
	}

	const UiVec2 cardSize {0.0f, cardHeight};
	const int    childFlags = kImGuiWindowFlagsNoScrollbar | kImGuiWindowFlagsNoScrollWithMouse;
	const bool   childOpen  = ui.beginChild != nullptr && ui.beginChild("##plugin_card", &cardSize, true, childFlags);
	if (childOpen) {
		ui.TextColoredUnformatted(Color32ToVec4(kColTextPrimary), title);
		ui.SameLine(0.0f, 8.0f);
		ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), version);
		ui.SameLine(0.0f, 12.0f);
		if (plugin.faulted) {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusDanger), "Faulted");
		} else {
			ui.TextColoredUnformatted(Color32ToVec4(kColStatusOk), "Loaded");
		}

		ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), metaLine.c_str());

		if (!plugin.description.empty()) {
			ui.TextWrappedUnformatted(plugin.description.c_str());
		}
	}
	if (ui.beginChild != nullptr && ui.endChild != nullptr) {
		ui.endChild();
	}

	if (ui.popId != nullptr) {
		ui.popId();
	}
	ui.Dummy(0.0f, 4.0f);
}

}

void RenderExtensionsTab(const SettingsUiImGui& ui, const SettingsUiRuntimeContext& ctx) noexcept {
	try {
		LoaderSettings scopeSettings {};
		scopeSettings.gameDirectory = ctx.gameRoot;
		scopeSettings.activeMod     = Narrow(ctx.activeMod);

		const bool        hasMod      = !ctx.activeMod.empty();
		const ScopeLayout globalScope = ResolveScope(scopeSettings, D2RL::LoadScope::Global);
		const ScopeLayout modScope    = hasMod ? ResolveScope(scopeSettings, D2RL::LoadScope::Mod) : ScopeLayout {};

		DrawSectionHeader(ui, "PLUGINS");
		if (hasMod) {
			const D2rButtonVariant modPluginsVariant =
				modScope.pluginDirectory.empty() ? D2rButtonVariant::Disabled : D2rButtonVariant::Standard;
			if (DrawD2rButton(ui, "Open Mod Plugins Folder", {0.0f, 0.0f}, modPluginsVariant)) {
				OpenShellPath(modScope.pluginDirectory);
			}
			ui.SameLine(0.0f, 8.0f);
		}
		const D2rButtonVariant globalPluginsVariant =
			globalScope.pluginDirectory.empty() ? D2rButtonVariant::Disabled : D2rButtonVariant::Standard;
		if (DrawD2rButton(ui, "Open Global Plugins Folder", {0.0f, 0.0f}, globalPluginsVariant)) {
			OpenShellPath(globalScope.pluginDirectory);
		}
		ui.Dummy(0.0f, 6.0f);

		const auto plugins = ctx.core.LoadedPlugins();
		if (plugins.empty()) {
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No plugins loaded.");
		} else {
			for (size_t i = 0; i < plugins.size(); ++i) {
				RenderPluginCard(ui, plugins[i], static_cast<int>(i));
			}
		}

		ui.Dummy(0.0f, 8.0f);
		DrawSectionHeader(ui, "MEMORY PATCHES");

		const std::filesystem::path globalPatchesDir = globalScope.loaderDirectory / L"patches";
		const std::filesystem::path modPatchesDir    = hasMod ? (modScope.loaderDirectory / L"patches") : std::filesystem::path {};

		if (hasMod) {
			const D2rButtonVariant modPatchesVariant =
				modPatchesDir.empty() ? D2rButtonVariant::Disabled : D2rButtonVariant::Standard;
			if (DrawD2rButton(ui, "Open Mod Patches Folder", {0.0f, 0.0f}, modPatchesVariant)) {
				OpenShellPath(modPatchesDir);
			}
			ui.SameLine(0.0f, 8.0f);
		}
		const D2rButtonVariant globalPatchesVariant =
			globalPatchesDir.empty() ? D2rButtonVariant::Disabled : D2rButtonVariant::Standard;
		if (DrawD2rButton(ui, "Open Global Patches Folder", {0.0f, 0.0f}, globalPatchesVariant)) {
			OpenShellPath(globalPatchesDir);
		}
		ui.Dummy(0.0f, 6.0f);

		std::vector<PatchEntry> patches;
		if (hasMod) {
			CollectPatches(modPatchesDir, true, patches);
		}
		CollectPatches(globalPatchesDir, false, patches);

		if (patches.empty()) {
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No patches found.");
		} else {
			for (const PatchEntry& patch : patches) {
				ui.TextColoredUnformatted(Color32ToVec4(kColAccentGold), patch.isMod ? "[Mod]" : "[Global]");
				ui.SameLine(72.0f, 8.0f);
				ui.TextUnformatted(patch.filename.c_str());
			}
		}
	} catch (...) {
	}
}

}
