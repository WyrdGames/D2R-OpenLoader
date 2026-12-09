/* SPDX-License-Identifier: MIT
 * Fakegame automap and world view sites: the host half's test controls.
 *
 * automap_site.cpp builds an ol_world_view_backend over the fakegame's
 * routines when the SDK headers are on the include path. The contract
 * suites (tests/contract/world_view, tests/contract/automap) drive the host
 * through these controls: they play the host's decision points, flip the
 * automap and the terror zones, and inspect what the host was sent.
 */
#pragma once

#include <openloader/host/backend/world_view.h>

#include <cstdint>
#include <string>
#include <vector>

namespace fg_automap {

// The fakegame's camera and viewport.
inline constexpr int32_t kViewWidth = 800;
inline constexpr int32_t kViewHeight = 600;
inline constexpr int32_t kCameraX = 100;
inline constexpr int32_t kCameraY = 200;
inline constexpr uint32_t kMapSeed = 0x5EED1234u;
inline constexpr uint32_t kLevelTypeCount = 37u;   // rows of the fakegame's level type table
inline constexpr uint32_t kHostMarkerCapacity = 8u;
inline constexpr uint32_t kHostPluginLayers = 4u;
inline constexpr uint32_t kHostBuiltinLayers = 2u;

struct HostMarker {
    uint64_t id = 0;
    ol_world_view_be_marker desc{};
    std::string label;
    bool hasLabel = false;
    uint32_t updates = 0;
};

struct HostLayer {
    uint64_t id = 0;
    uint32_t flags = 0;
    std::string name;
    std::string label;
    bool hasLabel = false;
    int32_t visible = 1;
};

struct HostState {
    // bindCore
    const ol_world_view_core_hooks* hooks = nullptr;
    void* coreContext = nullptr;
    uint32_t bindCalls = 0;
    int32_t failBindCore = 0;           // returned by bindCore when non-zero
    // setActiveHooks
    uint32_t activeMask = 0;
    uint32_t activeHooksCalls = 0;
    // setShowItems
    uint32_t vote = OL_SHOW_ITEMS_VOTE_NONE;
    int32_t showHidden = 0;
    uint32_t showItemsCalls = 0;
    int32_t userShowItems = 0;          // the user's own toggle
    // automap (the game's automap, open state and terror zones are game state)
    std::vector<HostMarker> markers;
    std::vector<HostLayer> layers;
    uint64_t nextHostId = 0x1000;
    int32_t failAddMarker = 0;          // returned by addMarker when non-zero
    std::vector<uint64_t> removedMarkers;
    uint32_t revealCalls = 0;
    // the userData the core passed most recently
    void* lastUserData = nullptr;
    // a hook the host runs inside a backend call (re-entrancy tests)
    void (*onBackendCall)(const char* slot) = nullptr;
};

// Reset the game and host state to the defaults above.
void reset();
HostState& state();
// The backend (structSize = OL_WORLD_VIEW_BACKEND_V1_SIZE, every slot set).
const ol_world_view_backend* backend();

// ---- The host's decision points ------------------------------------------
// Each calls the bound core hook (when the active mask has the point) and
// returns what the core decided; text and lines are the host sink's text.
uint32_t drawUnitName(ol_unit_ref unit, ol_color* ioColor, std::string* lines);
uint32_t drawGroundLabel(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel, std::string* text);
void drawAutomapHeader(uint32_t areaId, std::string* lines);
uint32_t drawTerrorLabel(uint32_t areaId, std::string* label);
// A host sink holding `text`, for tests that call the core hooks directly.
struct HostSink {
    explicit HostSink(std::string initial = {});
    ol_uix_text_sink sink{};
    std::string text;
};

// ---- Host-side changes -----------------------------------------------------
void setAutomap(uint32_t open, uint32_t mode, uint32_t zoomPercent); // fires automapChanged
void setTerrorZones(const std::vector<uint32_t>& zones);           // fires terrorZonesChanged
void userToggleShowItems();                                         // fires showItemsChanged when it changes
void setCursor(int32_t screenX, int32_t screenY, uint32_t overUi);

// The game's own unit positions (for tests): false when there is no such unit.
bool unitPosition(ol_unit_ref unit, int32_t* x, int32_t* y);
// Areas the game's automap has revealed, in reveal order.
std::vector<uint32_t> revealedAreas();

} // namespace fg_automap
