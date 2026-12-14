#pragma once

#include <openloader/gamedata/custom_tables.h>
#include <openloader/gamedata/data_tables.h>
#include <openloader/gamedata/game.h>

#include <memory>
#include <string>

namespace openloader::internal {
class ThreadQueues;
}

namespace openloader::runtime {
class LifecycleServiceProvider;
class ResourceServiceProvider;
}

namespace openloader::core {

struct GameSymbols;

// The game adapters of the data family; each borrows its arguments for its whole life.
std::unique_ptr<gamedata::GameRuntime> CreateGameRuntime(const internal::ThreadQueues& threads,
                                                         const runtime::LifecycleServiceProvider& lifecycle,
                                                         const GameSymbols* symbols);
std::unique_ptr<gamedata::CustomTableGame> CreateCustomTableGame(runtime::ResourceServiceProvider& resource);
// Null unless the table getter and every lookup key are bound, `missing` then names the first that is not; `unbacked` lists the tables without a slot or row size.
std::unique_ptr<gamedata::DataTableGame> CreateDataTableGame(const GameSymbols* symbols, std::string& missing,
                                                             std::string& unbacked);

}
