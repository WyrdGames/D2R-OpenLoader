#include <openloader/core/settings_ui.h>

#include <openloader/core/log.h>

#include <filesystem>
#include <string>
#include <string_view>

#ifndef OPENLOADER_CORE_VERSION
#define OPENLOADER_CORE_VERSION "0.1.0"
#endif

#ifndef OPENLOADER_GIT_SHA
#define OPENLOADER_GIT_SHA "unknown"
#endif

namespace openloader::core::settings_ui {

namespace {

constexpr const char* kRepoUrl                 = "https://github.com/WyrdGames/D2R-OpenLoader";
constexpr const char* kIssuesUrl               = "https://github.com/WyrdGames/D2R-OpenLoader/issues";
constexpr const char* kDash                    = "-";
constexpr float       kValueColumnX            = 140.0f;
constexpr float       kCompactButtonHeight     = 22.0f;
constexpr int         kImGuiStyleVarItemSpacing = 13;

struct ScopedCompactSpacing {
	const SettingsUiImGui& ui;
	bool                   pushed = false;

	explicit ScopedCompactSpacing(const SettingsUiImGui& imgui) noexcept : ui(imgui) {
		if (ui.pushStyleVarVec2 != nullptr && ui.popStyleVar != nullptr) {
			const UiVec2 spacing {10.0f, 2.0f};
			ui.pushStyleVarVec2(kImGuiStyleVarItemSpacing, &spacing);
			pushed = true;
		}
	}

	~ScopedCompactSpacing() noexcept {
		if (pushed) {
			ui.popStyleVar(1);
		}
	}

	ScopedCompactSpacing(const ScopedCompactSpacing&)            = delete;
	ScopedCompactSpacing& operator=(const ScopedCompactSpacing&) = delete;
};

[[nodiscard]] const char* ValueOrDash(const std::string& value) noexcept {
	return value.empty() ? kDash : value.c_str();
}

void DrawKeyValueRow(const SettingsUiImGui& ui, const char* label, const char* value, bool wrapped = false) noexcept {
	ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), label);
	ui.SameLine(kValueColumnX, 8.0f);
	const char* text = (value != nullptr && value[0] != '\0') ? value : kDash;
	if (wrapped) {
		ui.TextWrappedUnformatted(text);
	} else {
		ui.TextUnformatted(text);
	}
}

[[nodiscard]] bool FileExists(const std::filesystem::path& path) noexcept {
	if (path.empty()) {
		return false;
	}
	std::error_code ec;
	return std::filesystem::is_regular_file(path, ec) && !ec;
}

}

void RenderAboutTab(const SettingsUiImGui& ui, const SettingsUiRuntimeContext& ctx) noexcept {
	try {
		const ScopedCompactSpacing spacingScope(ui);

		DrawSectionHeader(ui, "OVERVIEW");
		ui.TextWrappedUnformatted(
			"OpenLoader is an open-source, clean-room plugin loader and compatibility runtime for Diablo II: Resurrected.");
		ui.Dummy(0.0f, 2.0f);
		if (DrawD2rButton(ui, "GitHub Repository", {0.0f, kCompactButtonHeight}, D2rButtonVariant::Standard)) {
			OpenShellUrl(kRepoUrl);
		}
		ui.SameLine(0.0f, 8.0f);
		if (DrawD2rButton(ui, "Report an Issue", {0.0f, kCompactButtonHeight}, D2rButtonVariant::Standard)) {
			OpenShellUrl(kIssuesUrl);
		}

		ui.Dummy(0.0f, 3.0f);
		DrawSectionHeader(ui, "VERSION");
		DrawKeyValueRow(ui, "Loader version", OPENLOADER_CORE_VERSION " (Windows x64)");
		DrawKeyValueRow(ui, "Git commit", OPENLOADER_GIT_SHA);
		const std::string gameRootUtf8 = Narrow(ctx.gameRoot.native());
		DrawKeyValueRow(ui, "Game root", ValueOrDash(gameRootUtf8), true);

		ui.Dummy(0.0f, 3.0f);
		DrawSectionHeader(ui, "ACTIVE MOD");
		if (ctx.activeMod.empty()) {
			ui.TextColoredUnformatted(Color32ToVec4(kColTextMuted), "No active mod (Vanilla).");
		} else {
			const std::string activeModUtf8 = Narrow(ctx.activeMod);
			DrawKeyValueRow(ui, "Mod ID", ValueOrDash(activeModUtf8));
			DrawKeyValueRow(ui, "Name", ValueOrDash(ctx.modInfo.name));
			DrawKeyValueRow(ui, "Version", ValueOrDash(ctx.modInfo.version));
			DrawKeyValueRow(ui, "Author", ValueOrDash(ctx.modInfo.author));
			DrawKeyValueRow(ui, "Save path", ValueOrDash(ctx.modInfo.savepath));
			DrawKeyValueRow(ui, "Description", ValueOrDash(ctx.modInfo.description), true);

			if (ctx.modInfo.website.starts_with("https://")) {
				ui.Dummy(0.0f, 2.0f);
				if (DrawD2rButton(ui, "Open Website", {0.0f, kCompactButtonHeight}, D2rButtonVariant::Standard)) {
					OpenShellUrl(ctx.modInfo.website.c_str());
				}
			}
		}

		ui.Dummy(0.0f, 3.0f);
		DrawSectionHeader(ui, "LICENSES & NOTICES");
		ui.TextWrappedUnformatted(
			"OpenLoader is licensed under LGPL-3.0-or-later. Includes toml++ (MIT), Lua 5.4.7 (MIT), and Monocypher 4.0.2 (CC0 / BSD-2-Clause).");

		const std::filesystem::path licensePath = ctx.loaderRoot.empty() ? std::filesystem::path {} : (ctx.loaderRoot / L"LICENSE");
		const std::filesystem::path noticesPath =
			ctx.loaderRoot.empty() ? std::filesystem::path {} : (ctx.loaderRoot / L"THIRD_PARTY_NOTICES.md");
		const bool hasLicense = FileExists(licensePath);
		const bool hasNotices = FileExists(noticesPath);
		if (hasLicense || hasNotices) {
			ui.Dummy(0.0f, 2.0f);
			if (hasLicense) {
				if (DrawD2rButton(ui, "Open LICENSE", {0.0f, kCompactButtonHeight}, D2rButtonVariant::Standard)) {
					OpenShellPath(licensePath);
				}
				if (hasNotices) {
					ui.SameLine(0.0f, 8.0f);
				}
			}
			if (hasNotices) {
				if (DrawD2rButton(ui, "Open THIRD_PARTY_NOTICES.md", {0.0f, kCompactButtonHeight}, D2rButtonVariant::Standard)) {
					OpenShellPath(noticesPath);
				}
			}
		}

		ui.Dummy(0.0f, 2.0f);
		ui.TextWrappedUnformatted(
			"OpenLoader is an independent, community-developed project and is not affiliated with or endorsed by Blizzard Entertainment.");
	} catch (...) {
	}
}

}
