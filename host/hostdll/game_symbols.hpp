// PRIVATE. Read-only by-name view of the PV-BIND table for the core (resolveGameSymbol) and for host hooks.
#pragma once

#include "olp/bindings.h"
#include "openloader/host/attach.h"

#include <cstddef>
#include <cstdint>

namespace olp::host {

// Indexes `table` for lookups; image-relative entries resolve against `base`. The table must outlive the index.
void bindGameSymbols(const olp_bindings_t* table, uintptr_t base);
void unbindGameSymbols() noexcept;

// Serves the compat.fn.* and core.fn.{set_tcpip_host_port,tcpip_listener_state,tcpip_join_attempts} names from the compat DLL's exports, callable once olp_set_bindings ran; returns a missing export or null.
const char* bindCompatSymbols(void* compatModule) noexcept;

// Held bit 0x8000 as D2RCore tests it; stash and the host input family mask it, noname tests non-zero.
uint32_t asyncKeyState(uint32_t vk) noexcept;
void refreshModSettings() noexcept;
const char* activeSaveDirectory() noexcept;

// compat.* and core.fn.*tcpip* names are compat exports, core.fn.{get_async_key_state,refresh_mod_settings,active_save_directory} are host-backed; table symbols are FN/VAR from RVAs and FIELD/CONST from values.
bool lookupGameSymbol(const char* name, ol_cr_binding_kind_t kind, uint64_t& out) noexcept;

// ol_host_services::resolveGameSymbol: OL_SYM_OK, OL_SYM_NOT_FOUND or OL_SYM_BAD_ARGS; never throws.
int32_t OL_CALL resolveGameSymbol(const char* name, uint32_t kind, uint64_t* outValue, void* userData) noexcept;

void* OL_CALL currentServerGame() noexcept;
void setCurrentServerGame(void* game) noexcept;
void clearCurrentServerGame(void* game) noexcept;

}  // namespace olp::host
