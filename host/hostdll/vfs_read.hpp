// PRIVATE. ol_host_services::vfsRead over the game's own archive file functions, which see CASC and loose or packed mod files.
#pragma once

#include "openloader/host/attach.h"

namespace olp::host {

// Resolves game.fn.file_open/size/read/close from the bound game symbols; returns the first one missing, or null.
const char* bindVfs() noexcept;
void unbindVfs() noexcept;

// The game mounts its archives during startup, so reads are OL_ERR_UNAVAILABLE until it drives its first event.
void vfsGameRunning() noexcept;

// The service for ol_host_services, or null while the file functions are unbound.
ol_vfs_read_fn vfsReadService() noexcept;

}  // namespace olp::host
