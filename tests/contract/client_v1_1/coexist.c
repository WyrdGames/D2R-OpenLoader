/* SPDX-License-Identifier: MIT
 * Client v1.1 (S2A): every client v1.1 header, the umbrella, every Open API v1
 * header that may share a translation unit with client_world.h, net.h with its
 * v1.1 additions, and every Wave 1 and v1.1 host backend header, in one
 * translation unit (C11; coexist.cpp is the C++20 twin).
 *
 * The X6 area headers gameplay/{stats,world,combat,items}.h are left out: they
 * already clash with client_world.h in Wave 1 (docs/design/client-v1.1.md,
 * "Coexistence").
 */
#include <openloader/client/client.h>
#include <openloader/client/ui_ext.h>
#include <openloader/client/stash_ui.h>
#include <openloader/client/strings_ui.h>
#include <openloader/client/chat.h>
#include <openloader/client/render_audio.h>
#include <openloader/client/controller.h>
#include <openloader/client/world_view.h>
#include <openloader/api.h>
#include <openloader/hooks.h>
#include <openloader/research.h>
#include <openloader/presentation.h>
#include <openloader/client_world.h>
#include <openloader/net.h>
#include <openloader/session_policy.h>
#include <openloader/dev_session.h>
#include <openloader/gameplay.h>
#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>
#include <openloader/host/backend/boot.h>
#include <openloader/host/backend/data_items.h>
#include <openloader/host/backend/gameplay.h>
#include <openloader/host/backend/input.h>
#include <openloader/host/backend/lifecycle.h>
#include <openloader/host/backend/net.h>
#include <openloader/host/backend/replication.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/units.h>
#include <openloader/host/backend/ui_ext.h>
#include <openloader/host/backend/stash_ui.h>
#include <openloader/host/backend/strings_ui.h>
#include <openloader/host/backend/chat.h>
#include <openloader/host/backend/render_audio.h>
#include <openloader/host/backend/controller.h>
#include <openloader/host/backend/world_view.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* v1 layouts are untouched by v1.1 (the same values as the v1 asserts). */
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(OL_NET_API_V1_SIZE == 144u, "net v1 table unchanged");
OL_STATIC_ASSERT(sizeof(ol_server_policy) == 112u, "ol_server_policy unchanged");
OL_STATIC_ASSERT(sizeof(ol_policy_script) == 144u, "ol_policy_script unchanged");
OL_STATIC_ASSERT(OL_UI_API_V1_SIZE == 144u, "ui v1 table unchanged");
OL_STATIC_ASSERT(sizeof(ol_draw_context) == 48u, "ol_draw_context unchanged");
OL_STATIC_ASSERT(OL_UI_BACKEND_V1_SIZE == 56u, "ol_ui_backend unchanged");
OL_STATIC_ASSERT(OL_INPUT_BACKEND_V1_SIZE == 40u, "ol_input_backend unchanged");
OL_STATIC_ASSERT(OL_CORE_API_V1_SIZE == 280u, "core table unchanged");
OL_STATIC_ASSERT(OL_NET_API_V1_1_SIZE == OL_NET_API_V1_SIZE + 4u * sizeof(void (*)(void)), "net v1.1 adds four trailing functions");
#endif

/* Wire constants the docs pin (docs/design/lua-ui-push.md). */
OL_STATIC_ASSERT(OL_NET_TYPE_UI_UPDATE == 18u, "type 18");
OL_STATIC_ASSERT(OL_NET_UI_PUSH_HEADER_SIZE == 184u, "type 18 header");
OL_STATIC_ASSERT(OL_NET_UI_PUSH_DATA_MAX == 65333u, "type 18 data per envelope");
OL_STATIC_ASSERT(OL_NET_POLICY_EXT_HEADER_SIZE == 12u, "policy extension header");
OL_STATIC_ASSERT(OL_NET_POLICY_TLV_HEADER_SIZE == 6u, "policy record header");
OL_STATIC_ASSERT(sizeof(OL_NET_POLICY_SIG_CONTEXT) - 1u == OL_NET_POLICY_SIG_CONTEXT_SIZE, "policy context");
OL_STATIC_ASSERT(sizeof(OL_NET_UI_PUSH_SIG_CONTEXT) - 1u == 20u, "push context");
OL_STATIC_ASSERT(sizeof(OL_LUA_SCRIPT_SIG_CONTEXT) - 1u == 20u, "script context");
/* New policy bits do not reuse v1 bits. */
OL_STATIC_ASSERT((OL_POLICY_EXT_PRESENT & (OL_POLICY_PRESENT | OL_POLICY_SIGNED | OL_POLICY_VERIFIED |
                                           OL_POLICY_KEY_TRUSTED | OL_POLICY_ADMIN_UNLOCK)) == 0u, "policy flags");
OL_STATIC_ASSERT((OL_POLICY_CAP_LUA & (OL_POLICY_CAP_PLUGIN_CHANNEL | OL_POLICY_CAP_FACTS |
                                       OL_POLICY_CAP_UI_UPDATE | OL_POLICY_CAP_SCRIPT_RELOAD)) == 0u, "policy caps");
OL_STATIC_ASSERT(OL_SESSION_POLICY_V1_SIZE == 16u, "session policy v1 size");
OL_STATIC_ASSERT(sizeof(ol_session_policy) == 16u, "ol_session_policy size");
OL_STATIC_ASSERT(OL_DEV_SESSION_VERSION == OL_MAKE_VERSION(1, 0), "dev session version");
OL_STATIC_ASSERT(OL_PLUGIN_FLAG_DEV_TOOL == 0x10u, "dev tool plugin flag");
OL_STATIC_ASSERT((OL_PLUGIN_FLAG_DEV_TOOL & (OL_PLUGIN_FLAG_HOOKS | OL_PLUGIN_FLAG_RESEARCH |
                                             OL_PLUGIN_FLAG_GAMEPLAY | OL_PLUGIN_FLAG_NETWORK)) == 0u, "plugin flags");
OL_STATIC_ASSERT(OL_POLICY_CAP_DEV_TOOLS == (UINT64_C(1) << 6), "dev tools policy cap");
OL_STATIC_ASSERT((OL_POLICY_CAP_DEV_TOOLS & (OL_POLICY_CAP_PLUGIN_CHANNEL | OL_POLICY_CAP_FACTS |
                                             OL_POLICY_CAP_UI_UPDATE | OL_POLICY_CAP_SCRIPT_RELOAD |
                                             OL_POLICY_CAP_LUA | OL_POLICY_CAP_ENDPOINTS)) == 0u, "dev tools policy cap distinct");
/* Layers and widget kinds extend v1 without overlap. */
OL_STATIC_ASSERT(OL_LAYER_UNDER_UI == OL_LAYER_IMGUI + 1u, "layers extend v1");
OL_STATIC_ASSERT(OL_WIDGET_KIND_TAB_STRIP == OL_WIDGET_KIND_GRID + 1, "widget kinds extend v1");
OL_STATIC_ASSERT((OL_UIX_PANEL_BLOCK_HOVER & (OL_PANEL_FLAG_START_HIDDEN | OL_PANEL_FLAG_MODAL |
                                              OL_PANEL_FLAG_CLOSE_ON_ESC)) == 0u, "panel flags");

static const uint32_t kServices[] = {
    OL_SERVICE_CORE, OL_SERVICE_HOOKS, OL_SERVICE_UI, OL_SERVICE_OVERLAY, OL_SERVICE_INPUT,
    OL_SERVICE_LOCALIZATION, OL_SERVICE_DATA, OL_SERVICE_WORLD, OL_SERVICE_ITEM_ACTIONS, OL_SERVICE_NET,
    OL_SERVICE_GAMEPLAY, OL_SERVICE_RESEARCH, OL_SERVICE_DEV_SESSION,
    OL_SERVICE_UI_EXT, OL_SERVICE_STASH_UI, OL_SERVICE_STRINGS_UI, OL_SERVICE_CHAT, OL_SERVICE_WEBSOCKET,
    OL_SERVICE_RENDER, OL_SERVICE_AUDIO, OL_SERVICE_CONTROLLER, OL_SERVICE_WORLD_VIEW, OL_SERVICE_AUTOMAP,
};

static const uint32_t kEvents[] = {
    OL_EVENT_READY, OL_EVENT_ALL_LOADED, OL_EVENT_SHUTDOWN, OL_EVENT_CONFIG_CHANGED,
    OL_EVENT_SERVICE_PUBLISHED, OL_EVENT_SERVICE_WITHDRAWN, OL_EVENT_GAME_FRAME, OL_EVENT_SESSION_CREATE,
    OL_EVENT_SESSION_DESTROY,
    OL_EVENT_UI_FRAME, OL_EVENT_WIDGET_ACTIVATE, OL_EVENT_PANEL_VISIBLE, OL_EVENT_UI_MODE,
    OL_EVENT_LOCALE_CHANGED, OL_EVENT_VIEWPORT,
    OL_EVENT_TABLES_LOADED, OL_EVENT_UNIT_ADDED, OL_EVENT_UNIT_REMOVED, OL_EVENT_ENCOUNTER,
    OL_EVENT_AREA_CHANGED, OL_EVENT_ITEM_REQUEST, OL_EVENT_INVENTORY, OL_EVENT_SESSION, OL_EVENT_STATE,
    OL_EVENT_COOLDOWN, OL_EVENT_HIT, OL_EVENT_PLAYER_DEATH, OL_EVENT_SKILL_COST,
    OL_EVENT_JOIN_STATE, OL_EVENT_HANDSHAKE, OL_EVENT_SERVER_POLICY, OL_EVENT_WIRE_PROFILE, OL_EVENT_FACT,
    OL_EVENT_UI_PUSH,
    OL_EVENT_SETTINGS_APPLIED, OL_EVENT_LAYOUT_PATCHED, OL_EVENT_OVERLAY_VISIBILITY,
    OL_EVENT_STASH_TAB_SELECTED, OL_EVENT_STASH_PAGE_CHANGED, OL_EVENT_BELT_CHANGED,
    OL_EVENT_TOOLTIP_SHOWN, OL_EVENT_TOOLTIP_HIDDEN,
    OL_EVENT_CHAT_INPUT, OL_EVENT_WEBSOCKET,
    OL_EVENT_RENDER_PHASE, OL_EVENT_RENDER_MODE, OL_EVENT_SOUND_ENDED,
    OL_EVENT_INPUT_MODE, OL_EVENT_CONTROLLER_BUTTON, OL_EVENT_STOCK_UI_MODE, OL_EVENT_SKILL_BINDING,
    OL_EVENT_AUTOMAP_STATE, OL_EVENT_TERROR_ZONES, OL_EVENT_SHOW_ITEMS,
};

static const uint64_t kCaps[] = {
    OL_CAP_MANIFEST, OL_CAP_HOOKS, OL_CAP_IMAGE_HASH, OL_CAP_GAME_THREAD, OL_CAP_UI_THREAD, OL_CAP_POST_TASK,
    OL_CAP_HOST_VFS, OL_CAP_CONSOLE, OL_CAP_UI, OL_CAP_OVERLAY, OL_CAP_INPUT, OL_CAP_LOCALIZATION,
    OL_CAP_DATA_TABLES, OL_CAP_WORLD, OL_CAP_ITEM_ACTIONS, OL_CAP_NET_CHANNEL, OL_CAP_DIRECT_JOIN,
    OL_CAP_SERVER_POLICY, OL_CAP_GAMEPLAY, OL_CAP_RESEARCH,
    OL_CAP_UI_EXT, OL_CAP_STASH_UI, OL_CAP_STRINGS_UI, OL_CAP_CHAT, OL_CAP_WEBSOCKET, OL_CAP_RENDER,
    OL_CAP_AUDIO, OL_CAP_CONTROLLER, OL_CAP_WORLD_VIEW, OL_CAP_AUTOMAP,
};

static int all_distinct_u32(const uint32_t* values, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = i + 1; j < count; ++j) {
            if (values[i] == values[j]) {
                return 0;
            }
        }
    }
    return 1;
}

static int caps_distinct(void) {
    uint64_t seen = 0;
    for (size_t i = 0; i < sizeof(kCaps) / sizeof(kCaps[0]); ++i) {
        if ((seen & kCaps[i]) != 0u || kCaps[i] == 0u || (kCaps[i] & (kCaps[i] - 1u)) != 0u) {
            return 0;
        }
        seen |= kCaps[i];
    }
    /* Client v1.1 bits stay in api.h's reserved range 20..47. */
    return (OL_CAP_UI_EXT >> 20) == 1u && (OL_CAP_AUTOMAP >> 29) == 1u;
}

/* Client v1.1 event ids sit in the hundreds of their header's first service id. */
static int events_in_band(void) {
    return OL_EVENT_SETTINGS_APPLIED / 100u == OL_SERVICE_UI_EXT / 100u &&
           OL_EVENT_BELT_CHANGED / 100u == OL_SERVICE_STASH_UI / 100u &&
           OL_EVENT_TOOLTIP_HIDDEN / 100u == OL_SERVICE_STRINGS_UI / 100u &&
           OL_EVENT_WEBSOCKET / 100u == OL_SERVICE_CHAT / 100u &&
           OL_EVENT_SOUND_ENDED / 100u == OL_SERVICE_RENDER / 100u &&
           OL_EVENT_SKILL_BINDING / 100u == OL_SERVICE_CONTROLLER / 100u &&
           OL_EVENT_SHOW_ITEMS / 100u == OL_SERVICE_WORLD_VIEW / 100u &&
           OL_EVENT_UI_PUSH / 100u == OL_SERVICE_NET / 100u;
}

/* A v1.0 net table (structSize = V1 size) does not claim the v1.1 functions;
 * a v1.1 table does. */
static int net_growth_rule(void) {
    ol_net_api table;
    memset(&table, 0, sizeof(table));
    table.structSize = OL_NET_API_V1_SIZE;
    if (OL_STRUCT_HAS_FIELD(&table, ol_net_api, getLuaPolicy)) {
        return 0;
    }
    if (!OL_STRUCT_HAS_FIELD(&table, ol_net_api, getGroupDigest)) {
        return 0;
    }
    table.structSize = OL_NET_API_V1_1_SIZE;
    return OL_STRUCT_HAS_FIELD(&table, ol_net_api, getEndpoint) ? 1 : 0;
}

/* Every client v1.1 struct convention 1 input size fits inside its struct. */
static int v1_sizes_fit(void) {
    return OL_UIX_TEXT_SINK_V1_SIZE <= sizeof(ol_uix_text_sink) &&
           OL_UIX_LAYOUT_PATCH_DESC_V1_SIZE <= sizeof(ol_uix_layout_patch_desc) &&
           OL_UIX_SETTING_DESC_V1_SIZE <= sizeof(ol_uix_setting_desc) &&
           OL_STASH_TAB_DESC_V1_SIZE <= sizeof(ol_stash_tab_desc) &&
           OL_GRID_BINDING_DESC_V1_SIZE <= sizeof(ol_grid_binding_desc) &&
           OL_SHEET_ROWS_DESC_V1_SIZE <= sizeof(ol_sheet_rows_desc) &&
           OL_WS_CONNECT_DESC_V1_SIZE <= sizeof(ol_ws_connect_desc) &&
           OL_CHAT_COMMAND_DESC_V1_SIZE <= sizeof(ol_chat_command_desc) &&
           OL_SOUND_DESC_V1_SIZE <= sizeof(ol_sound_desc) &&
           OL_CHORD_DESC_V1_SIZE <= sizeof(ol_chord_desc) &&
           OL_AUTOMAP_MARKER_DESC_V1_SIZE <= sizeof(ol_automap_marker_desc) &&
           OL_UI_EXT_BACKEND_V1_SIZE <= sizeof(ol_ui_ext_backend) &&
           OL_STASH_UI_BACKEND_V1_SIZE <= sizeof(ol_stash_ui_backend) &&
           OL_STRINGS_UI_BACKEND_V1_SIZE <= sizeof(ol_strings_ui_backend) &&
           OL_CHAT_BACKEND_V1_SIZE <= sizeof(ol_chat_backend) &&
           OL_RENDER_AUDIO_BACKEND_V1_SIZE <= sizeof(ol_render_audio_backend) &&
           OL_CONTROLLER_BACKEND_V1_SIZE <= sizeof(ol_controller_backend) &&
           OL_WORLD_VIEW_BACKEND_V1_SIZE <= sizeof(ol_world_view_backend) &&
           OL_SESSION_POLICY_V1_SIZE <= sizeof(ol_session_policy) &&
           OL_DEV_SESSION_API_V1_SIZE <= sizeof(ol_dev_session_api);
}

int main(void) {
    int failures = 0;
    /* Names from both sides of each former collision risk are usable together. */
    ol_area_info view;
    ol_units_area_info backend;
    ol_stash_tab_info tab;
    ol_stash_ui_be_tab backendTab;
    ol_session_info sessionInfo;
    ol_session_policy sessionPolicy;
    ol_server_policy serverPolicy;
    memset(&view, 0, sizeof(view));
    memset(&backend, 0, sizeof(backend));
    memset(&tab, 0, sizeof(tab));
    memset(&backendTab, 0, sizeof(backendTab));
    memset(&sessionInfo, 0, sizeof(sessionInfo));
    memset(&sessionPolicy, 0, sizeof(sessionPolicy));
    memset(&serverPolicy, 0, sizeof(serverPolicy));
    view.structSize = (uint32_t)sizeof(view);
    backend.structSize = OL_UNITS_AREA_INFO_V1_SIZE;
    tab.structSize = (uint32_t)sizeof(tab);
    backendTab.structSize = (uint32_t)sizeof(backendTab);
    sessionInfo.structSize = (uint32_t)sizeof(sessionInfo);
    sessionInfo.mode = OL_SESSION_SINGLE_PLAYER;
    sessionPolicy.structSize = OL_SESSION_POLICY_V1_SIZE;
    sessionPolicy.sessionMode = OL_SESSION_MODE_SINGLE_PLAYER;
    sessionPolicy.allowDevTools = 1u;
    sessionPolicy.policyFlags = OL_POLICY_ALLOW_ALL_DEV;
    serverPolicy.structSize = (uint32_t)sizeof(serverPolicy);
    serverPolicy.flags = OL_POLICY_PRESENT;
    serverPolicy.capabilities = OL_POLICY_CAP_DEV_TOOLS;

    if (!all_distinct_u32(kServices, sizeof(kServices) / sizeof(kServices[0]))) {
        ++failures;
    }
    if (!all_distinct_u32(kEvents, sizeof(kEvents) / sizeof(kEvents[0]))) {
        ++failures;
    }
    if (!caps_distinct()) {
        ++failures;
    }
    if (!events_in_band()) {
        ++failures;
    }
    if (!net_growth_rule()) {
        ++failures;
    }
    if (!v1_sizes_fit()) {
        ++failures;
    }
    if (view.structSize == 0u || backend.structSize == 0u || tab.structSize == 0u || backendTab.structSize == 0u ||
        sessionInfo.mode != OL_SESSION_SINGLE_PLAYER || sessionPolicy.structSize != OL_SESSION_POLICY_V1_SIZE ||
        sessionPolicy.sessionMode != OL_SESSION_MODE_SINGLE_PLAYER ||
        sessionPolicy.policyFlags != OL_POLICY_ALLOW_ALL_DEV || serverPolicy.flags != OL_POLICY_PRESENT ||
        serverPolicy.capabilities != OL_POLICY_CAP_DEV_TOOLS) {
        ++failures;
    }
    return failures == 0 ? 0 : 1;
}
