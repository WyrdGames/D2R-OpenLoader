/* SPDX-License-Identifier: LGPL-3.0-or-later
 * X6 contract validator.
 *
 * Checks that every gameplay area header compiles and that the struct layouts
 * and service IDs are consistent with the X6 contract (gameplay-v1.md). */

#include <openloader/gameplay.h>
#include <openloader/gameplay/stats.h>
#include <openloader/gameplay/combat.h>
#include <openloader/gameplay/registries.h>
#include <openloader/gameplay/items.h>
#include <openloader/gameplay/stash.h>
#include <openloader/gameplay/monsters.h>
#include <openloader/gameplay/pets.h>
#include <openloader/gameplay/world.h>
#include <openloader/gameplay/host.h>
#include <openloader/gameplay/levelgen.h>
#include <openloader/gameplay/npc.h>
#include <openloader/gameplay/saves.h>

#include <cstdint>
#include <cstdio>

static_assert(OL_SERVICE_GAMEPLAY == 500u);

static_assert(OL_SERVICE_STATS == 501u);
static_assert(OL_SERVICE_COMBAT == 502u);
static_assert(OL_SERVICE_REGISTRIES == 503u);
static_assert(OL_SERVICE_ITEMS == 504u);
static_assert(OL_SERVICE_STASH == 505u);
static_assert(OL_SERVICE_MONSTERS == 506u);
static_assert(OL_SERVICE_PETS == 507u);
static_assert(OL_SERVICE_WORLD_GAMEPLAY == 508u);
static_assert(OL_SERVICE_HOST_GAMEPLAY == 509u);
static_assert(OL_SERVICE_LEVELGEN == 510u);
static_assert(OL_SERVICE_NPC == 511u);
static_assert(OL_SERVICE_SAVES == 512u);

static_assert(OL_GAMEPLAY_EV_GAME_CREATE == 1u);
static_assert(OL_GAMEPLAY_EV_GAME_DESTROY == 2u);
static_assert(OL_GAMEPLAY_EV_GAME_FRAME == 3u);
static_assert(OL_GAMEPLAY_EV_CLIENT_JOIN == 4u);
static_assert(OL_GAMEPLAY_EV_CLIENT_LEAVE == 5u);

static_assert(sizeof(ol_gameplay_event) == 24u);
static_assert(sizeof(ol_gameplay_out) == 8u);

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
static_assert(sizeof(ol_ev_game_create) == 72u);
static_assert(sizeof(ol_ev_game_destroy) == 32u);
static_assert(sizeof(ol_ev_game_frame) == 32u);
static_assert(sizeof(ol_ev_client_join) == 72u);
static_assert(sizeof(ol_ev_client_leave) == 32u);
static_assert(sizeof(ol_player_view) == 72u);
static_assert(sizeof(ol_game_info) == 56u);
static_assert(OL_GAMEPLAY_API_V1_SIZE == 80u);
#endif

int main() {
    std::printf("X6 contract validation passed.\n");
    return 0;
}
