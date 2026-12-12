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

constexpr const char* kRepoUrl   = "https://github.com/WyrdGames/D2R-OpenLoader";
constexpr const char* kIssuesUrl = "https://github.com/WyrdGames/D2R-OpenLoader/issues";
constexpr const char* kEmDash    = "\xE2\x80\x94";

[[nodiscard]] std::string_view ValueOrDash(std::string_view value) noexcept {
	return value.empty() ? std::string_view(kEmDash) : value;
}

[[nodiscard]] bool FileExists(const std::filesystem::path& path) noexcept {
	if (path.empty()) {
		return false;
	}
	std::error_code ec;
	return std::filesystem::is_regular_file(path, ec) && !ec;
}

void SetChildText(const NativeUiWidgetBindings& b, void* container, const char* name, std::string_view text) noexcept {
	if (void* widget = FindChild(b, container, name); widget != nullptr) {
		SetTextBoxText(b, widget, text);
	}
}

}

void SyncAboutTabWidgets(const NativeUiWidgetBindings& b, void* tabContainer,
                         const SettingsUiRuntimeContext& ctx) noexcept {
	if (tabContainer == nullptr) {
		return;
	}
	try {
		SetChildText(b, tabContainer, "AbOverviewText",
		             "OpenLoader is an open-source, clean-room plugin loader and compatibility runtime for Diablo II: Resurrected.");
		SetChildText(b, tabContainer, "AbLoaderVersion", OPENLOADER_CORE_VERSION);
		SetChildText(b, tabContainer, "AbGitCommit", OPENLOADER_GIT_SHA);
		SetChildText(b, tabContainer, "AbPlatform", "Windows x64");
		const std::string gameRootUtf8 = Narrow(ctx.gameRoot.native());
		SetChildText(b, tabContainer, "AbGameRoot", ValueOrDash(gameRootUtf8));

		const bool hasModWebsite = !ctx.activeMod.empty() && ctx.modInfo.website.starts_with("https://");
		if (ctx.activeMod.empty()) {
			SetChildText(b, tabContainer, "AbModName", "No active mod (Vanilla)");
			SetChildText(b, tabContainer, "AbModMeta", kEmDash);
			SetChildText(b, tabContainer, "AbModSavePath", kEmDash);
			SetChildText(b, tabContainer, "AbModDesc", kEmDash);
		} else {
			const std::string activeModUtf8 = Narrow(ctx.activeMod);
			SetChildText(b, tabContainer, "AbModName",
			             !ctx.modInfo.name.empty() ? std::string_view(ctx.modInfo.name)
			                                       : ValueOrDash(activeModUtf8));
			std::string meta = "ID: ";
			meta += ValueOrDash(activeModUtf8);
			meta += " | v";
			meta += ValueOrDash(ctx.modInfo.version);
			meta += " | ";
			meta += ValueOrDash(ctx.modInfo.author);
			SetChildText(b, tabContainer, "AbModMeta", meta);
			SetChildText(b, tabContainer, "AbModSavePath", ValueOrDash(ctx.modInfo.savepath));
			SetChildText(b, tabContainer, "AbModDesc", ValueOrDash(ctx.modInfo.description));
		}

		if (void* webRow = FindChild(b, tabContainer, "AbModWebsiteRow"); webRow != nullptr) {
			SetWidgetVisible(b, webRow, hasModWebsite);
		}
		if (void* webBtn = FindChild(b, tabContainer, "AbModWebsiteBtn"); webBtn != nullptr) {
			SetWidgetVisible(b, webBtn, hasModWebsite);
			SetButtonEnabled(b, webBtn, hasModWebsite);
		}

		SetChildText(
			b, tabContainer, "AbLicenseSummary",
			"OpenLoader is licensed under LGPL-3.0-or-later. Includes toml++ (MIT), Lua 5.4.7 (MIT), and Monocypher 4.0.2 (CC0 / BSD-2-Clause).");
		SetChildText(
			b, tabContainer, "AbDisclaimer",
			"OpenLoader is an independent, community-developed project and is not affiliated with or endorsed by Blizzard Entertainment.");

		const std::filesystem::path licensePath =
			ctx.loaderRoot.empty() ? std::filesystem::path {} : (ctx.loaderRoot / L"LICENSE");
		const std::filesystem::path noticesPath =
			ctx.loaderRoot.empty() ? std::filesystem::path {} : (ctx.loaderRoot / L"THIRD_PARTY_NOTICES.md");
		const bool hasLicense = FileExists(licensePath);
		const bool hasNotices = FileExists(noticesPath);
		if (void* btn = FindChild(b, tabContainer, "AbLicenseBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, hasLicense);
			SetButtonEnabled(b, btn, hasLicense);
		}
		if (void* btn = FindChild(b, tabContainer, "AbNoticesBtn"); btn != nullptr) {
			SetWidgetVisible(b, btn, hasNotices);
			SetButtonEnabled(b, btn, hasNotices);
		}
	} catch (...) {
	}
}

bool HandleAboutAction(const SettingsUiRuntimeContext& ctx, std::string_view action) noexcept {
	try {
		if (action == "OpenGitHub") {
			OpenShellUrl(kRepoUrl);
			return true;
		}
		if (action == "OpenIssue") {
			OpenShellUrl(kIssuesUrl);
			return true;
		}
		if (action == "OpenModWebsite") {
			if (!ctx.activeMod.empty() && ctx.modInfo.website.starts_with("https://")) {
				OpenShellUrl(ctx.modInfo.website.c_str());
			}
			return true;
		}
		if (action == "OpenLicense") {
			if (!ctx.loaderRoot.empty()) {
				OpenShellPath(ctx.loaderRoot / L"LICENSE");
			}
			return true;
		}
		if (action == "OpenNotices") {
			if (!ctx.loaderRoot.empty()) {
				OpenShellPath(ctx.loaderRoot / L"THIRD_PARTY_NOTICES.md");
			}
			return true;
		}
	} catch (...) {
	}
	return false;
}

}
