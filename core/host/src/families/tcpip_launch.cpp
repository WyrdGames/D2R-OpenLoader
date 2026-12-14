#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <openloader/core/tcpip_launch.h>

#include <atomic>
#include <cstring>
#include <utility>

#pragma comment(lib, "ws2_32.lib")

namespace openloader::core::tcpip {

namespace {

using GetSelectedFn       = void (*)(void* selectionOut);
using CharacterAtFn       = void* (*)(const void* ref);
using GetLaunchParamsFn   = void* (*)();
using LaunchCharacterFn   = uintptr_t (*)(uint32_t difficulty, void* ref);
using SetHostPortFn       = void (*)(uint16_t port);
using SessionStatusFn     = int32_t (*)();
using SessionDisconnectFn = void (*)();
using JoinAttemptsFn      = uint32_t (*)();
using ListenerStateFn     = int32_t (*)(uint16_t* port, int32_t* error, uint32_t* generation);

template <class T>
[[nodiscard]] T ReadField(const void* base, uintptr_t offset) noexcept {
	T value {};
	std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(value));
	return value;
}

template <class T>
void WriteField(void* base, uintptr_t offset, T value) noexcept {
	std::memcpy(static_cast<uint8_t*>(base) + offset, &value, sizeof(value));
}

[[nodiscard]] LaunchCharacterFn ResolveLaunchCharacterFn(const GameSymbols& symbols) noexcept {
	if (auto fn = symbols.Fn<LaunchCharacterFn>("game.fn.frontend_launch_character"); fn != nullptr) {
		return fn;
	}
	return symbols.Fn<LaunchCharacterFn>("game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning");
}

void SetMissing(const char** outMissing, const char* name) noexcept {
	if (outMissing != nullptr) {
		*outMissing = name;
	}
}

[[nodiscard]] bool TryExclusiveBind(uint32_t hostOrderAddr, uint16_t port, int32_t* outError) noexcept {
	const SOCKET probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (probe == INVALID_SOCKET) {
		*outError = WSAGetLastError();
		return false;
	}
	const BOOL  exclusive = TRUE;
	sockaddr_in address {};
	address.sin_family      = AF_INET;
	address.sin_port        = htons(port);
	address.sin_addr.s_addr = htonl(hostOrderAddr);
	const bool ok = setsockopt(probe, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
	                           sizeof(exclusive)) == 0
	                && bind(probe, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
	*outError = ok ? 0 : WSAGetLastError();
	closesocket(probe);
	return ok;
}

[[nodiscard]] bool SocketProbeHostPort(uint16_t port, bool allowLan, int32_t* outError) noexcept {
	WSADATA data {};
	if (const int startup = WSAStartup(MAKEWORD(2, 2), &data); startup != 0) {
		*outError = startup;
		return false;
	}
	// Probe the target bind address first; when binding loopback-only, also probe INADDR_ANY
	// because native Windows allows a specific 127.0.0.1 bind (even with SO_EXCLUSIVEADDRUSE)
	// alongside an existing default-option 0.0.0.0 wildcard listener.
	bool available = TryExclusiveBind(allowLan ? INADDR_ANY : INADDR_LOOPBACK, port, outError);
	if (available && !allowLan) {
		available = TryExclusiveBind(INADDR_ANY, port, outError);
	}
	WSACleanup();
	return available;
}

std::atomic<HostPortProbeFn> g_hostPortProbeOverride {nullptr};
std::atomic<JoinPreflightFn> g_joinPreflightOverride {nullptr};

[[nodiscard]] JoinPreflightResult Settled(int error) noexcept {
	return {error == 0 ? JoinPreflightState::Connected : JoinPreflightState::Failed, error};
}

} // namespace

std::optional<uint32_t> QueryJoinAttempts(const GameSymbols& symbols) noexcept {
	const auto fn = symbols.Fn<JoinAttemptsFn>("core.fn.tcpip_join_attempts");
	if (fn == nullptr) {
		return std::nullopt;
	}
	return fn();
}

ListenerState QueryListenerState(const GameSymbols& symbols) noexcept {
	ListenerState out;
	const auto    fn = symbols.Fn<ListenerStateFn>("core.fn.tcpip_listener_state");
	if (fn == nullptr) {
		return out;
	}
	out.available = true;
	out.state     = fn(&out.port, &out.error, &out.generation);
	return out;
}

bool ProbeHostPortAvailable(uint16_t port, bool allowLan, int32_t* outError) noexcept {
	int32_t    error     = 0;
	const auto override_ = g_hostPortProbeOverride.load(std::memory_order_acquire);
	const bool available =
		override_ != nullptr ? override_(port, allowLan, &error) : SocketProbeHostPort(port, allowLan, &error);
	if (outError != nullptr) {
		*outError = error;
	}
	return available;
}

void SetHostPortProbeOverride(HostPortProbeFn probe) noexcept {
	g_hostPortProbeOverride.store(probe, std::memory_order_release);
}

void SetJoinPreflightOverride(JoinPreflightFn preflight) noexcept {
	g_joinPreflightOverride.store(preflight, std::memory_order_release);
}

JoinPreflight::JoinPreflight(JoinPreflight&& other) noexcept
	: socket_(std::exchange(other.socket_, kNoSocket)), override_(std::exchange(other.override_, nullptr)),
	  overrideIpv4_(other.overrideIpv4_), overridePort_(other.overridePort_) {}

JoinPreflight& JoinPreflight::operator=(JoinPreflight&& other) noexcept {
	if (this != &other) {
		Cancel();
		socket_       = std::exchange(other.socket_, kNoSocket);
		override_     = std::exchange(other.override_, nullptr);
		overrideIpv4_ = other.overrideIpv4_;
		overridePort_ = other.overridePort_;
	}
	return *this;
}

JoinPreflight::~JoinPreflight() {
	Cancel();
}

JoinPreflightResult JoinPreflight::Start(const char* ipv4, uint16_t port) noexcept {
	Cancel();
	if (ipv4 == nullptr || std::strlen(ipv4) >= overrideIpv4_.size()) {
		return Settled(WSAEINVAL);
	}
	if (const auto preflight = g_joinPreflightOverride.load(std::memory_order_acquire); preflight != nullptr) {
		const JoinPreflightResult result = preflight(ipv4, port);
		if (result.state == JoinPreflightState::Pending) {
			override_ = preflight;
			std::memcpy(overrideIpv4_.data(), ipv4, std::strlen(ipv4) + 1u);
			overridePort_ = port;
		}
		return result;
	}

	WSADATA data {};
	if (const int startup = WSAStartup(MAKEWORD(2, 2), &data); startup != 0) {
		return Settled(startup);
	}
	const SOCKET attempt = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (attempt == INVALID_SOCKET) {
		const int error = WSAGetLastError();
		WSACleanup();
		return Settled(error);
	}
	// A held socket owns one WSAStartup reference; Cancel releases both.
	socket_ = static_cast<uintptr_t>(attempt);

	sockaddr_in address {};
	address.sin_family = AF_INET;
	address.sin_port   = htons(port);
	u_long nonBlocking = 1;
	int    error       = 0;
	if (inet_pton(AF_INET, ipv4, &address.sin_addr) != 1) {
		error = WSAEINVAL;
	} else if (ioctlsocket(attempt, FIONBIO, &nonBlocking) != 0
	           || connect(attempt, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
		error = WSAGetLastError();
	}
	if (error == WSAEWOULDBLOCK || error == WSAEINPROGRESS) {
		return {JoinPreflightState::Pending, 0};
	}
	Cancel();
	return Settled(error);
}

JoinPreflightResult JoinPreflight::Poll() noexcept {
	if (override_ != nullptr) {
		const JoinPreflightResult result = override_(overrideIpv4_.data(), overridePort_);
		if (result.state != JoinPreflightState::Pending) {
			Cancel();
		}
		return result;
	}
	if (socket_ == kNoSocket) {
		return {};
	}

	const SOCKET attempt = static_cast<SOCKET>(socket_);
	fd_set       writable {};
	fd_set       excepted {};
	FD_SET(attempt, &writable);
	FD_SET(attempt, &excepted);
	const timeval immediate {};
	const int     ready = select(0, nullptr, &writable, &excepted, &immediate);
	if (ready == 0) {
		return {JoinPreflightState::Pending, 0};
	}

	int error  = 0;
	int length = sizeof(error);
	if (ready < 0 || getsockopt(attempt, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0) {
		error = WSAGetLastError();
	} else if (error == 0 && !FD_ISSET(attempt, &writable)) {
		error = WSAECONNREFUSED;
	}
	Cancel();
	return Settled(error);
}

void JoinPreflight::Cancel() noexcept {
	override_ = nullptr;
	if (socket_ != kNoSocket) {
		closesocket(static_cast<SOCKET>(std::exchange(socket_, kNoSocket)));
		WSACleanup();
	}
}

bool JoinPreflight::Active() const noexcept {
	return socket_ != kNoSocket || override_ != nullptr;
}

void SetTcpIpHostPortOverride(const GameSymbols& symbols, uint16_t port) noexcept {
	if (auto fn = symbols.Fn<SetHostPortFn>("core.fn.set_tcpip_host_port"); fn != nullptr) {
		fn(port);
	}
}

bool QuerySelectedOfflineCharacter(const GameSymbols& symbols, SelectedOfflineCharacter& out) noexcept {
	out = {};
	const auto getSelected  = symbols.Fn<GetSelectedFn>("game.fn.frontend_get_selected");
	const auto characterAt  = symbols.Fn<CharacterAtFn>("game.fn.frontend_character_at");
	const auto validOff     = symbols.Field("game.field.frontend_selection.valid");
	const auto refOff       = symbols.Field("game.field.frontend_selection.ref");
	const auto kindOff      = symbols.Field("game.field.char_ref.kind");
	const auto nameOff      = symbols.Field("game.field.frontend_character.name");
	const auto classOff     = symbols.Field("game.field.frontend_character.class");
	const auto levelOff     = symbols.Field("game.field.frontend_character.level");
	const auto progOff      = symbols.Field("game.field.frontend_character.progress_flags");
	const auto modeOff      = symbols.Field("game.field.frontend_character.mode");
	const auto refSizeConst = symbols.Const("game.const.char_ref_size");
	const auto listKind     = symbols.Const("game.const.char_ref_kind_list");
	const auto diffMask     = symbols.Const("game.const.progress_difficulty_mask");
	const auto thrClassic   = symbols.Const("game.const.progress_difficulty_choice_classic");
	const auto thrOther     = symbols.Const("game.const.progress_difficulty_choice_other");
	const auto classicMode  = symbols.Const("game.const.frontend_mode_classic");

	if (getSelected == nullptr || characterAt == nullptr || !validOff || !refOff || !kindOff || !nameOff || !classOff
	    || !levelOff || !progOff || !modeOff || !refSizeConst || !listKind || !diffMask || !thrClassic || !thrOther
	    || !classicMode) {
		return false;
	}

	const size_t refSize = static_cast<size_t>(*refSizeConst);
	if (refSize == 0 || refSize > kSelectedCharRefMax) {
		return false;
	}

	std::array<uint8_t, 128> selection {};
	if (*validOff + sizeof(bool) > selection.size() || *refOff + refSize > selection.size()) {
		return false;
	}

	getSelected(selection.data());
	if (!ReadField<bool>(selection.data(), *validOff)) {
		return false;
	}

	const uint8_t* refPtr = selection.data() + *refOff;
	if (ReadField<uint32_t>(refPtr, *kindOff) != static_cast<uint32_t>(*listKind)) {
		return false;
	}

	void* entry = characterAt(refPtr);
	if (entry == nullptr) {
		return false;
	}

	const uint16_t prog    = ReadField<uint16_t>(entry, *progOff);
	const uint8_t  mode    = ReadField<uint8_t>(entry, *modeOff);
	const bool     classic = mode == static_cast<uint8_t>(*classicMode);
	const uint32_t thr     = static_cast<uint32_t>(classic ? *thrClassic : *thrOther);
	const uint32_t progVal = static_cast<uint32_t>(prog) & static_cast<uint32_t>(*diffMask);

	uint8_t unlocked = kDifficultyMaskNormal;
	if (progVal >= thr) {
		unlocked |= kDifficultyMaskNightmare;
	}
	if (thr > 0u && progVal >= thr * 2u) {
		unlocked |= kDifficultyMaskHell;
	}

	out.selected       = true;
	out.classId        = ReadField<uint8_t>(entry, *classOff);
	out.level          = ReadField<uint8_t>(entry, *levelOff);
	out.difficultyMask = unlocked;
	out.refSize        = static_cast<uint8_t>(refSize);
	std::memcpy(out.ref.data(), refPtr, refSize);

	const char* entryName = reinterpret_cast<const char*>(static_cast<const uint8_t*>(entry) + *nameOff);
	std::strncpy(out.name.data(), entryName, out.name.size() - 1u);
	out.name.back() = '\0';
	return true;
}

bool LaunchTcpIpHost(const GameSymbols& symbols, const SelectedOfflineCharacter& character, uint32_t difficulty,
                     uint16_t port, const char** outMissingSymbol) noexcept {
	SetMissing(outMissingSymbol, nullptr);
	if (!character.selected || character.refSize == 0 || character.refSize > character.ref.size()) {
		return false;
	}
	if (port < kMinPort || difficulty > kDifficultyHell) {
		return false;
	}
	if ((character.difficultyMask & static_cast<uint8_t>(1u << difficulty)) == 0u) {
		return false;
	}

	constexpr const char* kSymGetLaunchParams = "game.fn.get_launch_parameters";
	constexpr const char* kSymLaunchGameType  = "game.var.launch_game_type";
	constexpr const char* kSymGameMode        = "game.field.launch_params.game_mode";
	constexpr const char* kSymPort            = "game.field.launch_params.port";
	constexpr const char* kSymGameFlags       = "game.field.launch_params.game_flags";

	const auto getLaunchParams = symbols.Fn<GetLaunchParamsFn>(kSymGetLaunchParams);
	if (getLaunchParams == nullptr) {
		SetMissing(outMissingSymbol, kSymGetLaunchParams);
		return false;
	}
	auto* launchGameType = static_cast<uint32_t*>(symbols.Var(kSymLaunchGameType));
	if (launchGameType == nullptr) {
		SetMissing(outMissingSymbol, kSymLaunchGameType);
		return false;
	}
	const auto gameModeOff = symbols.Field(kSymGameMode);
	if (!gameModeOff) {
		SetMissing(outMissingSymbol, kSymGameMode);
		return false;
	}
	const auto portOff = symbols.Field(kSymPort);
	if (!portOff) {
		SetMissing(outMissingSymbol, kSymPort);
		return false;
	}
	const auto flagsOff = symbols.Field(kSymGameFlags);
	if (!flagsOff) {
		SetMissing(outMissingSymbol, kSymGameFlags);
		return false;
	}
	const auto launchFn = ResolveLaunchCharacterFn(symbols);
	if (launchFn == nullptr) {
		SetMissing(outMissingSymbol, "frontend_launch_character");
		return false;
	}

	void* lp = getLaunchParams();
	if (lp == nullptr) {
		return false;
	}

	*launchGameType = kLaunchGameTypeTcpIp;
	WriteField<uint32_t>(lp, *gameModeOff, kLaunchModeTcpIpHost);
	WriteField<uint16_t>(lp, *portOff, port);
	WriteField<uint32_t>(lp, *flagsOff, 0u);
	SetTcpIpHostPortOverride(symbols, port);

	std::array<uint8_t, kSelectedCharRefMax> refCopy = character.ref;
	launchFn(difficulty, refCopy.data());
	return true;
}

bool LaunchTcpIpJoin(const GameSymbols& symbols, const SelectedOfflineCharacter& character, const char* ipv4Address,
                     uint16_t port, const char** outMissingSymbol) noexcept {
	SetMissing(outMissingSymbol, nullptr);
	if (!character.selected || character.refSize == 0 || character.refSize > character.ref.size()) {
		return false;
	}
	if (ipv4Address == nullptr || ipv4Address[0] == '\0' || port == 0u) {
		return false;
	}
	const size_t ipLen = std::strlen(ipv4Address);
	if (ipLen >= kLaunchIpBufferSize) {
		return false;
	}

	constexpr const char* kSymGetLaunchParams = "game.fn.get_launch_parameters";
	constexpr const char* kSymLaunchGameType  = "game.var.launch_game_type";
	constexpr const char* kSymIpAddress       = "game.field.launch_params.ip_address";
	constexpr const char* kSymGameMode        = "game.field.launch_params.game_mode";
	constexpr const char* kSymPort            = "game.field.launch_params.port";

	const auto getLaunchParams = symbols.Fn<GetLaunchParamsFn>(kSymGetLaunchParams);
	if (getLaunchParams == nullptr) {
		SetMissing(outMissingSymbol, kSymGetLaunchParams);
		return false;
	}
	auto* launchGameType = static_cast<uint32_t*>(symbols.Var(kSymLaunchGameType));
	if (launchGameType == nullptr) {
		SetMissing(outMissingSymbol, kSymLaunchGameType);
		return false;
	}
	const auto ipOff = symbols.Field(kSymIpAddress);
	if (!ipOff) {
		SetMissing(outMissingSymbol, kSymIpAddress);
		return false;
	}
	const auto gameModeOff = symbols.Field(kSymGameMode);
	if (!gameModeOff) {
		SetMissing(outMissingSymbol, kSymGameMode);
		return false;
	}
	const auto portOff = symbols.Field(kSymPort);
	if (!portOff) {
		SetMissing(outMissingSymbol, kSymPort);
		return false;
	}
	const auto launchFn = ResolveLaunchCharacterFn(symbols);
	if (launchFn == nullptr) {
		SetMissing(outMissingSymbol, "frontend_launch_character");
		return false;
	}

	void* lp = getLaunchParams();
	if (lp == nullptr) {
		return false;
	}

	SetTcpIpHostPortOverride(symbols, 0u);
	*launchGameType = kLaunchGameTypeTcpIp;
	auto* ipDest    = static_cast<uint8_t*>(lp) + *ipOff;
	std::memset(ipDest, 0, kLaunchIpBufferSize);
	std::memcpy(ipDest, ipv4Address, ipLen);
	WriteField<uint32_t>(lp, *gameModeOff, kLaunchModeTcpIpClient);
	WriteField<uint16_t>(lp, *portOff, port);

	std::array<uint8_t, kSelectedCharRefMax> refCopy = character.ref;
	launchFn(kDifficultyNormal, refCopy.data());
	return true;
}

bool QueryTcpIpClientSessionStatus(const GameSymbols& symbols, int32_t& outStatus) noexcept {
	outStatus     = kClientSessionFailed;
	const auto fn = symbols.Fn<SessionStatusFn>("game.fn.net_client_session_status");
	if (fn == nullptr) {
		return false;
	}
	outStatus = fn();
	return true;
}

bool DisconnectTcpIpClientSession(const GameSymbols& symbols) noexcept {
	const auto fn = symbols.Fn<SessionDisconnectFn>("game.fn.net_client_session_disconnect");
	if (fn == nullptr) {
		return false;
	}
	fn();
	return true;
}

void ResetLaunchStateToSinglePlayer(const GameSymbols& symbols) noexcept {
	SetTcpIpHostPortOverride(symbols, 0u);
	if (auto* launchGameType = static_cast<uint32_t*>(symbols.Var("game.var.launch_game_type"));
	    launchGameType != nullptr) {
		*launchGameType = kLaunchGameTypeSinglePlayer;
	}
	const auto getLaunchParams = symbols.Fn<GetLaunchParamsFn>("game.fn.get_launch_parameters");
	const auto gameModeOff     = symbols.Field("game.field.launch_params.game_mode");
	const auto portOff         = symbols.Field("game.field.launch_params.port");
	if (getLaunchParams != nullptr) {
		if (void* lp = getLaunchParams(); lp != nullptr) {
			if (gameModeOff) {
				WriteField<uint32_t>(lp, *gameModeOff, kLaunchModeSinglePlayer);
			}
			if (portOff) {
				WriteField<uint16_t>(lp, *portOff, kDefaultPort);
			}
		}
	}
}

} // namespace openloader::core::tcpip
