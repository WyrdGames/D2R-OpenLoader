#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include "panel_widget_game.h"

#include <openloader/core/core_event_hub.h>
#include <openloader/core/game_symbols.h>
#include <openloader/core/host_session.h>
#include <openloader/core/log.h>
#include <openloader/core/multiplayer_ui.h>
#include <openloader/core/multiplayer_ui_layout.h>
#include <openloader/core/native_ui_helpers.h>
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
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

namespace {

enum class MultiplayerTab : uint8_t { Host, Join };
enum class FocusField : uint8_t { Port, JoinIp };

using multiplayer_ui::KeyEdit;

[[nodiscard]] bool IsModifierVirtualKey(uint32_t vk) noexcept {
	switch (vk) {
	case VK_SHIFT:
	case VK_LSHIFT:
	case VK_RSHIFT:
	case VK_CONTROL:
	case VK_LCONTROL:
	case VK_RCONTROL:
	case VK_MENU:
	case VK_LMENU:
	case VK_RMENU:
	case VK_CAPITAL:
	case VK_NUMLOCK:
		return true;
	default:
		return false;
	}
}

[[nodiscard]] bool IsShiftHeld() noexcept {
	return ((GetKeyState(VK_SHIFT) | GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) & 0x8000) != 0;
}

[[nodiscard]] bool IsControlHeld() noexcept {
	return ((GetKeyState(VK_CONTROL) | GetKeyState(VK_LCONTROL) | GetKeyState(VK_RCONTROL)) & 0x8000) != 0;
}

struct ProcessWindowSearch {
	DWORD processId      = 0;
	DWORD visibleThread  = 0;
	DWORD fallbackThread = 0;
};

BOOL CALLBACK EnumProcessWindowProc(HWND hwnd, LPARAM lParam) noexcept {
	auto* search = reinterpret_cast<ProcessWindowSearch*>(lParam);
	if (search == nullptr) {
		return FALSE;
	}
	DWORD pid = 0;
	const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
	if (tid == 0 || pid != search->processId) {
		return TRUE;
	}
	if (search->fallbackThread == 0) {
		search->fallbackThread = tid;
	}
	if (IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
		search->visibleThread = tid;
		return FALSE;
	}
	return TRUE;
}

[[nodiscard]] DWORD FindGameWindowThreadId() noexcept {
	const DWORD pid = GetCurrentProcessId();
	auto checkHwnd = [pid](HWND hwnd) noexcept -> DWORD {
		if (hwnd == nullptr) {
			return 0;
		}
		DWORD ownerPid = 0;
		const DWORD tid = GetWindowThreadProcessId(hwnd, &ownerPid);
		return ownerPid == pid ? tid : 0;
	};
	if (const DWORD tid = checkHwnd(GetForegroundWindow()); tid != 0) {
		return tid;
	}
	if (const DWORD tid = checkHwnd(GetActiveWindow()); tid != 0) {
		return tid;
	}
	ProcessWindowSearch search {pid, 0, 0};
	(void)EnumWindows(&EnumProcessWindowProc, reinterpret_cast<LPARAM>(&search));
	return search.visibleThread != 0 ? search.visibleThread : search.fallbackThread;
}

[[nodiscard]] bool TranslateVirtualKeyWithLayoutFallback(uint32_t virtualKey, LPARAM lParam, bool shiftDown,
                                                         bool ctrlDown, KeyEdit& out) noexcept {
	if (multiplayer_ui::TranslateVirtualKeyToEdit(virtualKey, shiftDown, ctrlDown, out)) {
		return true;
	}
	if (ctrlDown) {
		return false;
	}
	BYTE keyState[256] {};
	if (!GetKeyboardState(keyState)) {
		return false;
	}
	if (shiftDown) {
		keyState[VK_SHIFT] |= 0x80u;
	}
	wchar_t chars[4] {};
	const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
	const int  count    = ToUnicode(virtualKey, scanCode, keyState, chars, 4, 0);
	if (count == 1) {
		return multiplayer_ui::TranslateCharToEdit(static_cast<uint32_t>(chars[0]), out);
	}
	return false;
}

constexpr int32_t kOnlinePlayPosX  = -624;
constexpr int32_t kOfflinePlayPosX = -305;
constexpr int32_t kPlayPosY        = 1865;
constexpr int32_t kDividerPosX     = -17;
constexpr int32_t kDividerPosY     = 1827;
constexpr int32_t kSecondaryPosX   = 17;
constexpr int32_t kSecondaryPosY   = 1865;
constexpr size_t  kRecentUiRows    = 5u;

struct NativeButtonSyncState {
	void* lastPanel          = nullptr;
	void* lastLabeledButton  = nullptr;
	bool  lastControllerMode = false;
	bool  hasControllerMode  = false;
	bool  wasShown           = false;
};

void SyncNativeMultiplayerButtonUnchecked(const NativeUiWidgetBindings& b, NativeButtonSyncState& state,
                                          bool showButton, bool hasChar) noexcept {
	if (!b.widgetsBound) {
		return;
	}
	void* panel = FindPanel(b, "MainMenuPanel");
	if (panel == nullptr || !IsWidgetVisible(b, panel)) {
		state.lastPanel         = nullptr;
		state.lastLabeledButton = nullptr;
		state.hasControllerMode = false;
		return;
	}

	void* playButton = FindChild(b, panel, "QuickPlayButton");
	void* divider    = FindChild(b, panel, "Divider");
	void* secondary  = FindChild(b, panel, "SecondaryContextButton");

	if (!showButton) {
		if (!state.wasShown) {
			return;
		}
		if (playButton != nullptr) {
			NativeUiRect rect = detail::ReadNativeWidgetField<NativeUiRect>(playButton, b.rectOffset);
			if (rect.x != kOfflinePlayPosX || rect.y != kPlayPosY) {
				rect.x = kOfflinePlayPosX;
				rect.y = kPlayPosY;
				detail::WriteNativeWidgetField(playButton, b.rectOffset, rect);
			}
			SetNavRightPanelBoundary(b, playButton, true);
		}
		if (divider != nullptr) {
			SetWidgetVisible(b, divider, false);
			SetWidgetEnabled(b, divider, false);
		}
		if (secondary != nullptr) {
			SetWidgetVisible(b, secondary, false);
			SetWidgetEnabled(b, secondary, false);
		}
		state.wasShown          = false;
		state.lastPanel         = nullptr;
		state.lastLabeledButton = nullptr;
		state.hasControllerMode = false;
		return;
	}

	if (playButton != nullptr) {
		NativeUiRect rect = detail::ReadNativeWidgetField<NativeUiRect>(playButton, b.rectOffset);
		if (rect.x != kOnlinePlayPosX || rect.y != kPlayPosY) {
			rect.x = kOnlinePlayPosX;
			rect.y = kPlayPosY;
			detail::WriteNativeWidgetField(playButton, b.rectOffset, rect);
		}
		SetNavRightPanelBoundary(b, playButton, !showButton);
	}

	if (divider != nullptr) {
		NativeUiRect rect = detail::ReadNativeWidgetField<NativeUiRect>(divider, b.rectOffset);
		if (rect.x != kDividerPosX || rect.y != kDividerPosY) {
			rect.x = kDividerPosX;
			rect.y = kDividerPosY;
			detail::WriteNativeWidgetField(divider, b.rectOffset, rect);
		}
		SetWidgetVisible(b, divider, true);
		SetWidgetEnabled(b, divider, true);
	}

	if (secondary != nullptr) {
		NativeUiRect rect = detail::ReadNativeWidgetField<NativeUiRect>(secondary, b.rectOffset);
		if (rect.x != kSecondaryPosX || rect.y != kSecondaryPosY) {
			rect.x = kSecondaryPosX;
			rect.y = kSecondaryPosY;
			detail::WriteNativeWidgetField(secondary, b.rectOffset, rect);
		}
		SetWidgetVisible(b, secondary, true);
		SetWidgetEnabled(b, secondary, true);
		const bool controllerMode = IsControllerInputActive(b);
		if (!state.wasShown || panel != state.lastPanel || secondary != state.lastLabeledButton
		    || !state.hasControllerMode || controllerMode != state.lastControllerMode) {
			SetButtonText(b, secondary, "MULTIPLAYER");
			state.lastPanel          = panel;
			state.lastLabeledButton  = secondary;
			state.lastControllerMode = controllerMode;
			state.hasControllerMode  = true;
		}
		SetButtonEnabled(b, secondary, hasChar);
	}

	state.wasShown = true;
}

[[nodiscard]] const char* DifficultyName(uint32_t difficulty) noexcept {
	switch (difficulty) {
	case tcpip::kDifficultyNightmare: return "Nightmare";
	case tcpip::kDifficultyHell: return "Hell";
	default: return "Normal";
	}
}

[[nodiscard]] std::string QueryLocalLanIpv4() {
	ULONG                bufLen = 16384;
	std::vector<uint8_t> buffer(bufLen);
	ULONG                flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
	ULONG                ret   = GetAdaptersAddresses(AF_INET, flags, nullptr,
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
			const auto*   sin = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
			const uint8_t b1  = sin->sin_addr.S_un.S_un_b.s_b1;
			const uint8_t b2  = sin->sin_addr.S_un.S_un_b.s_b2;
			const uint8_t b3  = sin->sin_addr.S_un.S_un_b.s_b3;
			const uint8_t b4  = sin->sin_addr.S_un.S_un_b.s_b4;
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

void CopyTextToClipboard(std::string_view text) noexcept {
	if (text.empty() || !OpenClipboard(nullptr)) {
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

struct PendingHostAttempt {
	uint16_t port            = 0;
	uint32_t startGeneration = 0;
};

class MultiplayerUiFamily;

std::atomic<const MultiplayerUiFamily*> g_activeMultiplayerUi {nullptr};
std::atomic<MultiplayerUiFamily*>       g_keyboardHookOwner {nullptr};
std::atomic<uint32_t>                   g_keyboardHookInFlight {0};

LRESULT CALLBACK MultiplayerGetMsgProc(int code, WPARAM wParam, LPARAM lParam) noexcept;

class MultiplayerUiFamily final : public ServiceFamily, public internal::GameEventSink, public internal::LifecycleSink {
public:
	MultiplayerUiFamily(CoreEventHub& events, const GameSymbols& symbols, const HostSettings& initialSettings,
	                    const internal::AttachSnapshot& attach, internal::LifecycleHub& lifecycleHub, LogSink& log)
		: events_(events), symbols_(symbols), initialSettings_(initialSettings), lifecycleHub_(&lifecycleHub),
		  log_(log), messageSender_(UiMessageSender::TryBind(symbols)) {
		const LaunchScope           launch   = ResolveLaunchScope(ProcessEnvironment());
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
		widgetBindings_  = ResolveNativeUiWidgetBindings(symbols_);
		messageBindings_ = BindNativeUiMessageFields(symbols_);
		g_activeMultiplayerUi.store(this, std::memory_order_release);
	}

	~MultiplayerUiFamily() override {
		Stop();
		const MultiplayerUiFamily* expected = this;
		g_activeMultiplayerUi.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	}

	[[nodiscard]] bool IsOpen() const noexcept { return modalOpen_.load(std::memory_order_acquire); }

	bool Start() {
		RegisterHostVirtualResource(kMultiplayerPanelVirtualPath, BuildOpenLoaderMultiplayerPanelJson(false));
		RegisterHostVirtualResource(kMultiplayerPanelControllerVirtualPath, BuildOpenLoaderMultiplayerPanelJson(true));
		virtualResourceRegistered_ = true;
		if (!events_.Subscribe(*this)) {
			Stop();
			return false;
		}
		eventsSubscribed_ = true;
		if (lifecycleHub_ != nullptr && !lifecycleSubscribed_) {
			if (!lifecycleHub_->addSink(*this)) {
				Stop();
				return false;
			}
			lifecycleSubscribed_ = true;
		}
		return true;
	}

	void UnregisterVirtualResources() noexcept {
		if (!virtualResourceRegistered_) {
			return;
		}
		try {
			UnregisterHostVirtualResource(kMultiplayerPanelVirtualPath);
		} catch (...) {
		}
		try {
			UnregisterHostVirtualResource(kMultiplayerPanelControllerVirtualPath);
		} catch (...) {
		}
		virtualResourceRegistered_ = false;
	}

	void RestoreNativeMultiplayerButton() noexcept {
		if (nativeWidgetFaulted_ || !widgetBindings_.widgetsBound || !nativeSync_.wasShown) {
			return;
		}
		if (!TryRunSeh(nativeWidgetFaulted_,
		               [&]() { SyncNativeMultiplayerButtonUnchecked(widgetBindings_, nativeSync_, false, false); })) {
			log_.Write(LogLevel::Warn,
			           "Character Select native Multiplayer button restore faulted; disabling for the rest of "
			           "this session.");
		}
	}

	void Stop() noexcept {
		if (lifecycleHub_ != nullptr && lifecycleSubscribed_) {
			lifecycleHub_->removeSink(*this);
			lifecycleSubscribed_ = false;
		}
		if (eventsSubscribed_) {
			events_.Unsubscribe(*this);
			eventsSubscribed_ = false;
		}
		CloseModal(multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::Shutdown));
		RestoreNativeMultiplayerButton();
		UnregisterVirtualResources();
	}

	void onShutdown() noexcept override {
		CloseModal(multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::Shutdown));
		RestoreNativeMultiplayerButton();
		UnregisterVirtualResources();
	}

	void onUiFrame(uint64_t) noexcept override {
		if (!settings_ui::IsCharacterSelectVisible()) {
			if (modalOpen_.load(std::memory_order_acquire)) {
				CloseModal(
					multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::LeftCharacterSelect));
			}
			wasOnCharSelect_ = false;
			nativeSync_      = {};
			pendingOpenModal_.store(false, std::memory_order_relaxed);
			pendingCloseModal_.store(false, std::memory_order_relaxed);
			pendingEnterAction_.store(false, std::memory_order_relaxed);
			pendingCancelConnect_.store(false, std::memory_order_relaxed);
			connecting_.store(false, std::memory_order_relaxed);
			CancelPreflight();
			ClearPendingKeyEdits();
			PollHostAttempt(nullptr);
			return;
		}

		// Reset stale TCP/IP state on return to Character Select so Single Player PLAY stays Single Player.
		if (!wasOnCharSelect_ && !connecting_.load(std::memory_order_acquire) && tcpipLaunchDirty_) {
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			tcpipLaunchDirty_ = false;
		}
		wasOnCharSelect_ = true;

		tcpip::SelectedOfflineCharacter selectedChar {};
		const bool                      hasChar = tcpip::QuerySelectedOfflineCharacter(symbols_, selectedChar);

		if (!nativeWidgetFaulted_ && widgetBindings_.widgetsBound) {
			if (!TryRunSeh(nativeWidgetFaulted_, [&]() {
				    SyncNativeMultiplayerButtonUnchecked(widgetBindings_, nativeSync_,
				                                         settings_ui::ShowMultiplayerButton(), hasChar);
			    })) {
				log_.Write(LogLevel::Warn,
				           "Character Select native Multiplayer button sync faulted; disabling for the rest of "
				           "this session.");
			}
		}

		if (pendingCloseModal_.exchange(false, std::memory_order_acq_rel)) {
			CloseModal(multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::UserDismiss));
			return;
		}

		if (pendingOpenModal_.exchange(false, std::memory_order_acq_rel) && settings_ui::ShowMultiplayerButton()
		    && !settings_ui::IsSettingsUiOpen() && hasChar) {
			OpenModal(selectedChar);
		}

		PollHostAttempt(hasChar && !settings_ui::IsSettingsUiOpen() ? &selectedChar : nullptr);

		if (!modalOpen_.load(std::memory_order_acquire)) {
			return;
		}

		if (hasCopied_ && (std::chrono::steady_clock::now() - copiedAt_) >= std::chrono::seconds(2)) {
			hasCopied_    = false;
			modalUiDirty_ = true;
		}

		PollConnectingState();
		if (!modalOpen_.load(std::memory_order_acquire)) {
			return;
		}

		if (!connecting_.load(std::memory_order_acquire)) {
			const std::vector<KeyEdit> edits = TakePendingKeyEdits();
			if (!edits.empty()) {
				bool changed = false;
				if (activeTab_ == MultiplayerTab::Host && focusedField_ == FocusField::Port) {
					changed = multiplayer_ui::ApplyKeyEditsToBuffer(portBuf_, edits, true, 5u, &ReadTextFromClipboard);
				} else if (activeTab_ == MultiplayerTab::Join && focusedField_ == FocusField::JoinIp) {
					changed = multiplayer_ui::ApplyKeyEditsToBuffer(
						joinBuf_, edits, false, multiplayer_ui::kMaxEndpointInputLen, &ReadTextFromClipboard);
				}
				if (changed) {
					modalUiDirty_ = true;
				}
			}
			if (pendingEnterAction_.exchange(false, std::memory_order_acq_rel)) {
				TriggerPrimaryAction();
				if (!modalOpen_.load(std::memory_order_acquire)) {
					return;
				}
			}
		} else {
			pendingEnterAction_.store(false, std::memory_order_relaxed);
		}

		if (!modalPanelFaulted_ && widgetBindings_.widgetsBound) {
			if (!TryRunSeh(modalPanelFaulted_, [&]() { SyncMultiplayerPanelUnchecked(); })) {
				log_.Write(LogLevel::Warn,
				           "Native OpenLoaderMultiplayerPanel sync faulted; disabling panel updates for this session.");
			}
		}
	}

	bool onUiMessage(void* nativeMessage) noexcept override {
		if (nativeMessageFaulted_ || !messageBindings_.bound || nativeMessage == nullptr) {
			return false;
		}
		UiMessage decoded {};
		bool      readOk = false;
		if (!TryRunSeh(nativeMessageFaulted_, [&]() {
			    readOk = ReadNativeUiMessageFields(
					messageBindings_, nativeMessage, decoded.target, decoded.command, decoded.text,
					[](std::string_view target, std::string_view command) noexcept {
						return (target == "PanelManager" && command == "OpenPanel")
						       || target == "OpenLoaderMultiplayer";
					});
		    })) {
			log_.Write(LogLevel::Warn,
			           "Native Multiplayer UI message filter faulted; disabling for the rest of this session.");
			return false;
		}
		if (!readOk) {
			return false;
		}

		if (decoded.target == "FrontEndNavigation" && decoded.command == "ToLobby") {
			if (!settings_ui::IsCharacterSelectVisible() || !settings_ui::ShowMultiplayerButton()) {
				return false;
			}
			if (!modalOpen_.load(std::memory_order_acquire) && !settings_ui::IsSettingsUiOpen()) {
				pendingOpenModal_.store(true, std::memory_order_release);
			}
			return true;
		}

		constexpr std::string_view kRoutedPrefix = "OLMultiplayer:";
		if (decoded.target == "PanelManager" && decoded.command == "OpenPanel" && decoded.text
		    && decoded.text->starts_with(kRoutedPrefix)) {
			HandleMultiplayerMessage(std::string_view(*decoded.text).substr(kRoutedPrefix.size()), {});
			return true;
		}

		if (decoded.target != "OpenLoaderMultiplayer") {
			return false;
		}

		HandleMultiplayerMessage(decoded.command, decoded.text ? std::string_view(*decoded.text) : std::string_view {});
		return true;
	}

	bool onKeyEvent(uint32_t virtualKey, bool down) noexcept override {
		if (!settings_ui::IsCharacterSelectVisible()) {
			return false;
		}
		if (!modalOpen_.load(std::memory_order_acquire)) {
			return false;
		}
		if (!down) {
			return true;
		}
		HandleModalKeyDown(virtualKey, 0, IsShiftHeld(), IsControlHeld(), false);
		return true;
	}

	bool HandleWin32Message(MSG& msg) noexcept {
		if (!modalOpen_.load(std::memory_order_acquire)) {
			return false;
		}
		if (msg.message == WM_KEYDOWN) {
			const uint32_t vk = static_cast<uint32_t>(msg.wParam);
			if (IsModifierVirtualKey(vk)) {
				return false;
			}
			HandleModalKeyDown(vk, msg.lParam, IsShiftHeld(), IsControlHeld(), true);
			msg.message = WM_NULL;
			return true;
		}
		if (msg.message == WM_KEYUP) {
			const uint32_t vk = static_cast<uint32_t>(msg.wParam);
			if (IsModifierVirtualKey(vk)) {
				return false;
			}
			msg.message = WM_NULL;
			return true;
		}
		if (msg.message == WM_CHAR) {
			if (!connecting_.load(std::memory_order_acquire)) {
				KeyEdit edit {};
				if (multiplayer_ui::TranslateCharToEdit(static_cast<uint32_t>(msg.wParam), edit)) {
					EnqueueKeyEdit(edit);
				}
			}
			msg.message = WM_NULL;
			return true;
		}
		return false;
	}

private:
	void HandleModalKeyDown(uint32_t virtualKey, LPARAM lParam, bool shiftDown, bool ctrlDown,
	                        bool allowLayoutFallback) noexcept {
		if (virtualKey == VK_ESCAPE) {
			if (connecting_.load(std::memory_order_acquire)) {
				pendingCancelConnect_.store(true, std::memory_order_release);
			} else {
				pendingCloseModal_.store(true, std::memory_order_release);
				ClearPendingKeyEdits();
			}
			return;
		}
		if (connecting_.load(std::memory_order_acquire)) {
			return;
		}
		if (virtualKey == VK_RETURN) {
			pendingEnterAction_.store(true, std::memory_order_release);
			return;
		}

		KeyEdit edit {};
		const bool hasEdit = allowLayoutFallback
		                         ? TranslateVirtualKeyWithLayoutFallback(virtualKey, lParam, shiftDown, ctrlDown, edit)
		                         : multiplayer_ui::TranslateVirtualKeyToEdit(virtualKey, shiftDown, ctrlDown, edit);
		if (hasEdit) {
			EnqueueKeyEdit(edit);
		}
	}

	void EnqueueKeyEdit(const KeyEdit& edit) noexcept {
		std::lock_guard<std::mutex> lock(inputMutex_);
		if (pendingKeyEdits_.size() < 128u) {
			pendingKeyEdits_.push_back(edit);
		}
	}

	void InstallKeyboardHook() noexcept {
		UninstallKeyboardHook();
		const DWORD threadId = FindGameWindowThreadId();
		if (threadId == 0) {
			return;
		}
		HMODULE mod = nullptr;
		(void)GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		                         reinterpret_cast<LPCWSTR>(&MultiplayerGetMsgProc), &mod);
		g_keyboardHookOwner.store(this, std::memory_order_release);
		keyboardHook_ = SetWindowsHookExW(WH_GETMESSAGE, &MultiplayerGetMsgProc, mod, threadId);
		if (keyboardHook_ == nullptr) {
			MultiplayerUiFamily* expected = this;
			g_keyboardHookOwner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
			if (!loggedKeyboardHookFailure_) {
				loggedKeyboardHookFailure_ = true;
				log_.Write(LogLevel::Warn,
				           "Multiplayer UI failed to install Win32 keyboard hook; modal text entry may not work on "
				           "Character Select.");
			}
		}
	}

	void UninstallKeyboardHook() noexcept {
		MultiplayerUiFamily* expected = this;
		g_keyboardHookOwner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
		if (keyboardHook_ != nullptr) {
			(void)UnhookWindowsHookEx(keyboardHook_);
			keyboardHook_ = nullptr;
		}
		for (int i = 0; i < 64 && g_keyboardHookInFlight.load(std::memory_order_acquire) != 0u; ++i) {
			SwitchToThread();
		}
	}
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
		hasCopied_ = false;
		connecting_.store(false, std::memory_order_release);
		pendingCancelConnect_.store(false, std::memory_order_release);
		pendingCloseModal_.store(false, std::memory_order_release);
		pendingEnterAction_.store(false, std::memory_order_release);
		sawPendingStatus_       = false;
		focusedField_           = activeTab_ == MultiplayerTab::Host ? FocusField::Port : FocusField::JoinIp;
		lastSyncedPanel_        = nullptr;
		lastSyncedTabIndex_     = -1;
		pendingFocusSync_       = true;
		pendingFocusWidgetName_.clear();
		hiddenPanelFrames_      = 0;
		ClearPendingKeyEdits();

		if (!messageSender_.Send("PanelManager", "OpenPanel", kMultiplayerPanelName)) {
			log_.Write(LogLevel::Warn, "Failed to open native OpenLoaderMultiplayerPanel.");
			return;
		}
		modalOpen_.store(true, std::memory_order_release);
		InstallKeyboardHook();
		modalUiDirty_ = true;
	}

	void CloseModal(bool cancelIfConnecting = true) noexcept {
		if (cancelIfConnecting && connecting_.load(std::memory_order_acquire)) {
			EndJoinAttempt({});
		}
		CancelPreflight();
		pendingCancelConnect_.store(false, std::memory_order_release);
		pendingCloseModal_.store(false, std::memory_order_release);
		pendingEnterAction_.store(false, std::memory_order_release);
		ClearPendingKeyEdits();
		const bool wasOpen = modalOpen_.exchange(false, std::memory_order_acq_rel);
		UninstallKeyboardHook();
		if (wasOpen) {
			(void)messageSender_.Send("PanelManager", "ClosePanel", kMultiplayerPanelName);
		}
		lastSyncedPanel_    = nullptr;
		lastSyncedTabIndex_ = -1;
		pendingFocusSync_   = false;
		pendingFocusWidgetName_.clear();
		hiddenPanelFrames_  = 0;
		modalUiDirty_       = false;
	}

	void CancelPreflight() noexcept {
		joinPreflight_.Cancel();
		preflightActive_ = false;
	}

	void EndJoinAttempt(std::string banner) noexcept {
		// No game session exists until the preflight succeeds and the join launches.
		if (!preflightActive_) {
			(void)tcpip::DisconnectTcpIpClientSession(symbols_);
		}
		CancelPreflight();
		tcpip::ResetLaunchStateToSinglePlayer(symbols_);
		connecting_.store(false, std::memory_order_release);
		pendingCancelConnect_.store(false, std::memory_order_release);
		sawPendingStatus_ = false;
		statusBanner_     = std::move(banner);
		pendingFocusSync_ = true;
		pendingFocusWidgetName_.clear();
		modalUiDirty_     = true;
	}

	void PollConnectingState() noexcept {
		if (!connecting_.load(std::memory_order_acquire)) {
			return;
		}
		if (pendingCancelConnect_.exchange(false, std::memory_order_acq_rel)) {
			EndJoinAttempt({});
			return;
		}
		if (preflightActive_) {
			PollPreflight();
			return;
		}
		int32_t status = tcpip::kClientSessionPending;
		if (!tcpip::QueryTcpIpClientSessionStatus(symbols_, status)) {
			return;
		}
		if (status == tcpip::kClientSessionConnected) {
			connecting_.store(false, std::memory_order_release);
			CloseModal(multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::Connected));
			return;
		}
		if (status == tcpip::kClientSessionPending) {
			sawPendingStatus_ = true;
			return;
		}
		if (status == tcpip::kClientSessionFailed
		    && multiplayer_ui::IsJoinFailureFinal(sawPendingStatus_, joinAttemptsAtStart_,
		                                          tcpip::QueryJoinAttempts(symbols_),
		                                          std::chrono::steady_clock::now() - connectStartedAt_)) {
			const std::string failure = "Failed to connect to " + connectingEndpoint_ + ".";
			log_.Write(LogLevel::Warn, failure);
			EndJoinAttempt(failure);
		}
	}

	void PollPreflight() noexcept {
		if (std::chrono::steady_clock::now() - connectStartedAt_ >= multiplayer_ui::kJoinPreflightTimeout) {
			log_.Write(LogLevel::Warn, "Connection to " + connectingEndpoint_ + " timed out.");
			EndJoinAttempt("Failed to connect to " + connectingEndpoint_ + " (timed out).");
			return;
		}
		const tcpip::JoinPreflightResult result = joinPreflight_.Poll();
		if (result.state == tcpip::JoinPreflightState::Pending) {
			return;
		}
		if (result.state == tcpip::JoinPreflightState::Connected) {
			CompleteJoinLaunch();
			return;
		}
		const std::string failure = PreflightFailure(connectingEndpoint_, result.error);
		log_.Write(LogLevel::Warn, failure);
		EndJoinAttempt(failure);
	}

	[[nodiscard]] static std::string PreflightFailure(const std::string& endpoint, int32_t error) {
		return "Failed to connect to " + endpoint + " (error " + std::to_string(error) + ").";
	}

	// A null character means a late bind failure cannot be shown yet and stays pending.
	void PollHostAttempt(const tcpip::SelectedOfflineCharacter* character) noexcept {
		if (!pendingHost_) {
			return;
		}
		const tcpip::ListenerState listener = tcpip::QueryListenerState(symbols_);
		if (!listener.available || listener.generation == pendingHost_->startGeneration) {
			return;
		}
		if (listener.state == tcpip::kListenerReady) {
			pendingHost_.reset();
			return;
		}
		if (listener.state != tcpip::kListenerFailed || character == nullptr) {
			return;
		}
		const std::string port  = std::to_string(pendingHost_->port);
		const std::string error = std::to_string(listener.error);
		pendingHost_.reset();
		log_.Write(LogLevel::Warn, "TCP/IP host listener failed on port " + port + " (error " + error + ").");
		tcpip::ResetLaunchStateToSinglePlayer(symbols_);
		tcpipLaunchDirty_ = false;
		activeTab_        = MultiplayerTab::Host;
		if (!modalOpen_.load(std::memory_order_acquire)) {
			OpenModal(*character);
		}
		CopyStringToBuf(portBuf_, port);
		focusedField_     = FocusField::Port;
		statusBanner_ = listener.error != 0
		                    ? "Port " + port + " unavailable (error " + error + "). Retry."
		                    : "Port " + port + " unavailable. Retry.";
		pendingFocusSync_ = true;
		pendingFocusWidgetName_.clear();
		modalUiDirty_     = true;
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

	void TriggerPrimaryAction() noexcept {
		if (activeTab_ == MultiplayerTab::Host) {
			uint16_t parsedPort = tcpip::kDefaultPort;
			if (multiplayer_ui::ParsePort(portBuf_.data(), parsedPort)) {
				StartHostGame(parsedPort);
			}
		} else {
			multiplayer_ui::ParsedEndpoint ep {};
			if (joinBuf_[0] != '\0' && multiplayer_ui::ParseTcpIpEndpoint(joinBuf_.data(), ep)) {
				StartJoinGame(ep);
			}
		}
	}

	void StartHostGame(uint16_t port) noexcept {
		tcpip::SelectedOfflineCharacter freshChar {};
		if (!tcpip::QuerySelectedOfflineCharacter(symbols_, freshChar)) {
			statusBanner_ = "Select an offline character first.";
			modalUiDirty_ = true;
			return;
		}
		selectedChar_ = freshChar;
		if ((selectedChar_.difficultyMask & static_cast<uint8_t>(1u << hostDifficulty_)) == 0u) {
			statusBanner_ = "Selected difficulty is not unlocked for this character.";
			modalUiDirty_ = true;
			return;
		}

		int32_t probeError = 0;
		if (!tcpip::ProbeHostPortAvailable(port, initialSettings_.multiplayerAllowLan, &probeError)) {
			const std::string unavailable = "Port " + std::to_string(port) + " is unavailable (error "
			                                + std::to_string(probeError) + ").";
			log_.Write(LogLevel::Warn, "TCP/IP host not launched. " + unavailable);
			statusBanner_ = unavailable + " Retry after freeing it or choose another port.";
			modalUiDirty_ = true;
			return;
		}

		PersistTomlEdit("multiplayer", "host_port", static_cast<int64_t>(port));

		const tcpip::ListenerState before = tcpip::QueryListenerState(symbols_);
		pendingHost_.reset();
		if (before.available) {
			pendingHost_ = PendingHostAttempt {port, before.generation};
		}

		const char* missing = nullptr;
		if (!tcpip::LaunchTcpIpHost(symbols_, selectedChar_, hostDifficulty_, port, &missing)) {
			pendingHost_.reset();
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			statusBanner_ = missing != nullptr
			                    ? std::string("Cannot host TCP/IP game: missing binding ") + missing + "."
			                    : "Failed to launch TCP/IP host session.";
			modalUiDirty_ = true;
			return;
		}
		tcpipLaunchDirty_ = true;
		statusBanner_.clear();
		CloseModal(false);
	}

	void StartJoinGame(const multiplayer_ui::ParsedEndpoint& ep) noexcept {
		tcpip::SelectedOfflineCharacter freshChar {};
		if (!tcpip::QuerySelectedOfflineCharacter(symbols_, freshChar)) {
			statusBanner_ = "Select an offline character first.";
			modalUiDirty_ = true;
			return;
		}
		selectedChar_ = freshChar;
		statusBanner_.clear();
		pendingHost_.reset();

		const std::string normalized = multiplayer_ui::FormatEndpoint(ep);
		(void)multiplayer_ui::AddRecentIp(recentIps_, normalized);
		PersistTomlEdit("multiplayer", "recent_ips", multiplayer_ui::SerializeRecentIps(recentIps_));

		pendingJoinEp_      = ep;
		connectingEndpoint_ = normalized;

		const tcpip::JoinPreflightResult result = joinPreflight_.Start(ep.ipv4.c_str(), ep.port);
		if (result.state == tcpip::JoinPreflightState::Connected) {
			CompleteJoinLaunch();
			return;
		}
		if (result.state != tcpip::JoinPreflightState::Pending) {
			statusBanner_ = PreflightFailure(normalized, result.error);
			log_.Write(LogLevel::Warn, statusBanner_);
			modalUiDirty_ = true;
			return;
		}
		preflightActive_ = true;
		ShowConnecting();
	}

	void CompleteJoinLaunch() noexcept {
		preflightActive_     = false;
		joinAttemptsAtStart_ = tcpip::QueryJoinAttempts(symbols_);

		const char* missing = nullptr;
		if (!tcpip::LaunchTcpIpJoin(symbols_, selectedChar_, pendingJoinEp_.ipv4.c_str(), pendingJoinEp_.port,
		                            &missing)) {
			tcpip::ResetLaunchStateToSinglePlayer(symbols_);
			connecting_.store(false, std::memory_order_release);
			statusBanner_ = missing != nullptr
			                    ? std::string("Cannot join TCP/IP game: missing binding ") + missing + "."
			                    : "Failed to launch TCP/IP join session.";
			pendingFocusSync_ = true;
			pendingFocusWidgetName_.clear();
			modalUiDirty_ = true;
			return;
		}

		tcpipLaunchDirty_ = true;
		ShowConnecting();
	}

	void ShowConnecting() noexcept {
		connectStartedAt_ = std::chrono::steady_clock::now();
		sawPendingStatus_ = false;
		connecting_.store(true, std::memory_order_release);
		ClearPendingKeyEdits();
		pendingFocusSync_ = true;
		pendingFocusWidgetName_.clear();
		modalUiDirty_     = true;
	}

	void HandleMultiplayerMessage(std::string_view command, std::string_view arg) noexcept {
		if (command == "Close") {
			CloseModal(multiplayer_ui::ShouldCancelJoinOnModalClose(multiplayer_ui::ModalCloseReason::UserDismiss));
			return;
		}
		if (command == "CancelConnect") {
			if (connecting_.load(std::memory_order_acquire)) {
				EndJoinAttempt({});
			}
			return;
		}
		if (connecting_.load(std::memory_order_acquire)) {
			if (command == "TabHost" || command == "TabJoin" || command == "Tab") {
				lastSyncedTabIndex_ = -1;
				modalUiDirty_       = true;
			}
			return;
		}
		if (command == "TabHost" || (command == "Tab" && arg == "Host")) {
			if (activeTab_ != MultiplayerTab::Host) {
				activeTab_        = MultiplayerTab::Host;
				focusedField_     = FocusField::Port;
				statusBanner_.clear();
				ClearPendingKeyEdits();
				pendingFocusSync_ = true;
				pendingFocusWidgetName_.clear();
				modalUiDirty_     = true;
			}
		} else if (command == "TabJoin" || (command == "Tab" && arg == "Join")) {
			if (activeTab_ != MultiplayerTab::Join) {
				activeTab_        = MultiplayerTab::Join;
				focusedField_     = FocusField::JoinIp;
				statusBanner_.clear();
				ClearPendingKeyEdits();
				pendingFocusSync_ = true;
				pendingFocusWidgetName_.clear();
				modalUiDirty_     = true;
			}
		} else if (command == "DiffDec" || command == "DiffInc" || command == "Diff") {
			const int delta = (command == "DiffDec" || (command == "Diff" && arg == "-1"))
			                      ? -1
			                      : ((command == "DiffInc" || (command == "Diff" && arg == "1")) ? 1 : 0);
			if (delta != 0) {
				uint32_t candidate = hostDifficulty_;
				for (uint32_t step = 0; step < 3u; ++step) {
					candidate = static_cast<uint32_t>((static_cast<int>(candidate) + delta + 3) % 3);
					if ((selectedChar_.difficultyMask & static_cast<uint8_t>(1u << candidate)) != 0u) {
						hostDifficulty_ = candidate;
						modalUiDirty_   = true;
						break;
					}
				}
			}
		} else if (command == "PortDec" || command == "PortInc") {
			if (multiplayer_ui::ApplyPortStepperCommand(portBuf_, command)) {
				focusedField_ = FocusField::Port;
				ClearPendingKeyEdits();
				modalUiDirty_ = true;
			}
		} else if (command == "FocusPort" || (command == "Focus" && arg == "Port")) {
			focusedField_ = FocusField::Port;
			modalUiDirty_ = true;
		} else if (command == "FocusJoinIp" || (command == "Focus" && arg == "JoinIp")) {
			focusedField_ = FocusField::JoinIp;
			modalUiDirty_ = true;
		} else if (command == "PasteJoinIp") {
			const std::string            clip = ReadTextFromClipboard();
			std::array<char, 64>         nextBuf {};
			const std::array<KeyEdit, 1> pasteEdit {{{KeyEdit::Kind::Paste, '\0'}}};
			if (multiplayer_ui::ApplyKeyEditsToBuffer(nextBuf, pasteEdit, false, multiplayer_ui::kMaxEndpointInputLen,
			                                          [&]() { return clip; })) {
				joinBuf_      = nextBuf;
				focusedField_ = FocusField::JoinIp;
				ClearPendingKeyEdits();
				modalUiDirty_ = true;
			}
		} else if (command == "CopyLan") {
			uint16_t          parsedPort  = tcpip::kDefaultPort;
			const uint16_t    displayPort = multiplayer_ui::ParsePort(portBuf_.data(), parsedPort) ? parsedPort : tcpip::kDefaultPort;
			const std::string lanAddress  = lanIpv4_ + ":" + std::to_string(displayPort);
			CopyTextToClipboard(lanAddress);
			copiedAt_     = std::chrono::steady_clock::now();
			hasCopied_    = true;
			modalUiDirty_ = true;
		} else if (command == "Host") {
			uint16_t parsedPort = tcpip::kDefaultPort;
			if (multiplayer_ui::ParsePort(portBuf_.data(), parsedPort)) {
				StartHostGame(parsedPort);
			}
		} else if (command == "Join") {
			multiplayer_ui::ParsedEndpoint ep {};
			if (joinBuf_[0] != '\0' && multiplayer_ui::ParseTcpIpEndpoint(joinBuf_.data(), ep)) {
				StartJoinGame(ep);
			}
		} else {
			constexpr std::string_view kRecentSelectPrefix = "RecentSelect";
			constexpr std::string_view kRecentDeletePrefix = "RecentDelete";
			const bool isSelect = command.size() >= kRecentSelectPrefix.size()
			                      && command.compare(0, kRecentSelectPrefix.size(), kRecentSelectPrefix) == 0;
			const bool isDelete = !isSelect && command.size() >= kRecentDeletePrefix.size()
			                      && command.compare(0, kRecentDeletePrefix.size(), kRecentDeletePrefix) == 0;
			if (isSelect || isDelete) {
				const size_t           prefixLen = isSelect ? kRecentSelectPrefix.size() : kRecentDeletePrefix.size();
				const std::string_view suffix    = command.substr(prefixLen);
				const std::string_view idxView   = suffix.empty() ? arg : suffix;
				if (idxView.size() == 1u && idxView[0] >= '0' && idxView[0] < static_cast<char>('0' + kRecentUiRows)) {
					const size_t idx = static_cast<size_t>(idxView[0] - '0');
					if (idx < recentIps_.size()) {
						if (isSelect) {
							CopyStringToBuf(joinBuf_, recentIps_[idx]);
							focusedField_ = FocusField::JoinIp;
							if (QueryControllerInputActive()) {
								pendingFocusSync_       = true;
								pendingFocusWidgetName_ = "MpJoinActionBtn";
							}
							modalUiDirty_ = true;
						} else {
							const std::string target = recentIps_[idx];
							if (multiplayer_ui::RemoveRecentIp(recentIps_, target)) {
								PersistTomlEdit("multiplayer", "recent_ips", multiplayer_ui::SerializeRecentIps(recentIps_));
								pendingFocusSync_ = true;
								if (recentIps_.empty()) {
									pendingFocusWidgetName_.clear();
								} else {
									const size_t nextIdx = std::min(idx, recentIps_.size() - 1u);
									pendingFocusWidgetName_ = "MpRecentBtn" + std::to_string(nextIdx);
								}
								modalUiDirty_ = true;
							}
						}
					}
				}
			}
		}
	}

	[[nodiscard]] bool QueryControllerInputActive() noexcept {
		if (modalPanelFaulted_ || nativeWidgetFaulted_) {
			return false;
		}
		bool active = false;
		if (!TryRunSeh(modalPanelFaulted_, [&]() { active = IsControllerInputActive(widgetBindings_); })) {
			log_.Write(LogLevel::Warn,
			           "Native OpenLoaderMultiplayerPanel controller input query faulted; disabling panel updates for "
			           "this session.");
			return false;
		}
		return active;
	}

	void SyncMultiplayerPanelUnchecked() {
		const NativeUiWidgetBindings& b     = widgetBindings_;
		void*                         panel = FindPanel(b, kMultiplayerPanelName);
		if (panel == nullptr || !IsWidgetVisible(b, panel)) {
			// Guard against native Modal self-dismissal leaving C++ modal state stale.
			if (lastSyncedPanel_ != nullptr && ++hiddenPanelFrames_ >= 3u) {
				pendingCloseModal_.store(true, std::memory_order_release);
			}
			return;
		}
		hiddenPanelFrames_ = 0;

		const bool panelChanged = (panel != lastSyncedPanel_);
		if (!modalUiDirty_ && !panelChanged && !pendingFocusSync_) {
			return;
		}
		void* frame = FindChild(b, panel, "Frame");
		if (frame == nullptr) {
			return;
		}

		char charSummary[128] {};
		std::snprintf(charSummary, sizeof(charSummary), "%s (Lv. %u %s)", selectedChar_.name.data(),
		              static_cast<unsigned>(selectedChar_.level),
		              multiplayer_ui::CharacterClassName(selectedChar_.classId));
		SetTextBoxText(b, FindChild(b, frame, "CharSummary"), charSummary);

		const bool    isConnecting    = connecting_.load(std::memory_order_acquire);
		const bool    showHost        = activeTab_ == MultiplayerTab::Host;
		const int32_t desiredTabIndex = showHost ? 0 : 1;

		if (void* modeTabs = FindChild(b, frame, "MpModeTabs"); modeTabs != nullptr) {
			if (panelChanged || desiredTabIndex != lastSyncedTabIndex_) {
				SelectTabBarIndex(b, modeTabs, desiredTabIndex, false);
				lastSyncedTabIndex_ = desiredTabIndex;
			}
			SetWidgetEnabled(b, modeTabs, !isConnecting);
		}

		void* hostTab = FindChild(b, frame, "HostTabContent");
		void* joinTab = FindChild(b, frame, "JoinTabContent");
		SetWidgetVisible(b, hostTab, showHost);
		SetWidgetEnabled(b, hostTab, showHost);
		SetWidgetVisible(b, joinTab, !showHost);
		SetWidgetEnabled(b, joinTab, !showHost);

		bool  hostPortValid = false;
		bool  joinEpValid   = false;
		void* joinIdle      = nullptr;
		void* joinConn      = nullptr;

		if (showHost && hostTab != nullptr) {
			uint32_t unlockedCount = 0;
			for (uint32_t d = 0; d < 3u; ++d) {
				if ((selectedChar_.difficultyMask & static_cast<uint8_t>(1u << d)) != 0u) {
					++unlockedCount;
				}
			}
			SetTextBoxText(b, FindChild(b, hostTab, "MpDiffValue"), DifficultyName(hostDifficulty_));
			SetButtonEnabled(b, FindChild(b, hostTab, "MpDiffLeft"), unlockedCount > 1u);
			SetButtonEnabled(b, FindChild(b, hostTab, "MpDiffRight"), unlockedCount > 1u);
			const char* diffHint = (selectedChar_.difficultyMask & 0x7u) != 0x7u
			                           ? "Unlock higher difficulties in Single Player."
			                           : "";
			SetTextBoxText(b, FindChild(b, hostTab, "MpDiffHint"), diffHint);

			std::string portDisplay(portBuf_.data());
			if (focusedField_ == FocusField::Port) {
				portDisplay.push_back('_');
			}
			SetTextBoxText(b, FindChild(b, hostTab, "MpPortText"), portDisplay);

			uint16_t       parsedPort  = tcpip::kDefaultPort;
			const bool     portValid   = multiplayer_ui::ParsePort(portBuf_.data(), parsedPort);
			hostPortValid              = portValid;
			const uint16_t displayPort = portValid ? parsedPort : tcpip::kDefaultPort;
			const std::string lanAddress = lanIpv4_ + ":" + std::to_string(displayPort);
			SetTextBoxText(b, FindChild(b, hostTab, "MpLanAddressText"), lanAddress);
			SetButtonText(b, FindChild(b, hostTab, "MpCopyLanBtn"), hasCopied_ ? "COPIED!" : "COPY");

			const std::string hostHint =
				portValid ? ("Use 127.0.0.1:" + std::to_string(displayPort) + " for local loopback testing.")
				          : "Enter a port between 1024 and 65535.";
			SetTextBoxText(b, FindChild(b, hostTab, "MpHostHint"), hostHint);
			SetButtonEnabled(b, FindChild(b, hostTab, "MpHostActionBtn"), portValid);
		}

		if (!showHost && joinTab != nullptr) {
			joinIdle = FindChild(b, joinTab, "JoinIdleContent");
			joinConn = FindChild(b, joinTab, "JoinConnectingContent");
			SetWidgetVisible(b, joinIdle, !isConnecting);
			SetWidgetEnabled(b, joinIdle, !isConnecting);
			SetWidgetVisible(b, joinConn, isConnecting);
			SetWidgetEnabled(b, joinConn, isConnecting);

			if (!isConnecting && joinIdle != nullptr) {
				std::string joinDisplay(joinBuf_.data());
				if (focusedField_ == FocusField::JoinIp) {
					joinDisplay.push_back('_');
				}
				SetTextBoxText(b, FindChild(b, joinIdle, "MpJoinIpText"), joinDisplay);

				multiplayer_ui::ParsedEndpoint ep {};
				const bool                     hasInput = joinBuf_[0] != '\0';
				const bool                     validEp  = hasInput && multiplayer_ui::ParseTcpIpEndpoint(joinBuf_.data(), ep);
				joinEpValid                             = validEp;

				const char* joinHint = "Default port is 4000 when omitted.";
				if (hasInput && !validEp) {
					joinHint = "Enter an IPv4 address (e.g. 127.0.0.1 or 192.168.1.42:4000).";
				} else if (validEp && !multiplayer_ui::IsLoopbackOrPrivateIpv4(ep.ipv4)) {
					joinHint = "Warning: non-LAN address may be blocked by the network guard.";
				}
				SetTextBoxText(b, FindChild(b, joinIdle, "MpJoinHint"), joinHint);
				SetButtonEnabled(b, FindChild(b, joinIdle, "MpJoinActionBtn"), validEp);

				SetWidgetVisible(b, FindChild(b, joinIdle, "MpRecentEmpty"), recentIps_.empty());
				for (size_t i = 0; i < kRecentUiRows; ++i) {
					char rowName[32] {};
					std::snprintf(rowName, sizeof(rowName), "MpRecentRow%zu", i);
					void*      row     = FindChild(b, joinIdle, rowName);
					const bool showRow = i < recentIps_.size();
					SetWidgetVisible(b, row, showRow);
					SetWidgetEnabled(b, row, showRow);
					if (showRow && row != nullptr) {
						char btnName[32] {};
						std::snprintf(btnName, sizeof(btnName), "MpRecentBtn%zu", i);
						SetButtonText(b, FindChild(b, row, btnName), recentIps_[i]);
					}
				}
			}

			if (isConnecting && joinConn != nullptr) {
				const std::string msg = "Connecting to " + connectingEndpoint_ + "...";
				SetTextBoxText(b, FindChild(b, joinConn, "MpConnectingText"), msg);
			}
		}

		SetTextBoxText(b, FindChild(b, frame, "MpStatusBanner"), statusBanner_);

		if (panelChanged || pendingFocusSync_) {
			FocusPanel(b, panel);
			void* focusTarget = nullptr;
			if (!pendingFocusWidgetName_.empty()) {
				void* scope = showHost ? hostTab : (isConnecting ? joinConn : joinIdle);
				if (scope != nullptr) {
					focusTarget = FindChild(b, scope, pendingFocusWidgetName_.c_str());
				}
			}
			if (focusTarget == nullptr) {
				if (showHost && hostTab != nullptr) {
					focusTarget = FindChild(b, hostTab, hostPortValid ? "MpHostActionBtn" : "MpPortFocusBtn");
				} else if (isConnecting && joinConn != nullptr) {
					focusTarget = FindChild(b, joinConn, "MpCancelConnectBtn");
				} else if (!isConnecting && joinIdle != nullptr) {
					focusTarget = FindChild(b, joinIdle, joinEpValid ? "MpJoinActionBtn" : "MpJoinIpFocusBtn");
				}
			}
			if (focusTarget != nullptr) {
				FocusWidget(b, focusTarget);
			}
			pendingFocusSync_ = false;
			pendingFocusWidgetName_.clear();
		}

		lastSyncedPanel_ = panel;
		modalUiDirty_    = false;
	}

	CoreEventHub&           events_;
	const GameSymbols&      symbols_;
	HostSettings            initialSettings_;
	internal::LifecycleHub* lifecycleHub_              = nullptr;
	LogSink&                log_;
	UiMessageSender         messageSender_;
	bool                    eventsSubscribed_          = false;
	bool                    lifecycleSubscribed_       = false;
	bool                    virtualResourceRegistered_ = false;

	std::filesystem::path openLoaderTomlPath_;
	std::filesystem::path loaderRoot_;

	tcpip::SelectedOfflineCharacter       selectedChar_ {};
	MultiplayerTab                        activeTab_      = MultiplayerTab::Host;
	FocusField                            focusedField_   = FocusField::Port;
	uint32_t                              hostDifficulty_ = tcpip::kDifficultyNormal;
	std::array<char, 16>                  portBuf_ {};
	std::array<char, 64>                  joinBuf_ {};
	std::string                           lanIpv4_        = "127.0.0.1";
	std::vector<std::string>              recentIps_;
	std::string                           statusBanner_;
	bool                                  hasCopied_      = false;
	std::chrono::steady_clock::time_point copiedAt_ {};

	std::atomic<bool>                     modalOpen_ {false};
	std::atomic<bool>                     connecting_ {false};
	std::atomic<bool>                     pendingCancelConnect_ {false};
	std::atomic<bool>                     pendingOpenModal_ {false};
	std::atomic<bool>                     pendingCloseModal_ {false};
	std::atomic<bool>                     pendingEnterAction_ {false};
	bool                                  nativeWidgetFaulted_  = false;
	bool                                  nativeMessageFaulted_ = false;
	bool                                  modalPanelFaulted_    = false;
	NativeUiWidgetBindings                widgetBindings_ {};
	NativeUiMessageFieldOffsets           messageBindings_ {};
	NativeButtonSyncState                 nativeSync_ {};
	void*                                 lastSyncedPanel_    = nullptr;
	int32_t                               lastSyncedTabIndex_ = -1;
	bool                                  pendingFocusSync_   = false;
	std::string                           pendingFocusWidgetName_;
	uint32_t                              hiddenPanelFrames_  = 0;
	bool                                  modalUiDirty_       = false;
	bool                                  sawPendingStatus_ = false;
	bool                                  wasOnCharSelect_  = false;
	bool                                  tcpipLaunchDirty_ = false;
	std::string                           connectingEndpoint_;
	std::chrono::steady_clock::time_point connectStartedAt_ {};
	std::optional<uint32_t>               joinAttemptsAtStart_;
	tcpip::JoinPreflight                  joinPreflight_;
	multiplayer_ui::ParsedEndpoint        pendingJoinEp_ {};
	bool                                  preflightActive_ = false;
	std::optional<PendingHostAttempt>     pendingHost_;

	HHOOK                keyboardHook_              = nullptr;
	bool                 loggedKeyboardHookFailure_ = false;
	std::mutex           inputMutex_;
	std::vector<KeyEdit> pendingKeyEdits_;
};

LRESULT CALLBACK MultiplayerGetMsgProc(int code, WPARAM wParam, LPARAM lParam) noexcept {
	if (code == HC_ACTION && wParam == PM_REMOVE && lParam != 0) {
		g_keyboardHookInFlight.fetch_add(1u, std::memory_order_acq_rel);
		if (MultiplayerUiFamily* owner = g_keyboardHookOwner.load(std::memory_order_acquire); owner != nullptr) {
			(void)owner->HandleWin32Message(*reinterpret_cast<MSG*>(lParam));
		}
		g_keyboardHookInFlight.fetch_sub(1u, std::memory_order_release);
	}
	return CallNextHookEx(nullptr, code, wParam, lParam);
}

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
	const HostSettings  defaults;
	const HostSettings& settings = context.settings != nullptr ? *context.settings : defaults;
	auto                family   = std::make_unique<MultiplayerUiFamily>(*context.events, *context.symbols, settings,
	                                                                     context.host.attach(), context.lifecycleHub, context.log);
	if (!family->Start()) {
		context.log.Write(LogLevel::Error, "Multiplayer UI could not subscribe to game events.");
		return nullptr;
	}
	return family;
}

} // namespace openloader::core
