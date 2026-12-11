#pragma once

#include <openloader/gamedata/game.h>
#include <openloader/gamedata/items.h>

#include <memory>
#include <string>

namespace openloader::core {

struct GameSymbols;

// Returns null when any required game or compat symbol does not resolve, setting missing to the first one.
std::unique_ptr<gamedata::ItemGame> CreateItemGame(const GameSymbols& symbols, gamedata::GameUnits& units, std::string& missing);

}
