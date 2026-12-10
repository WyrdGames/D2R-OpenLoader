// stash_state.hpp — Shared-stash tab state that world, combat and noname feed (stash-tabs.md).
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OL_CR_STASH_STATE_HPP
#define OL_CR_STASH_STATE_HPP

#include <cstdint>

namespace ol::cr::stash {

/* Remember a unit id as a shared-stash tab body. */
void note_tab_body(uint32_t unit_id);

/* Mark a render-entity handle as detached by OpenLoader; null is ignored. */
void detach_entity(void* handle);

/* Game creation (108): reset all shared-stash tab tracking — known tab bodies, the shown tab,
   detached render entities and per-panel tab indexes. The add_shared_tabs setting is kept. */
void reset_tab_tracking();

/* Write add_shared_tabs into launch_params, or into the game's own launch parameters when null. */
void apply_shared_tabs(void* launch_params);

bool is_tab_body(uint32_t unit_id);
bool is_detached(void* handle);

/* Clear all state, including detached handles and per-panel indexes (tests). */
void reset_for_tests();

} // namespace ol::cr::stash

#endif
