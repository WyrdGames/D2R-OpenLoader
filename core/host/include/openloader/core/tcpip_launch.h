#pragma once

#include <openloader/core/game_symbols.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace openloader::core::tcpip {

constexpr uint16_t kDefaultPort                = 4000u;
constexpr uint16_t kMinPort                    = 1024u;
constexpr uint16_t kMaxPort                    = 65535u;
constexpr uint32_t kLaunchGameTypeSinglePlayer = 0u;
constexpr uint32_t kLaunchGameTypeTcpIp        = 2u;
constexpr uint32_t kLaunchModeSinglePlayer     = 0u;
constexpr uint32_t kLaunchModeTcpIpHost        = 7u;
constexpr uint32_t kLaunchModeTcpIpClient      = 8u;
constexpr uint32_t kDifficultyNormal           = 0u;
constexpr uint32_t kDifficultyNightmare        = 1u;
constexpr uint32_t kDifficultyHell             = 2u;
constexpr uint8_t  kDifficultyMaskNormal       = 0x1u;
constexpr uint8_t  kDifficultyMaskNightmare    = 0x2u;
constexpr uint8_t  kDifficultyMaskHell         = 0x4u;
constexpr int32_t  kClientSessionFailed        = 0;
constexpr int32_t  kClientSessionPending       = 1;
constexpr int32_t  kClientSessionConnected     = 2;
constexpr int32_t  kListenerIdle               = 0;
constexpr int32_t  kListenerReady              = 1;
constexpr int32_t  kListenerFailed             = 2;
constexpr size_t   kLaunchIpBufferSize         = 24u;
constexpr size_t   kSelectedCharNameMax        = 64u;
constexpr size_t   kSelectedCharRefMax         = 64u;

struct SelectedOfflineCharacter {
	bool                                     selected       = false;
	uint8_t                                  classId        = 0;
	uint8_t                                  level          = 0;
	uint8_t                                  difficultyMask = kDifficultyMaskNormal;
	uint8_t                                  refSize        = 0;
	std::array<uint8_t, kSelectedCharRefMax> ref {};
	std::array<char, kSelectedCharNameMax>   name {};
};

struct ListenerState {
	bool     available  = false;
	int32_t  state      = kListenerIdle;
	uint16_t port       = 0;
	int32_t  error      = 0;
	uint32_t generation = 0;
};

using HostPortProbeFn = bool (*)(uint16_t port, bool allowLan, int32_t* outError) noexcept;

// Calls of the join ordinal so far; empty when unbound.
[[nodiscard]] std::optional<uint32_t> QueryJoinAttempts(const GameSymbols& symbols) noexcept;

[[nodiscard]] ListenerState QueryListenerState(const GameSymbols& symbols) noexcept;

// Binds and closes a TCP socket on the listener's address; false leaves the socket error in outError.
[[nodiscard]] bool ProbeHostPortAvailable(uint16_t port, bool allowLan, int32_t* outError) noexcept;

// Test seam: replaces the socket probe; null restores it.
void SetHostPortProbeOverride(HostPortProbeFn probe) noexcept;

enum class JoinPreflightState : int32_t { Idle = 0, Pending = 1, Connected = 2, Failed = 3 };

struct JoinPreflightResult {
	JoinPreflightState state = JoinPreflightState::Idle;
	int32_t            error = 0;
};

using JoinPreflightFn = JoinPreflightResult (*)(const char* ipv4, uint16_t port) noexcept;

// Test seam: replaces the socket attempt on Start and each Poll; null restores it.
void SetJoinPreflightOverride(JoinPreflightFn preflight) noexcept;

// Non-blocking TCP reachability check, so the join UI stays up until the host answers.
class JoinPreflight {
public:
	JoinPreflight() noexcept = default;
	JoinPreflight(JoinPreflight&& other) noexcept;
	JoinPreflight& operator=(JoinPreflight&& other) noexcept;
	~JoinPreflight();

	[[nodiscard]] JoinPreflightResult Start(const char* ipv4, uint16_t port) noexcept;
	[[nodiscard]] JoinPreflightResult Poll() noexcept;
	void                              Cancel() noexcept;
	[[nodiscard]] bool                Active() const noexcept;

private:
	static constexpr uintptr_t kNoSocket = ~uintptr_t {0};

	uintptr_t                             socket_   = kNoSocket;
	JoinPreflightFn                       override_ = nullptr;
	std::array<char, kLaunchIpBufferSize> overrideIpv4_ {};
	uint16_t                              overridePort_ = 0;
};

void SetTcpIpHostPortOverride(const GameSymbols& symbols, uint16_t port) noexcept;

[[nodiscard]] bool QuerySelectedOfflineCharacter(const GameSymbols& symbols,
                                                 SelectedOfflineCharacter& out) noexcept;

[[nodiscard]] bool LaunchTcpIpHost(const GameSymbols& symbols, const SelectedOfflineCharacter& character,
                                   uint32_t difficulty, uint16_t port,
                                   const char** outMissingSymbol = nullptr) noexcept;

[[nodiscard]] bool LaunchTcpIpJoin(const GameSymbols& symbols, const SelectedOfflineCharacter& character,
                                   const char* ipv4Address, uint16_t port,
                                   const char** outMissingSymbol = nullptr) noexcept;

[[nodiscard]] bool QueryTcpIpClientSessionStatus(const GameSymbols& symbols, int32_t& outStatus) noexcept;

bool DisconnectTcpIpClientSession(const GameSymbols& symbols) noexcept;

void ResetLaunchStateToSinglePlayer(const GameSymbols& symbols) noexcept;

} // namespace openloader::core::tcpip
