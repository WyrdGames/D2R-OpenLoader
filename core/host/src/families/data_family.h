#pragma once

#include <openloader/gamedata/custom_tables.h>
#include <openloader/gamedata/game.h>

#include <memory>

namespace openloader::internal {
class ThreadQueues;
}

namespace openloader::runtime {
class LifecycleServiceProvider;
class ResourceServiceProvider;
}

namespace openloader::core {

// The game adapters of the data family; each borrows its arguments for its whole life.
std::unique_ptr<gamedata::GameRuntime> CreateGameRuntime(const internal::ThreadQueues& threads,
                                                         const runtime::LifecycleServiceProvider& lifecycle);
std::unique_ptr<gamedata::CustomTableGame> CreateCustomTableGame(runtime::ResourceServiceProvider& resource);

}
