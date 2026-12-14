#pragma once

// One attach session of OpenLoaderCore.dll: the strings and services copied out of the host's structs,
// the component registry, the Boot lane and the callback dispatcher, and the attach / detach sequences
// of core/compose/compose.h.

#include "dispatcher.hpp"
#include "registry_impl.hpp"

#include <compose.h>
#include <openloader_boot/boot_lane.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace openloader::attach {

class Session {
public:
    Session(const ol_host_attach_info& info, const ol_host_services& services);

    [[nodiscard]] compose::ComposeContext context() noexcept { return {registry, snapshot}; }

    // The attach sequence after input validation (compose.h steps 2..7). Returns an ol_status;
    // on failure the session has rolled itself back.
    [[nodiscard]] int32_t start(ol_core_callbacks& outCallbacks) noexcept;
    // The detach sequence (compose.h detach steps 1..5).
    [[nodiscard]] int32_t stop() noexcept;

    std::string imageKey;
    std::string imageHash;
    std::string manifestPath;
    std::vector<std::pair<std::string, std::string>> manifestBufferStorage; // name, bytes
    std::vector<internal::ManifestBuffer> manifestBuffers;
    std::string configPath;
    std::string pluginDir;
    std::string gameVersion_;
    std::string gameBuild_;
    internal::AttachSnapshot snapshot;
    ol_host_services hostServices;

    SessionRegistry registry;
    std::unique_ptr<boot::BootLane> boot;
    std::unique_ptr<CallbackDispatcher> dispatcher;

private:
    void rollback() noexcept;

    size_t composed_ = 0;
    size_t linked_ = 0;
    bool pluginsLoaded_ = false;
};

// The session being composed, attached or torn down; null otherwise. Lane glue (compose / link
// functions of the Boot lane) reaches the session through it.
[[nodiscard]] Session* activeSession() noexcept;

// ol_host_attach / ol_host_detach bodies behind the exception wall.
[[nodiscard]] int32_t attachSession(const ol_host_attach_info* info, const ol_host_services* services,
                                    ol_core_callbacks* outCallbacks) noexcept;
[[nodiscard]] int32_t detachSession() noexcept;

// The ol_core_callbacks this core returns; they reach the active dispatcher.
[[nodiscard]] ol_core_callbacks coreCallbacks() noexcept;

} // namespace openloader::attach
