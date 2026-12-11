#pragma once

#include <openloader/frontend/network.h>

#include <cstdint>
#include <memory>

namespace openloader::internal {
class ThreadQueues;
}

namespace openloader::core {

class Core;
struct GameSymbols;

// NetworkGame over name-bound game symbols; null when a required symbol is unbound, with missing naming the first one.
std::unique_ptr<frontend::NetworkGame> CreateNetworkGame(Core& core, const internal::ThreadQueues& threads,
                                                         const GameSymbols& symbols, uint8_t& packetId, const char*& missing);

}
