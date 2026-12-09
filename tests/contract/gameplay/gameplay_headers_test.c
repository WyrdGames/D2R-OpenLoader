/* SPDX-License-Identifier: MIT
 * Standalone compile test for all 12 gameplay area headers + backend header.
 * Build with:
 *   cc -std=c11 -Wall -Wextra -Wshadow -Werror -pedantic \
 *      -I sdk/include gameplay_headers_test.c -o /dev/null
 *   c++ -std=c++20 -Wall -Wextra -Wshadow -Werror -pedantic \
 *      -I sdk/include gameplay_headers_test.c -o /dev/null
 */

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
#include <openloader/host/backend/gameplay.h>

#include <stddef.h>
#include <stdint.h>

/* ---- Service ID uniqueness ----------------------------------------------- */

OL_STATIC_ASSERT(OL_SERVICE_STATS       == 501u, "svc stats");
OL_STATIC_ASSERT(OL_SERVICE_COMBAT      == 502u, "svc combat");
OL_STATIC_ASSERT(OL_SERVICE_REGISTRIES  == 503u, "svc registries");
OL_STATIC_ASSERT(OL_SERVICE_ITEMS       == 504u, "svc items");
OL_STATIC_ASSERT(OL_SERVICE_STASH       == 505u, "svc stash");
OL_STATIC_ASSERT(OL_SERVICE_MONSTERS    == 506u, "svc monsters");
OL_STATIC_ASSERT(OL_SERVICE_PETS        == 507u, "svc pets");
OL_STATIC_ASSERT(OL_SERVICE_WORLD_GAMEPLAY == 508u, "svc world");
OL_STATIC_ASSERT(OL_SERVICE_HOST_GAMEPLAY  == 509u, "svc host");
OL_STATIC_ASSERT(OL_SERVICE_LEVELGEN    == 510u, "svc levelgen");
OL_STATIC_ASSERT(OL_SERVICE_NPC         == 511u, "svc npc");
OL_STATIC_ASSERT(OL_SERVICE_SAVES       == 512u, "svc saves");

/* ---- d2rgs byte-exact parity checks (64-bit) ----------------------------- */

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu

/* damage (d2rgs_ev_damage = 80, d2rgs_damage_out = 40) */
OL_STATIC_ASSERT(sizeof(ol_ev_damage) == 80u, "parity: ev_damage");
OL_STATIC_ASSERT(offsetof(ol_ev_damage, amount) == 48u, "parity: ev_damage.amount");
OL_STATIC_ASSERT(sizeof(ol_damage_out) == 40u, "parity: damage_out");

/* skill_cast (d2rgs_ev_skill_cast = 56, d2rgs_skill_cast_out = 8) */
OL_STATIC_ASSERT(sizeof(ol_ev_skill_cast) == 56u, "parity: ev_skill_cast");
OL_STATIC_ASSERT(sizeof(ol_skill_cast_out) == 8u, "parity: skill_cast_out");

/* item_roll (d2rgs_ev_item_roll = 64, d2rgs_item_roll_out = 16) */
OL_STATIC_ASSERT(sizeof(ol_ev_item_roll) == 64u, "parity: ev_item_roll");
OL_STATIC_ASSERT(sizeof(ol_item_roll_out) == 16u, "parity: item_roll_out");

/* item_view (d2rgs_item_view = 48) */
OL_STATIC_ASSERT(sizeof(ol_item_view) == 48u, "parity: item_view");

/* spawn_item (d2rgs_spawn_item = 24) */
OL_STATIC_ASSERT(sizeof(ol_spawn_item) == 24u, "parity: spawn_item");

/* monster_spawn (d2rgs_ev_monster_spawn = 64) */
OL_STATIC_ASSERT(sizeof(ol_ev_monster_spawn) == 64u, "parity: ev_monster_spawn");
OL_STATIC_ASSERT(offsetof(ol_ev_monster_spawn, classId) == 32u, "parity: ev_monster_spawn.classId");

/* monster_kill (d2rgs_ev_monster_kill = 64) */
OL_STATIC_ASSERT(sizeof(ol_ev_monster_kill) == 64u, "parity: ev_monster_kill");

/* unit_view (d2rgs_unit_view = 64) */
OL_STATIC_ASSERT(sizeof(ol_unit_view) == 64u, "parity: unit_view");

/* spawn_monster (d2rgs_spawn_monster = 24) */
OL_STATIC_ASSERT(sizeof(ol_spawn_monster) == 24u, "parity: spawn_monster");

/* chat (d2rgs_ev_chat = 296, d2rgs_chat_out = 272) */
OL_STATIC_ASSERT(sizeof(ol_ev_chat) == 296u, "parity: ev_chat");
OL_STATIC_ASSERT(offsetof(ol_ev_chat, text) == 40u, "parity: ev_chat.text");
OL_STATIC_ASSERT(sizeof(ol_chat_out) == 272u, "parity: chat_out");
OL_STATIC_ASSERT(offsetof(ol_chat_out, text) == 16u, "parity: chat_out.text");

/* quest_step (d2rgs_ev_quest_step = 48) */
OL_STATIC_ASSERT(sizeof(ol_ev_quest_step) == 48u, "parity: ev_quest_step");

/* npc_interact (d2rgs_ev_npc_interact = 48, d2rgs_npc_interact_out = 8) */
OL_STATIC_ASSERT(sizeof(ol_ev_npc_interact) == 48u, "parity: ev_npc_interact");
OL_STATIC_ASSERT(sizeof(ol_npc_interact_out) == 8u, "parity: npc_interact_out");

/* vendor_stock (d2rgs_ev_vendor_stock = 56, d2rgs_vendor_stock_out = 16) */
OL_STATIC_ASSERT(sizeof(ol_ev_vendor_stock) == 56u, "parity: ev_vendor_stock");
OL_STATIC_ASSERT(sizeof(ol_vendor_stock_out) == 16u, "parity: vendor_stock_out");

/* player_view parity (already in core gameplay.h, re-checked here) */
OL_STATIC_ASSERT(sizeof(ol_player_view) == 72u, "parity: player_view");
OL_STATIC_ASSERT(offsetof(ol_player_view, name) == 40u, "parity: player_view.name");

/* backend */
OL_STATIC_ASSERT(OL_GAMEPLAY_BACKEND_V1_SIZE == 128u, "parity: gameplay_backend");

#endif /* 64-bit */

/* ---- Include-once guard check -------------------------------------------- */

/* Re-including each header must be harmless. */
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
#include <openloader/host/backend/gameplay.h>

int main(void) { return 0; }
