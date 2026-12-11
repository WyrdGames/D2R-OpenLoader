#pragma once

#include <openloader/core/game_symbols.h>

#include <array>
#include <cstddef>
#include <cstdint>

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
