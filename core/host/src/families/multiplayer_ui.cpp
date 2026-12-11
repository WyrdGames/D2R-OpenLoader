#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/log.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/service_family.h>
#include <openloader/core/settings.h>
#include <openloader/core/settings_ui.h>
#include <openloader/core/startup_settings.h>
#include <openloader/core/tcpip_launch.h>
#include <openloader/core/toml_patch.h>
#include <openloader_internal/plugin_host.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

namespace {

constexpr int kImGuiColText                  = 0;
constexpr int kImGuiColWindowBg              = 2;
constexpr int kImGuiColBorder                = 5;
constexpr int kImGuiColButton                = 21;
constexpr int kImGuiColButtonHovered         = 22;
constexpr int kImGuiColButtonActive          = 23;
constexpr int kImGuiStyleVarWindowPadding    = 1;
constexpr int kImGuiStyleVarWindowRounding   = 2;
constexpr int kImGuiStyleVarWindowBorderSize = 3;
constexpr int kImDrawCornerFlagsAll          = 0xF;

enum class MultiplayerTab : uint8_t { Host, Join };

struct KeyEdit {
	enum class Kind : uint8_t { Char, Backspace, Paste };
	Kind kind = Kind::Char;
	char ch   = '\0';
};

struct ScreenRect {
	float left   = 0.0f;
	float top    = 0.0f;
	float right  = 0.0f;
	float bottom = 0.0f;

	[[nodiscard]] float Width() const noexcept { return right - left; }
	[[nodiscard]] float Height() const noexcept { return bottom - top; }
};

struct NativeWidgetRect {
	int32_t x      = 0;
	int32_t y      = 0;
	int32_t width  = 0;
	int32_t height = 0;
};

using FindPanelFn = void* (*)(void* root, const char* name);
using FindChildFn = void* (*)(void* widget, const char* name);

template <class T>
[[nodiscard]] T ReadWidgetField(const void* object, uintptr_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof(value));
	return value;
}

[[nodiscard]] bool ResolveQuickPlayRect(const GameSymbols& symbols, settings_ui::UiVec2 display,
                                        ScreenRect& outRect) noexcept {
	outRect       = {};
	auto** rootUi = static_cast<void**>(symbols.Var("game.var.root_ui"));
	if (rootUi == nullptr || *rootUi == nullptr) {
		return false;
	}
	const auto findPanel    = symbols.Fn<FindPanelFn>("game.fn.ui_find_panel");
	const auto findChild    = symbols.Fn<FindChildFn>("game.fn.widget_find_child");
	const auto rectOffset   = symbols.Field("game.field.widget.rect");
	const auto parentOffset = symbols.Field("game.field.widget.parent");
	const auto visibleOff   = symbols.Field("game.field.widget.visible");
	const auto activeOff    = symbols.Field("game.field.widget.active");
	if (findPanel == nullptr || findChild == nullptr || !rectOffset || !parentOffset) {
		return false;
	}

	constexpr const char* kHostPanels[] = {"MainMenuPanel", "MainMenuButtonRibbon"};
	for (const char* panelName : kHostPanels) {
		void* panel = findPanel(*rootUi, panelName);
		if (panel == nullptr) {
			continue;
		}
		if (visibleOff && ReadWidgetField<uint8_t>(panel, *visibleOff) == 0) {
			continue;
		}
		if (activeOff && ReadWidgetField<uint8_t>(panel, *activeOff) == 0) {
			continue;
		}
		void* playButton = findChild(panel, "QuickPlayButton");
		if (playButton == nullptr) {
			continue;
		}
		if (visibleOff && ReadWidgetField<uint8_t>(playButton, *visibleOff) == 0) {
			continue;
		}
		const NativeWidgetRect rect = ReadWidgetField<NativeWidgetRect>(playButton, *rectOffset);
		if (rect.width <= 0 || rect.height <= 0) {
			continue;
		}
		float screenX = static_cast<float>(rect.x);
		float screenY = static_cast<float>(rect.y);
		void* parent  = ReadWidgetField<void*>(playButton, *parentOffset);
		for (int depth = 0; parent != nullptr && depth < 32; ++depth) {
			const NativeWidgetRect pr = ReadWidgetField<NativeWidgetRect>(parent, *rectOffset);
			screenX += static_cast<float>(pr.x);
			screenY += static_cast<float>(pr.y);
			void* nextParent = ReadWidgetField<void*>(parent, *parentOffset);
			if (nextParent == parent) {
				break;
			}
			parent = nextParent;
		}
		const float playCenterX = screenX + static_cast<float>(rect.width) * 0.5f;
		const float playBottom  = screenY + static_cast<float>(rect.height);
		if (playCenterX >= 0.0f && playCenterX <= display.x && playBottom >= 0.0f && playBottom <= display.y) {
			outRect.left   = screenX;
			outRect.top    = screenY;
			outRect.right  = screenX + static_cast<float>(rect.width);
			outRect.bottom = playBottom;
			return true;
		}
	}
	return false;
}

void PushColorIfAvailable(const settings_ui::SettingsUiImGui& ui, int& count, int idx,
                          settings_ui::UiColor32 col) noexcept {
	if (ui.popStyleColor == nullptr) {
		return;
	}
	if (ui.pushStyleColorU32 != nullptr) {
		ui.pushStyleColorU32(idx, col);
		++count;
	} else if (ui.pushStyleColorVec4 != nullptr) {
		const settings_ui::UiVec4 vec = settings_ui::Color32ToVec4(col);
		ui.pushStyleColorVec4(idx, &vec);
		++count;
	}
}

void PopColorsIfAny(const settings_ui::SettingsUiImGui& ui, int count) noexcept {
	if (count > 0 && ui.popStyleColor != nullptr) {
		ui.popStyleColor(count);
	}
}

[[nodiscard]] std::string QueryLocalLanIpv4() {
	ULONG bufLen = 16384;
	std::vector<uint8_t> buffer(bufLen);
	ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
	ULONG ret   = GetAdaptersAddresses(AF_INET, flags, nullptr,
	                                   reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &bufLen);
	if (ret == ERROR_BUFFER_OVERFLOW && bufLen > buffer.size() && bufLen <= 1024u * 1024u) {
		buffer.resize(bufLen);
		ret = GetAdaptersAddresses(AF_INET, flags, nullptr,
		                           reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &bufLen);
	}
	if (ret != NO_ERROR) {
		return "127.0.0.1";
	}

	std::string linkLocalFallback;
	const auto* adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());
	for (; adapter != nullptr; adapter = adapter->Next) {
		if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
			continue;
		}
		for (const auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
			if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET) {
				continue;
			}
			const auto* sin = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
			const uint8_t b1 = sin->sin_addr.S_un.S_un_b.s_b1;
			const uint8_t b2 = sin->sin_addr.S_un.S_un_b.s_b2;
			const uint8_t b3 = sin->sin_addr.S_un.S_un_b.s_b3;
			const uint8_t b4 = sin->sin_addr.S_un.S_un_b.s_b4;
			if (b1 == 127u || (b1 == 0u && b2 == 0u && b3 == 0u && b4 == 0u)) {
				continue;
			}
			char ipBuf[24] {};
			std::snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u", b1, b2, b3, b4);
			const bool isRfc1918 = (b1 == 10u) || (b1 == 172u && b2 >= 16u && b2 <= 31u) || (b1 == 192u && b2 == 168u);
			if (isRfc1918) {
				return std::string(ipBuf);
			}
			if (b1 == 169u && b2 == 254u && linkLocalFallback.empty()) {
				linkLocalFallback = ipBuf;
			}
		}
	}
	if (!linkLocalFallback.empty()) {
		return linkLocalFallback;
	}
	return "127.0.0.1";
}

void CopyTextToClipboard(const settings_ui::SettingsUiImGui& ui, std::string_view text) noexcept {
	if (text.empty()) {
		return;
	}
	if (ui.setClipboardText != nullptr) {
		try {
			const std::string nullTerminated(text);
			ui.setClipboardText(nullTerminated.c_str());
			return;
		} catch (...) {
		}
	}
	if (!OpenClipboard(nullptr)) {
		return;
	}
	EmptyClipboard();
	const HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1u);
	if (mem != nullptr) {
		if (void* ptr = GlobalLock(mem); ptr != nullptr) {
			std::memcpy(ptr, text.data(), text.size());
			static_cast<char*>(ptr)[text.size()] = '\0';
			GlobalUnlock(mem);
			if (SetClipboardData(CF_TEXT, mem) == nullptr) {
				GlobalFree(mem);
			}
		} else {
			GlobalFree(mem);
		}
	}
	CloseClipboard();
}

[[nodiscard]] std::string ReadTextFromClipboard() {
	std::string result;
	if (!OpenClipboard(nullptr)) {
		return result;
	}
	const HANDLE data = GetClipboardData(CF_TEXT);
	if (data != nullptr) {
		if (const auto* text = static_cast<const char*>(GlobalLock(data)); text != nullptr) {
			result.assign(text, std::min<size_t>(std::strlen(text), 64u));
			GlobalUnlock(data);
		}
	}
	CloseClipboard();
	return result;
}

template <size_t N>
void CopyStringToBuf(std::array<char, N>& buf, std::string_view text) noexcept {
	buf.fill('\0');
	const size_t n = std::min(text.size(), N - 1u);
	if (n > 0) {
		std::memcpy(buf.data(), text.data(), n);
	}
}

template <size_t N>
void ApplyKeyEditsToBuffer(std::array<char, N>& buf, const std::vector<KeyEdit>& edits, bool digitsOnly,
                           size_t maxLen) noexcept {
	size_t len = std::strlen(buf.data());
	const size_t cap = std::min(maxLen, N - 1u);
	auto acceptChar = [&](char c) noexcept -> bool {
		if (c >= '0' && c <= '9') {
			return true;
		}
		return !digitsOnly && (c == '.' || c == ':');
	};
	for (const KeyEdit& edit : edits) {
		if (edit.kind == KeyEdit::Kind::Backspace) {
			if (len > 0) {
				buf[--len] = '\0';
			}
		} else if (edit.kind == KeyEdit::Kind::Char) {
			if (len < cap && acceptChar(edit.ch)) {
				buf[len++] = edit.ch;
				buf[len]   = '\0';
			}
		} else if (edit.kind == KeyEdit::Kind::Paste) {
			try {
				const std::string clip = ReadTextFromClipboard();
				for (const char c : clip) {
					if (len >= cap) {
						break;
					}
					if (acceptChar(c)) {
						buf[len++] = c;
					}
				}
				buf[len] = '\0';
			} catch (...) {
			}
		}
	}
}

class MultiplayerUiFamily;

std::atomic<const MultiplayerUiFamily*> g_activeMultiplayerUi {nullptr};

class MultiplayerUiFamily final : public ServiceFamily, public internal::GameEventSink {
public:
	MultiplayerUiFamily(CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                    const internal::AttachSnapshot& attach, LogSink& log, settings_ui::SettingsUiImGui ui)
		: events_(events), symbols_(symbols), initialSettings_(initialSettings), log_(log), ui_(ui) {
		const LaunchScope launch = ResolveLaunchScope(ProcessEnvironment());
		const std::filesystem::path gameRoot = launch.gameDirectory;
		if (!attach.configPath.empty()) {
			openLoaderTomlPath_ = std::filesystem::path(Widen(attach.configPath));
			loaderRoot_         = openLoaderTomlPath_.parent_path();
		} else if (!attach.pluginDir.empty()) {
			loaderRoot_         = std::filesystem::path(Widen(attach.pluginDir)).parent_path();
			openLoaderTomlPath_ = loaderRoot_ / L"OpenLoader.toml";
		} else if (!gameRoot.empty()) {
			loaderRoot_         = gameRoot;
			openLoaderTomlPath_ = gameRoot / L"OpenLoader.toml";
		}

		CopyStringToBuf(portBuf_, std::to_string(initialSettings_.multiplayerHostPort));
		recentIps_ = multiplayer_ui::ParseRecentIps(initialSettings_.multiplayerRecentIps);
		if (!recentIps_.empty()) {
			CopyStringToBuf(joinBuf_, recentIps_.front());
		} else {
			CopyStringToBuf(joinBuf_, "127.0.0.1:4000");
		}
		g_activeMultiplayerUi.store(this, std::memory_order_release);
	}

	~MultiplayerUiFamily() override {
		Stop();
		const MultiplayerUiFamily* expected = this;
		g_activeMultiplayerUi.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	}

	[[nodiscard]] bool IsOpen() const noexcept { return modalOpen_.load(std::memory_order_acquire); }

	bool Start() {
		if (!events_.Subscribe(*this)) {
			return false;
		}
		eventsSubscribed_ = true;
		return true;
	}

	void Stop() noexcept {
		if (eventsSubscribed_) {
			events_.Unsubscribe(*this);
			eventsSubscribed_ = false;
		}
	}

	void onOverlayFrame() noexcept override {
		if (!ui_.IsContextValid()) {
			return;
		}
		if (!settings_ui::IsCharacterSelectVisible()) {
			wasOnCharSelect_ = false;
			modalOpen_.store(false, std::memory_order_relaxed);
			connecting_.store(false, std::memory_order_relaxed);
			pendingCancelConnect_.store(false, std::memory_order_relaxed);
			ClearPendingKeyEdits();
			return;
		}

		// Reset stale TCP/IP launch state when returning to CharSelect from an in-game session
		// so clicking the native Single Player PLAY button always launches Single Player.
		if (!wasOnCharSelect_ && !connecting_.load(std::memory_order_acquire) && tcpipLaunchDirty_) {
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			tcpipLaunchDirty_ = false;
		}
		wasOnCharSelect_ = true;

		if (modalOpen_.load(std::memory_order_acquire)) {
			PollConnectingState();
			if (modalOpen_.load(std::memory_order_acquire)) {
				RenderModal();
			}
			return;
		}

		if (settings_ui::ShowMultiplayerButton() && !settings_ui::IsSettingsUiOpen()) {
			RenderCharSelectMultiplayerButton();
		}
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (!settings_ui::IsCharacterSelectVisible()) {
			modalOpen_.store(false, std::memory_order_relaxed);
			connecting_.store(false, std::memory_order_relaxed);
			return false;
		}
		if (!modalOpen_.load(std::memory_order_acquire)) {
			return false;
		}
		if (!down) {
			return true;
		}
		if (virtualKey == VK_ESCAPE) {
			if (connecting_.load(std::memory_order_acquire)) {
				pendingCancelConnect_.store(true, std::memory_order_release);
			} else {
				modalOpen_.store(false, std::memory_order_release);
				ClearPendingKeyEdits();
			}
			return true;
		}
		if (connecting_.load(std::memory_order_acquire)) {
			return true;
		}

		const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
		const bool ctrlDown  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

		KeyEdit edit {};
		bool    hasEdit = false;
		if (virtualKey == VK_BACK) {
			edit.kind = KeyEdit::Kind::Backspace;
			hasEdit   = true;
		} else if (ctrlDown && virtualKey == 'V') {
			edit.kind = KeyEdit::Kind::Paste;
			hasEdit   = true;
		} else if (!ctrlDown && !shiftDown && virtualKey >= '0' && virtualKey <= '9') {
			edit.kind = KeyEdit::Kind::Char;
			edit.ch   = static_cast<char>(virtualKey);
			hasEdit   = true;
		} else if (!ctrlDown && virtualKey >= VK_NUMPAD0 && virtualKey <= VK_NUMPAD9) {
			edit.kind = KeyEdit::Kind::Char;
			edit.ch   = static_cast<char>('0' + (virtualKey - VK_NUMPAD0));
			hasEdit   = true;
		} else if (!ctrlDown && !shiftDown && (virtualKey == VK_OEM_PERIOD || virtualKey == VK_DECIMAL)) {
			edit.kind = KeyEdit::Kind::Char;
			edit.ch   = '.';
			hasEdit   = true;
		} else if (!ctrlDown && shiftDown && virtualKey == VK_OEM_1) {
			edit.kind = KeyEdit::Kind::Char;
			edit.ch   = ':';
			hasEdit   = true;
		}

		if (hasEdit) {
			std::lock_guard<std::mutex> lock(inputMutex_);
			if (pendingKeyEdits_.size() < 64u) {
				pendingKeyEdits_.push_back(edit);
			}
		}
		return true;
	}

private:
	void ClearPendingKeyEdits() noexcept {
		std::lock_guard<std::mutex> lock(inputMutex_);
		pendingKeyEdits_.clear();
	}

	[[nodiscard]] std::vector<KeyEdit> TakePendingKeyEdits() noexcept {
		std::lock_guard<std::mutex> lock(inputMutex_);
		std::vector<KeyEdit>        out;
		out.swap(pendingKeyEdits_);
		return out;
	}

	void ReloadPersistedMultiplayerSettings() noexcept {
		try {
			HostSettings current = initialSettings_;
			if (!openLoaderTomlPath_.empty()) {
				const HostSettings fromDisk = LoadHostSettings(openLoaderTomlPath_, loaderRoot_);
				if (fromDisk.fromFile) {
					current = fromDisk;
				}
			}
			CopyStringToBuf(portBuf_, std::to_string(current.multiplayerHostPort));
			recentIps_ = multiplayer_ui::ParseRecentIps(current.multiplayerRecentIps);
			if (joinBuf_[0] == '\0') {
				if (!recentIps_.empty()) {
					CopyStringToBuf(joinBuf_, recentIps_.front());
				} else {
					CopyStringToBuf(joinBuf_, "127.0.0.1:4000");
				}
			}
		} catch (...) {
		}
	}

	void OpenModal(const tcpip::SelectedOfflineCharacter& character) noexcept {
		selectedChar_ = character;
		if ((selectedChar_.difficultyMask & static_cast<uint8_t>(1u << hostDifficulty_)) == 0u) {
			hostDifficulty_ = tcpip::kDifficultyNormal;
		}
		ReloadPersistedMultiplayerSettings();
		try {
			lanIpv4_ = QueryLocalLanIpv4();
		} catch (...) {
			lanIpv4_ = "127.0.0.1";
		}
		statusBanner_.clear();
		statusIsError_ = false;
		connecting_.store(false, std::memory_order_release);
		pendingCancelConnect_.store(false, std::memory_order_release);
		sawPendingStatus_ = false;
		ClearPendingKeyEdits();
		modalOpen_.store(true, std::memory_order_release);
	}

	void CancelJoinAttempt(const char* bannerText) noexcept {
		(void)tcpip::DisconnectTcpIpClientSession(symbols_);
		tcpip::ResetLaunchStateToSinglePlayer(symbols_);
		connecting_.store(false, std::memory_order_release);
		pendingCancelConnect_.store(false, std::memory_order_release);
		sawPendingStatus_ = false;
		statusBanner_     = bannerText != nullptr ? bannerText : "Connection cancelled.";
		statusIsError_    = false;
	}

	void PollConnectingState() noexcept {
		if (!connecting_.load(std::memory_order_acquire)) {
			return;
		}
		if (pendingCancelConnect_.exchange(false, std::memory_order_acq_rel)) {
			CancelJoinAttempt("Connection cancelled.");
			return;
		}
		int32_t status = tcpip::kClientSessionPending;
		if (!tcpip::QueryTcpIpClientSessionStatus(symbols_, status)) {
			return;
		}
		if (status == tcpip::kClientSessionConnected) {
			connecting_.store(false, std::memory_order_release);
			modalOpen_.store(false, std::memory_order_release);
			ClearPendingKeyEdits();
			return;
		}
		if (status == tcpip::kClientSessionPending) {
			sawPendingStatus_ = true;
			return;
		}
		if (status == tcpip::kClientSessionFailed) {
			const auto elapsed = std::chrono::steady_clock::now() - connectStartedAt_;
			if (sawPendingStatus_ || elapsed >= std::chrono::milliseconds(2000)) {
				connecting_.store(false, std::memory_order_release);
				tcpip::ResetLaunchStateToSinglePlayer(symbols_);
				statusBanner_  = "Failed to connect to " + connectingEndpoint_ + ".";
				statusIsError_ = true;
			}
		}
	}

	void PersistTomlEdit(const char* section, const char* key, TomlPatchValue value) noexcept {
		if (openLoaderTomlPath_.empty()) {
			return;
		}
		try {
			const std::array<TomlPatchEntry, 1> edits {{{section, key, std::move(value)}}};
			std::string                         error;
			if (!WritePatchedTomlAtomic(openLoaderTomlPath_, edits, error)) {
				log_.Write(LogLevel::Warn, "Failed to persist multiplayer setting " + std::string(key) + ": " + error);
			}
		} catch (...) {
		}
	}

	void RenderCharSelectMultiplayerButton() noexcept {
		const settings_ui::UiVec2 display = ui_.GetDisplaySize();
		if (display.x <= 1.0f || display.y <= 1.0f) {
			return;
		}

		float                   btnX = display.x * 0.56f;
		float                   btnY = display.y * 0.84f;
		float                   btnW = 180.0f;
		float                   btnH = 44.0f;
		ScreenRect playRect {};
		if (ResolveQuickPlayRect(symbols_, display, playRect)) {
			btnX = playRect.right + 12.0f;
			btnY = playRect.top;
			btnW = (std::max)(playRect.Width(), 180.0f);
			btnH = (std::max)(playRect.Height(), 36.0f);
		}
		btnX = std::clamp(btnX, 8.0f, (std::max)(8.0f, display.x - btnW - 8.0f));
		btnY = std::clamp(btnY, 8.0f, (std::max)(8.0f, display.y - btnH - 8.0f));

		tcpip::SelectedOfflineCharacter selectedChar {};
		const bool hasChar = tcpip::QuerySelectedOfflineCharacter(symbols_, selectedChar);

		int pushedVars = 0;
		if (ui_.popStyleVar != nullptr) {
			if (ui_.pushStyleVarVec2 != nullptr) {
				const settings_ui::UiVec2 zeroPad {0.0f, 0.0f};
				ui_.pushStyleVarVec2(kImGuiStyleVarWindowPadding, &zeroPad);
				++pushedVars;
			}
			if (ui_.pushStyleVarFloat != nullptr) {
				ui_.pushStyleVarFloat(kImGuiStyleVarWindowBorderSize, 0.0f);
				++pushedVars;
			}
		}

		const settings_ui::UiVec2 pos {btnX, btnY};
		const settings_ui::UiVec2 size {btnW, btnH};
		const settings_ui::UiVec2 pivot {0.0f, 0.0f};
		ui_.setNextWindowPos(&pos, settings_ui::kImGuiCondAlways, &pivot);
		ui_.setNextWindowSize(&size, settings_ui::kImGuiCondAlways);

		constexpr int kBtnWindowFlags =
			settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
			| settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
			| settings_ui::kImGuiWindowFlagsNoScrollWithMouse | settings_ui::kImGuiWindowFlagsNoCollapse
			| settings_ui::kImGuiWindowFlagsNoBackground | settings_ui::kImGuiWindowFlagsNoSavedSettings;

		bool clicked = false;
		if (ui_.begin("##ol_multiplayer_btn_win", nullptr, kBtnWindowFlags)) {
			clicked            = ui_.InvisibleButton("##ol_multiplayer_btn", size);
			const bool hovered = ui_.IsItemHovered(0);
			if (void* drawList = ui_.getWindowDrawList != nullptr ? ui_.getWindowDrawList() : nullptr) {
				const settings_ui::UiVec2    rectMax {btnX + btnW, btnY + btnH};
				const settings_ui::UiColor32 bgCol = !hasChar
				                                         ? settings_ui::kColBgSurface
				                                         : (hovered ? settings_ui::kColBgControlHover
				                                                    : settings_ui::kColBgControl);
				const settings_ui::UiColor32 borderCol = !hasChar
				                                             ? settings_ui::kColBorderSubtle
				                                             : (hovered ? settings_ui::kColAccentGold
				                                                        : settings_ui::kColBorderAccent);
				const settings_ui::UiColor32 textCol = !hasChar
				                                           ? settings_ui::kColTextDisabled
				                                           : (hovered ? settings_ui::kColAccentGold
				                                                      : settings_ui::kColTextPrimary);

				ui_.addRectFilled(drawList, &pos, &rectMax, bgCol, 4.0f, kImDrawCornerFlagsAll);
				ui_.addRect(drawList, &pos, &rectMax, borderCol, 4.0f, kImDrawCornerFlagsAll, 1.5f);

				constexpr const char* kLabel = "MULTIPLAYER";
				if (ui_.addText != nullptr) {
					const settings_ui::UiVec2 textSz = ui_.CalcTextSize(kLabel);
					const float               tx     = btnX + (btnW - textSz.x) * 0.5f;
					const float               ty     = btnY + (btnH - textSz.y) * 0.5f;
					const settings_ui::UiVec2 textPos {tx, ty};
					ui_.addText(drawList, nullptr, 0.0f, &textPos, textCol, kLabel, nullptr, 0.0f, nullptr);
				}
			}
			if (!hasChar && hovered && ui_.beginTooltip != nullptr && ui_.endTooltip != nullptr) {
				ui_.beginTooltip();
				ui_.TextUnformatted("Select an offline character first");
				ui_.endTooltip();
			}
		}
		ui_.end();

		if (pushedVars > 0 && ui_.popStyleVar != nullptr) {
			ui_.popStyleVar(pushedVars);
		}

		if (clicked && hasChar) {
			OpenModal(selectedChar);
		}
	}

	void RenderScrim(settings_ui::UiVec2 display) const noexcept {
		int pushedColors = 0;
		int pushedVars   = 0;
		PushColorIfAvailable(ui_, pushedColors, kImGuiColWindowBg, settings_ui::kColScrim);
		if (ui_.popStyleVar != nullptr && ui_.pushStyleVarFloat != nullptr) {
			ui_.pushStyleVarFloat(kImGuiStyleVarWindowRounding, 0.0f);
			ui_.pushStyleVarFloat(kImGuiStyleVarWindowBorderSize, 0.0f);
			pushedVars = 2;
		}

		const settings_ui::UiVec2 origin {0.0f, 0.0f};
		ui_.setNextWindowPos(&origin, settings_ui::kImGuiCondAlways, &origin);
		ui_.setNextWindowSize(&display, settings_ui::kImGuiCondAlways);

		constexpr int kScrimFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                            | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                            | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                            | settings_ui::kImGuiWindowFlagsNoCollapse
		                            | settings_ui::kImGuiWindowFlagsNoSavedSettings
		                            | settings_ui::kImGuiWindowFlagsNoBringToFrontOnFocus;
		(void)ui_.begin("##ol_multiplayer_scrim", nullptr, kScrimFlags);
		ui_.end();

		if (pushedVars > 0 && ui_.popStyleVar != nullptr) {
			ui_.popStyleVar(pushedVars);
		}
		PopColorsIfAny(ui_, pushedColors);
	}

	void RenderTabButton(const char* label, MultiplayerTab tab, bool first, bool disabled) noexcept {
		if (!first) {
			ui_.SameLine(0.0f, 8.0f);
		}
		const bool active       = activeTab_ == tab;
		int        pushedColors = 0;
		if (active) {
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonHovered, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonActive, settings_ui::kColBgControlActive);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColBorder, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColText, settings_ui::kColAccentGold);
		} else {
			PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, pushedColors, kImGuiColText,
			                     disabled ? settings_ui::kColTextDisabled : settings_ui::kColTextMuted);
		}
		if (ui_.button(label) && !disabled) {
			activeTab_ = tab;
			statusBanner_.clear();
			statusIsError_ = false;
			ClearPendingKeyEdits();
		}
		PopColorsIfAny(ui_, pushedColors);
	}

	template <size_t N>
	void RenderTextField(const char* id, std::array<char, N>& buf, float width, bool digitsOnly, size_t maxLen,
	                     const std::vector<KeyEdit>& edits) noexcept {
		if (ui_.pushItemWidth != nullptr && ui_.popItemWidth != nullptr) {
			ui_.pushItemWidth(width);
		}
		if (ui_.inputText != nullptr) {
			ui_.inputText(id, buf.data(), buf.size(), 0, nullptr, nullptr);
		} else {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColAccentGold),
			                           buf[0] != '\0' ? buf.data() : "(empty)");
		}
		if (ui_.pushItemWidth != nullptr && ui_.popItemWidth != nullptr) {
			ui_.popItemWidth();
		}
		if (ui_.inputText == nullptr && !edits.empty()) {
			ApplyKeyEditsToBuffer(buf, edits, digitsOnly, maxLen);
		}
	}

	void RenderHostTab(const std::vector<KeyEdit>& edits) noexcept {
		settings_ui::DrawSectionHeader(ui_, "Difficulty");
		constexpr std::array<const char*, 3> kDiffLabels {"Normal##mp_d0", "Nightmare##mp_d1", "Hell##mp_d2"};
		for (uint32_t d = 0; d < 3u; ++d) {
			if (d > 0u) {
				ui_.SameLine(0.0f, 8.0f);
			}
			const bool unlocked     = (selectedChar_.difficultyMask & static_cast<uint8_t>(1u << d)) != 0u;
			const bool selected     = hostDifficulty_ == d;
			int        pushedColors = 0;
			if (!unlocked) {
				PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgSurface);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonHovered, settings_ui::kColBgSurface);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonActive, settings_ui::kColBgSurface);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColText, settings_ui::kColTextDisabled);
			} else if (selected) {
				PushColorIfAvailable(ui_, pushedColors, kImGuiColButton, settings_ui::kColBgControlActive);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColButtonHovered, settings_ui::kColBgControlActive);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColBorder, settings_ui::kColAccentGold);
				PushColorIfAvailable(ui_, pushedColors, kImGuiColText, settings_ui::kColAccentGold);
			}
			if (ui_.button(kDiffLabels[d]) && unlocked) {
				hostDifficulty_ = d;
			}
			if (!unlocked && ui_.IsItemHovered(0) && ui_.beginTooltip != nullptr && ui_.endTooltip != nullptr) {
				ui_.beginTooltip();
				ui_.TextUnformatted("Unlock this difficulty in Single Player first.");
				ui_.endTooltip();
			}
			PopColorsIfAny(ui_, pushedColors);
		}

		ui_.Dummy(0.0f, 8.0f);
		settings_ui::DrawSectionHeader(ui_, "Host Port");
		ui_.TextUnformatted("Port (1024-65535):");
		ui_.SameLine(160.0f, 0.0f);
		RenderTextField("##mp_host_port", portBuf_, 110.0f, true, 5u, edits);

		uint16_t   parsedPort = tcpip::kDefaultPort;
		const bool portValid  = multiplayer_ui::ParsePort(portBuf_.data(), parsedPort);
		if (!portValid) {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColStatusDanger),
			                           "Enter a port between 1024 and 65535.");
		}

		ui_.Dummy(0.0f, 8.0f);
		settings_ui::DrawSectionHeader(ui_, "LAN Address");
		const uint16_t    displayPort = portValid ? parsedPort : tcpip::kDefaultPort;
		const std::string lanAddress  = lanIpv4_ + ":" + std::to_string(displayPort);
		ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColAccentGold), lanAddress.c_str());
		ui_.SameLine(0.0f, 12.0f);
		if (ui_.button("Copy##mp_copy_lan")) {
			CopyTextToClipboard(ui_, lanAddress);
			copiedAt_ = std::chrono::steady_clock::now();
			hasCopied_ = true;
		}
		if (hasCopied_ && (std::chrono::steady_clock::now() - copiedAt_) < std::chrono::seconds(2)) {
			ui_.SameLine(0.0f, 8.0f);
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColStatusOk), "Copied!");
		}
		const std::string loopbackNote =
			"Use 127.0.0.1:" + std::to_string(displayPort) + " for local loopback testing.";
		ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColTextMuted), loopbackNote.c_str());

		ui_.Dummy(0.0f, 12.0f);
		int hostBtnColors = 0;
		if (portValid) {
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColButton, settings_ui::kColAccentGoldDim);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColButtonHovered, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColButtonActive, settings_ui::kColBorderAccent);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColBorder, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColText, settings_ui::kColBgModal);
		} else {
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColButton, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColButtonHovered, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, hostBtnColors, kImGuiColText, settings_ui::kColTextDisabled);
		}
		if (ui_.button("Host Game##mp_host_go") && portValid) {
			StartHostGame(parsedPort);
		}
		PopColorsIfAny(ui_, hostBtnColors);
	}

	void StartHostGame(uint16_t port) noexcept {
		tcpip::SelectedOfflineCharacter freshChar {};
		if (!tcpip::QuerySelectedOfflineCharacter(symbols_, freshChar)) {
			statusBanner_  = "Select an offline character first.";
			statusIsError_ = true;
			return;
		}
		selectedChar_ = freshChar;
		if ((selectedChar_.difficultyMask & static_cast<uint8_t>(1u << hostDifficulty_)) == 0u) {
			statusBanner_  = "Selected difficulty is not unlocked for this character.";
			statusIsError_ = true;
			return;
		}

		PersistTomlEdit("multiplayer", "host_port", static_cast<int64_t>(port));

		const char* missing = nullptr;
		if (!tcpip::LaunchTcpIpHost(symbols_, selectedChar_, hostDifficulty_, port, &missing)) {
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			statusBanner_ = missing != nullptr
			                    ? std::string("Cannot host TCP/IP game: missing binding ") + missing + "."
			                    : "Failed to launch TCP/IP host session.";
			statusIsError_ = true;
			return;
		}
		tcpipLaunchDirty_ = true;
		statusBanner_.clear();
		statusIsError_ = false;
		modalOpen_.store(false, std::memory_order_release);
		ClearPendingKeyEdits();
	}

	void RenderJoinTab(const std::vector<KeyEdit>& edits) noexcept {
		if (connecting_.load(std::memory_order_acquire)) {
			ui_.Dummy(0.0f, 16.0f);
			const std::string msg = "Connecting to " + connectingEndpoint_ + "...";
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColAccentGold), msg.c_str());
			ui_.Dummy(0.0f, 10.0f);
			if (ui_.button("Cancel##mp_cancel_join")) {
				CancelJoinAttempt("Connection cancelled.");
			}
			return;
		}

		settings_ui::DrawSectionHeader(ui_, "Server Address");
		ui_.TextUnformatted("IP or IP:Port:");
		ui_.SameLine(130.0f, 0.0f);
		RenderTextField("##mp_join_endpoint", joinBuf_, 220.0f, false, multiplayer_ui::kMaxEndpointInputLen, edits);

		multiplayer_ui::ParsedEndpoint ep {};
		const bool                     hasInput = joinBuf_[0] != '\0';
		const bool                     validEp  = hasInput && multiplayer_ui::ParseTcpIpEndpoint(joinBuf_.data(), ep);

		ui_.SameLine(0.0f, 10.0f);
		int joinBtnColors = 0;
		if (validEp) {
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColButton, settings_ui::kColAccentGoldDim);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColButtonHovered, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColButtonActive, settings_ui::kColBorderAccent);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColBorder, settings_ui::kColAccentGold);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColText, settings_ui::kColBgModal);
		} else {
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColButton, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColButtonHovered, settings_ui::kColBgSurface);
			PushColorIfAvailable(ui_, joinBtnColors, kImGuiColText, settings_ui::kColTextDisabled);
		}
		if (ui_.button("Join Game##mp_join_go") && validEp) {
			StartJoinGame(ep);
		}
		PopColorsIfAny(ui_, joinBtnColors);

		if (hasInput && !validEp) {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColStatusDanger),
			                           "Enter an IPv4 address (e.g. 127.0.0.1 or 192.168.1.42:4000).");
		} else if (validEp && !multiplayer_ui::IsLoopbackOrPrivateIpv4(ep.ipv4)) {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColStatusWarn),
			                           "Warning: non-LAN address may be blocked by the network guard.");
		} else {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColTextMuted),
			                           "Default port is 4000 when omitted.");
		}

		ui_.Dummy(0.0f, 8.0f);
		settings_ui::DrawSectionHeader(ui_, "Recent Servers");
		if (recentIps_.empty()) {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColTextMuted), "No recent servers.");
			return;
		}

		const settings_ui::UiVec2 avail = ui_.GetContentRegionAvail();
		const settings_ui::UiVec2 listSize {0.0f, (std::max)(80.0f, avail.y - 6.0f)};
		if (ui_.beginChild("##mp_recent_list", &listSize, true, 0)) {
			std::string removeTarget;
			const float rowWidth = (std::max)(180.0f, ui_.GetContentRegionAvail().x - 36.0f);
			for (size_t i = 0; i < recentIps_.size(); ++i) {
				const bool pushedId = (ui_.pushIdInt != nullptr && ui_.popId != nullptr);
				if (pushedId) {
					ui_.pushIdInt(static_cast<int>(2000 + i));
				}
				const std::string& entry = recentIps_[i];
				if (ui_.Selectable(entry.c_str(), false, 0, settings_ui::UiVec2 {rowWidth, 0.0f})) {
					CopyStringToBuf(joinBuf_, entry);
				}
				ui_.SameLine(0.0f, 6.0f);
				if (ui_.button("X")) {
					removeTarget = entry;
				}
				if (pushedId) {
					ui_.popId();
				}
			}
			if (!removeTarget.empty() && multiplayer_ui::RemoveRecentIp(recentIps_, removeTarget)) {
				PersistTomlEdit("multiplayer", "recent_ips", multiplayer_ui::SerializeRecentIps(recentIps_));
			}
		}
		ui_.endChild();
	}

	void StartJoinGame(const multiplayer_ui::ParsedEndpoint& ep) noexcept {
		tcpip::SelectedOfflineCharacter freshChar {};
		if (!tcpip::QuerySelectedOfflineCharacter(symbols_, freshChar)) {
			statusBanner_  = "Select an offline character first.";
			statusIsError_ = true;
			return;
		}
		selectedChar_ = freshChar;

		const std::string normalized = multiplayer_ui::FormatEndpoint(ep);
		(void)multiplayer_ui::AddRecentIp(recentIps_, normalized);
		PersistTomlEdit("multiplayer", "recent_ips", multiplayer_ui::SerializeRecentIps(recentIps_));

		const char* missing = nullptr;
		if (!tcpip::LaunchTcpIpJoin(symbols_, selectedChar_, ep.ipv4.c_str(), ep.port, &missing)) {
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			statusBanner_ = missing != nullptr
			                    ? std::string("Cannot join TCP/IP game: missing binding ") + missing + "."
			                    : "Failed to launch TCP/IP join session.";
			statusIsError_ = true;
			return;
		}

		tcpipLaunchDirty_   = true;
		connectingEndpoint_ = normalized;
		connectStartedAt_   = std::chrono::steady_clock::now();
		sawPendingStatus_   = false;
		statusBanner_.clear();
		statusIsError_ = false;
		connecting_.store(true, std::memory_order_release);
		ClearPendingKeyEdits();
	}

	void RenderModal() noexcept {
		const settings_ui::UiVec2 display = ui_.GetDisplaySize();
		if (display.x <= 1.0f || display.y <= 1.0f) {
			return;
		}

		const std::vector<KeyEdit>    edits = TakePendingKeyEdits();
		const settings_ui::ThemeScope theme = settings_ui::PushOpenLoaderTheme(ui_);
		RenderScrim(display);

		const float maxW   = (std::max)(320.0f, display.x - 16.0f);
		const float maxH   = (std::max)(260.0f, display.y - 16.0f);
		const float modalW = (std::min)(maxW, 520.0f);
		const float modalH = (std::min)(maxH, 420.0f);

		const settings_ui::UiVec2 center {display.x * 0.5f, display.y * 0.5f};
		const settings_ui::UiVec2 pivot {0.5f, 0.5f};
		const settings_ui::UiVec2 modalSize {modalW, modalH};
		ui_.setNextWindowPos(&center, settings_ui::kImGuiCondAlways, &pivot);
		ui_.setNextWindowSize(&modalSize, settings_ui::kImGuiCondAlways);

		constexpr int kModalFlags = settings_ui::kImGuiWindowFlagsNoTitleBar | settings_ui::kImGuiWindowFlagsNoResize
		                            | settings_ui::kImGuiWindowFlagsNoMove | settings_ui::kImGuiWindowFlagsNoScrollbar
		                            | settings_ui::kImGuiWindowFlagsNoScrollWithMouse
		                            | settings_ui::kImGuiWindowFlagsNoCollapse
		                            | settings_ui::kImGuiWindowFlagsNoSavedSettings;

		if (ui_.begin("##ol_multiplayer_modal", nullptr, kModalFlags)) {
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColAccentGold), "TCP/IP Multiplayer");
			ui_.SameLine((std::max)(120.0f, modalW - 50.0f), 0.0f);
			if (ui_.button("X##mp_close")) {
				if (connecting_.load(std::memory_order_acquire)) {
					CancelJoinAttempt("Connection cancelled.");
				}
				modalOpen_.store(false, std::memory_order_release);
				ClearPendingKeyEdits();
			}

			char charSummary[128] {};
			std::snprintf(charSummary, sizeof(charSummary), "Character: %s  (Lv. %u %s)", selectedChar_.name.data(),
			              static_cast<unsigned>(selectedChar_.level),
			              multiplayer_ui::CharacterClassName(selectedChar_.classId));
			ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(settings_ui::kColTextMuted), charSummary);
			ui_.separator();

			const bool isConnecting = connecting_.load(std::memory_order_acquire);
			RenderTabButton("Host Game##mp_tab_host", MultiplayerTab::Host, true, isConnecting);
			RenderTabButton("Join Game##mp_tab_join", MultiplayerTab::Join, false, isConnecting);
			ui_.separator();

			const float               footerReserve = statusBanner_.empty() ? 4.0f : 30.0f;
			const settings_ui::UiVec2 avail         = ui_.GetContentRegionAvail();
			const float               bodyHeight    = avail.y > 0.0f ? (std::max)(120.0f, avail.y - footerReserve)
			                                                         : (std::max)(120.0f, modalH - 130.0f - footerReserve);
			const settings_ui::UiVec2 childSize {0.0f, bodyHeight};
			if (ui_.beginChild("##mp_modal_body", &childSize, false, 0)) {
				if (activeTab_ == MultiplayerTab::Host) {
					RenderHostTab(edits);
				} else {
					RenderJoinTab(edits);
				}
			}
			ui_.endChild();

			if (!statusBanner_.empty()) {
				const settings_ui::UiColor32 col =
					statusIsError_ ? settings_ui::kColStatusDanger : settings_ui::kColStatusOk;
				ui_.TextColoredUnformatted(settings_ui::Color32ToVec4(col), statusBanner_.c_str());
			}
		}
		ui_.end();

		settings_ui::PopOpenLoaderTheme(ui_, theme);
	}

	CoreEventHub&                events_;
	const GameSymbols&           symbols_;
	HostSettings                 initialSettings_;
	LogSink&                     log_;
	settings_ui::SettingsUiImGui ui_;
	bool                         eventsSubscribed_ = false;

	std::filesystem::path openLoaderTomlPath_;
	std::filesystem::path loaderRoot_;

	tcpip::SelectedOfflineCharacter selectedChar_ {};
	MultiplayerTab                  activeTab_       = MultiplayerTab::Host;
	uint32_t                        hostDifficulty_  = tcpip::kDifficultyNormal;
	std::array<char, 16>            portBuf_ {};
	std::array<char, 64>            joinBuf_ {};
	std::string                     lanIpv4_         = "127.0.0.1";
	std::vector<std::string>        recentIps_;
	std::string                     statusBanner_;
	bool                            statusIsError_   = false;
	bool                            hasCopied_       = false;
	std::chrono::steady_clock::time_point copiedAt_ {};

	std::atomic<bool>                     modalOpen_ {false};
	std::atomic<bool>                     connecting_ {false};
	std::atomic<bool>                     pendingCancelConnect_ {false};
	bool                                  sawPendingStatus_ = false;
	bool                                  wasOnCharSelect_  = false;
	bool                                  tcpipLaunchDirty_ = false;
	std::string                           connectingEndpoint_;
	std::chrono::steady_clock::time_point connectStartedAt_ {};

	std::mutex           inputMutex_;
	std::vector<KeyEdit> pendingKeyEdits_;
};

} // namespace

namespace multiplayer_ui {

bool IsMultiplayerUiOpen() noexcept {
	const MultiplayerUiFamily* active = g_activeMultiplayerUi.load(std::memory_order_acquire);
	return active != nullptr && active->IsOpen();
}

} // namespace multiplayer_ui

std::unique_ptr<ServiceFamily> CreateMultiplayerUiFamily(ServiceFamilyContext& context) {
	if (context.symbols == nullptr || context.events == nullptr) {
		return nullptr;
	}
	settings_ui::SettingsUiImGui ui;
	if (!ui.Resolve(*context.symbols)) {
		context.log.Write(LogLevel::Warn, "Multiplayer UI not enabled: required ImGui symbols are not bound.");
		return nullptr;
	}
	const HostSettings defaults;
	const HostSettings& settings = context.settings != nullptr ? *context.settings : defaults;
	auto family = std::make_unique<MultiplayerUiFamily>(*context.events, *context.symbols, settings,
	                                                    context.host.attach(), context.log, ui);
	if (!family->Start()) {
		context.log.Write(LogLevel::Error, "Multiplayer UI could not subscribe to game events.");
		return nullptr;
	}
	return family;
}

} // namespace openloader::core
