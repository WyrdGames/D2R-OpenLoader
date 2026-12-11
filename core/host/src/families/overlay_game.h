#pragma once

#include <openloader/frontend/overlay.h>

#include <memory>

namespace openloader::core {

struct GameSymbols;

// OverlayGame over the game's Dear ImGui; null when a symbol is unbound, with missing naming the first one.
std::unique_ptr<frontend::OverlayGame> CreateOverlayGame(const GameSymbols& symbols, const char*& missing);

}
