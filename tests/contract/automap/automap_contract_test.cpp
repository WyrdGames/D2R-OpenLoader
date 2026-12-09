/* SPDX-License-Identifier: MIT
 * Contract suite of the automap service (OL_SERVICE_AUTOMAP, 1601): LG-04
 * reveal, markers and header providers, LG-05 data-sized limits, LG-06
 * plugin layers and explored-memory adoption, LG-07 terror zones and label
 * providers, UI-16 the data-sized waypoint panel; structSize handling,
 * graceful degradation and replay, re-entrant plugin and host callbacks,
 * thread tags and plugin unload. Driven through the fakegame's
 * ol_world_view_backend (tests/fakegame/sites/automap).
 *
 * CHECK is always active; the suite runs the same under -O2 -DNDEBUG.
 */
#include "contract_support.h"

#include <openloader/automap/automap_service.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using openloader::automap::AutomapService;
using openloader::world_view::HookKind;
using openloader::world_view::WorldViewService;
using contract::kPluginA;
using contract::kPluginB;
using contract::kPluginC;

namespace {

struct Fixture {
    contract::Recorder rec;
    WorldViewService view;
    AutomapService map{view};
    const ol_automap_api* api = nullptr;
    const ol_world_view_api* wv = nullptr;

    explicit Fixture(bool bind = true) {
        fg_automap::reset();
        view.SetEventSink(contract::Recorder::Event, &rec);
        view.SetLogSink(contract::Recorder::Log, &rec);
        api = map.Table();
        wv = view.Table();
        if (bind) CHECK(view.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
    }
    // The plugin is unloaded: the core tells both services.
    void unload(ol_plugin p) {
        view.OnPluginUnload(p);
        map.OnPluginUnload(p);
    }
};

ol_automap_marker_desc dot(int32_t x, int32_t y) {
    ol_automap_marker_desc d{};
    d.structSize = sizeof(d);
    d.shape = OL_MARKER_DOT;
    d.areaId = 10;
    d.world = ol_view_point{x, y};
    d.color = 0xFFFF0000u;
    d.size = 3;
    return d;
}

const fg_automap::HostMarker* hostMarker(uint64_t id) {
    for (const auto& m : fg_automap::state().markers) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

const fg_automap::HostLayer* hostLayer(uint64_t id) {
    for (const auto& l : fg_automap::state().layers) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

static_assert(OL_AUTOMAP_API_V1_SIZE == 112u);
static_assert(OL_AUTOMAP_MARKER_DESC_V1_SIZE == 80u && OL_AUTOMAP_LAYER_DESC_V1_SIZE == 24u);
static_assert(sizeof(ol_automap_state) == 40u && sizeof(ol_automap_limits) == 24u);
static_assert(sizeof(ol_waypoint_entry) == 24u && sizeof(ol_world_view_be_marker) == 80u);

void test_table_layout() {
    Fixture f(false);
    CHECK(f.api->structSize == OL_AUTOMAP_API_V1_SIZE);
    CHECK(f.api->version == OL_AUTOMAP_VERSION && f.api->version == OL_CLIENT_API_VERSION);
    CHECK(OL_STRUCT_HAS_FIELD(f.api, ol_automap_api, removeHook));
    CHECK(f.api->getState && f.api->getLimits && f.api->revealArea && f.api->addMarker && f.api->updateMarker &&
          f.api->removeMarker && f.api->addHeaderProvider && f.api->registerLayer && f.api->setLayerVisible &&
          f.api->enumTerrorZones && f.api->addTerrorLabelProvider && f.api->enumWaypoints && f.api->removeHook);
}

uint32_t OL_CALL headerArea(uint32_t areaId, const ol_uix_text_sink* lines, void*) OL_NOEXCEPT {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "Area %u", areaId);
    lines->append(lines->context, buf, OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}

void test_unbound_degrades() {
    ol_automap_api copy{};
    {
        Fixture f(false);
        const auto* api = f.api;
        ol_automap_state s{};
        s.structSize = sizeof(s);
        CHECK(api->getState(kPluginA, &s) == OL_ERR_UNAVAILABLE);
        ol_automap_limits l{};
        l.structSize = sizeof(l);
        CHECK(api->getLimits(kPluginA, &l) == OL_ERR_UNAVAILABLE);
        CHECK(api->revealArea(kPluginA, 10) == OL_ERR_UNAVAILABLE);
        uint32_t count = 0;
        CHECK(api->enumTerrorZones(kPluginA, nullptr, 0, &count) == OL_ERR_UNAVAILABLE);
        CHECK(api->enumWaypoints(kPluginA, nullptr, 0, &count) == OL_ERR_UNAVAILABLE);

        // Records are kept with no host id yet.
        ol_automap_layer_desc ld{};
        ld.structSize = sizeof(ld);
        ld.flags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY;
        ld.name = "plugA.explored";
        ld.label = "Explored";
        ol_automap_layer layer{};
        CHECK(api->registerLayer(kPluginA, &ld, &layer) == OL_OK);
        ol_automap_marker_desc d = dot(120, 190);
        std::string label = "Cow King";
        d.label = label.c_str();
        d.layer = layer;
        ol_automap_marker marker{};
        CHECK(api->addMarker(kPluginA, &d, &marker) == OL_OK);
        label.assign("overwritten"); // the core copied the label
        CHECK(api->setLayerVisible(kPluginA, layer, 0) == OL_OK);
        ol_view_hook header{};
        CHECK(api->addHeaderProvider(kPluginA, 0, headerArea, nullptr, &header) == OL_OK);
        CHECK(f.map.MarkerHostId(marker) == 0 && f.map.LayerHostId(layer) == 0);

        // Bind: layers, then markers, then visibility are replayed.
        CHECK(f.view.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
        const uint64_t layerHost = f.map.LayerHostId(layer);
        const uint64_t markerHost = f.map.MarkerHostId(marker);
        CHECK(layerHost != 0 && markerHost != 0);
        const auto* hl = hostLayer(layerHost);
        CHECK(hl != nullptr && hl->name == "plugA.explored" && hl->label == "Explored" && hl->visible == 0);
        CHECK(hl != nullptr && hl->flags == OL_AUTOMAP_LAYER_EXPLORED_MEMORY);
        const auto* hm = hostMarker(markerHost);
        CHECK(hm != nullptr && hm->label == "Cow King" && hm->desc.layerId == layerHost);
        CHECK(fg_automap::state().activeMask == 0x4u);
        std::string lines;
        fg_automap::drawAutomapHeader(10, &lines);
        CHECK(lines == "Area 10");

        // Unbind and bind a fresh host: everything is sent again.
        CHECK(f.view.SetBackend(nullptr, nullptr) == OL_OK);
        CHECK(f.map.MarkerHostId(marker) == 0 && f.map.LayerHostId(layer) == 0);
        fg_automap::reset();
        CHECK(f.view.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
        CHECK(fg_automap::state().layers.size() == 1 && fg_automap::state().markers.size() == 1);
        CHECK(f.map.MarkerHostId(marker) == fg_automap::state().markers[0].id);
        copy = *api;
    }
    ol_automap_limits l{};
    l.structSize = sizeof(l);
    CHECK(openloader::automap::CurrentAutomapService() == nullptr);
    CHECK(copy.getLimits(kPluginA, &l) == OL_ERR_UNAVAILABLE);
}

// A host that binds while another is still bound (no unbind in between):
// the old host ids are dropped and everything is replayed to the new host.
void test_direct_rebind() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.flags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY;
    ld.name = "plugA.explored";
    ld.label = "Explored";
    ol_automap_layer layer{};
    CHECK(api->registerLayer(kPluginA, &ld, &layer) == OL_OK);
    CHECK(api->setLayerVisible(kPluginA, layer, 0) == OL_OK);
    ol_automap_marker_desc d = dot(120, 190);
    d.label = "Cow King";
    d.layer = layer;
    ol_automap_marker onLayer{};
    CHECK(api->addMarker(kPluginA, &d, &onLayer) == OL_OK);
    ol_automap_marker_desc plain = dot(5, 6);
    ol_automap_marker loose{};
    CHECK(api->addMarker(kPluginB, &plain, &loose) == OL_OK);
    const uint64_t oldLayerHost = f.map.LayerHostId(layer);
    const uint64_t oldMarkerHost = f.map.MarkerHostId(onLayer);
    CHECK(oldLayerHost != 0 && oldMarkerHost != 0);

    // A new host (fresh state, ids from a different range) binds directly.
    fg_automap::reset();
    fg_automap::state().nextHostId = 0x9000;
    CHECK(f.view.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
    CHECK(fg_automap::state().bindCalls == 1);
    CHECK(fg_automap::state().layers.size() == 1 && fg_automap::state().markers.size() == 2);
    const uint64_t layerHost = f.map.LayerHostId(layer);
    const uint64_t markerHost = f.map.MarkerHostId(onLayer);
    CHECK(layerHost >= 0x9000 && markerHost >= 0x9000 && f.map.MarkerHostId(loose) >= 0x9000);
    const auto* hl = hostLayer(layerHost);
    CHECK(hl != nullptr && hl->name == "plugA.explored" && hl->visible == 0);
    const auto* hm = hostMarker(markerHost);
    CHECK(hm != nullptr && hm->label == "Cow King" && hm->desc.layerId == layerHost);

    // The replayed records work against the new host.
    d.color = 0xFF0000FFu;
    CHECK(api->updateMarker(kPluginA, onLayer, &d) == OL_OK);
    hm = hostMarker(markerHost);
    CHECK(hm != nullptr && hm->updates == 1 && hm->desc.color == 0xFF0000FFu);
    CHECK(api->setLayerVisible(kPluginA, layer, 1) == OL_OK);
    hl = hostLayer(layerHost);
    CHECK(hl != nullptr && hl->visible == 1);
    CHECK(api->removeMarker(kPluginB, loose) == OL_OK);
    CHECK(fg_automap::state().markers.size() == 1);

    // Rebinding the same host again does not duplicate anything.
    fg_automap::reset();
    CHECK(f.view.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
    CHECK(fg_automap::state().layers.size() == 1 && fg_automap::state().markers.size() == 1);
    CHECK(f.map.MarkerCount() == 1 && f.map.LayerCount() == 1);
}

void test_backend_null_slots() {
    Fixture f(false);
    ol_world_view_backend be = *fg_automap::backend();
    be.addMarker = nullptr;
    be.registerLayer = nullptr;
    be.getLimits = nullptr;
    CHECK(f.view.SetBackend(&be, nullptr) == OL_OK);
    ol_automap_marker_desc d = dot(100, 200);
    ol_automap_marker m{};
    CHECK(f.api->addMarker(kPluginA, &d, &m) == OL_ERR_UNSUPPORTED);
    CHECK(f.map.MarkerCount() == 0);
    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.name = "plugA.layer";
    ol_automap_layer layer{};
    CHECK(f.api->registerLayer(kPluginA, &ld, &layer) == OL_ERR_UNSUPPORTED);
    ol_automap_limits l{};
    l.structSize = sizeof(l);
    CHECK(f.api->getLimits(kPluginA, &l) == OL_ERR_UNSUPPORTED);

    // structSize short of the automap slots.
    be = *fg_automap::backend();
    be.structSize = static_cast<uint32_t>(offsetof(ol_world_view_backend, enumTerrorZones));
    CHECK(f.view.SetBackend(&be, nullptr) == OL_OK);
    uint32_t count = 0;
    CHECK(f.api->enumTerrorZones(kPluginA, nullptr, 0, &count) == OL_ERR_UNSUPPORTED);
    CHECK(f.api->enumWaypoints(kPluginA, nullptr, 0, &count) == OL_ERR_UNSUPPORTED);
    CHECK(f.api->addMarker(kPluginA, &d, &m) == OL_OK); // addMarker is inside it
}

// ---- LG-05 -----------------------------------------------------------------------

void test_state_and_limits() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_state s{};
    s.structSize = sizeof(s);
    CHECK(api->getState(kPluginA, &s) == OL_OK);
    CHECK(s.structSize == sizeof(ol_automap_state));
    CHECK(s.open == 0 && s.mode == 0 && s.areaId == 10); // no mode while closed

    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_FULL, 150);
    CHECK(api->getState(kPluginA, &s) == OL_OK);
    CHECK(s.open == 1 && s.mode == OL_AUTOMAP_MODE_FULL);
    CHECK(std::fabs(s.zoom - 1.5f) < 1e-6f);
    CHECK(s.clip.x == 0 && s.clip.width == 800 && s.clip.height == 600);
    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_MINIMAP, 100);
    CHECK(api->getState(kPluginA, &s) == OL_OK);
    CHECK(s.mode == OL_AUTOMAP_MODE_MINIMAP && s.clip.x == 600 && s.clip.width == 200 && s.clip.height == 150);
    CHECK(f.rec.count(OL_EVENT_AUTOMAP_STATE) == 2);

    // An older caller's 12-byte struct.
    unsigned char raw[sizeof(ol_automap_state)];
    std::memset(raw, 0xAB, sizeof(raw));
    const uint32_t small = 12;
    std::memcpy(raw, &small, 4);
    CHECK(api->getState(kPluginA, reinterpret_cast<ol_automap_state*>(raw)) == OL_OK);
    uint32_t written = 0, open = 0, mode = 0;
    std::memcpy(&written, raw, 4);
    std::memcpy(&open, raw + 4, 4);
    std::memcpy(&mode, raw + 8, 4);
    CHECK(written == 12 && open == 1 && mode == OL_AUTOMAP_MODE_MINIMAP);
    CHECK(raw[12] == 0xAB);
    s = ol_automap_state{};
    CHECK(api->getState(kPluginA, &s) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(api->getState(kPluginA, nullptr) == OL_ERR_INVALID_ARG);

    // LG-05: the level-type capacity comes from the data table.
    ol_automap_limits l{};
    l.structSize = sizeof(l);
    CHECK(api->getLimits(kPluginA, &l) == OL_OK);
    CHECK(l.structSize == sizeof(ol_automap_limits));
    CHECK(l.levelTypeCapacity == fg_automap::kLevelTypeCount);
    CHECK(l.layerCapacity == fg_automap::kHostBuiltinLayers);
    CHECK(l.pluginLayersFree == fg_automap::kHostPluginLayers);
    CHECK(l.markerCapacity == fg_automap::kHostMarkerCapacity);
    CHECK(l.reserved == 0);

    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.flags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY;
    ld.name = "plugA.memory";
    ol_automap_layer layer{};
    CHECK(api->registerLayer(kPluginA, &ld, &layer) == OL_OK);
    CHECK(api->getLimits(kPluginA, &l) == OL_OK);
    CHECK(l.layerCapacity == fg_automap::kHostBuiltinLayers + 1 && l.pluginLayersFree == fg_automap::kHostPluginLayers - 1);

    l = ol_automap_limits{};
    l.structSize = 8;
    CHECK(api->getLimits(kPluginA, &l) == OL_OK);
    CHECK(l.structSize == 8 && l.levelTypeCapacity == fg_automap::kLevelTypeCount && l.layerCapacity == 0);
}

// ---- LG-04 -----------------------------------------------------------------------

void test_reveal() {
    Fixture f;
    CHECK(f.api->revealArea(kPluginA, 10) == OL_OK);
    CHECK(f.api->revealArea(kPluginA, 11) == OL_OK);
    CHECK(f.api->revealArea(kPluginB, 10) == OL_OK);
    CHECK(f.api->revealArea(kPluginA, 99) == OL_ERR_NOT_FOUND); // the client knows nothing of it
    CHECK(f.api->revealArea(kPluginA, 0) == OL_ERR_INVALID_ARG);
    const auto revealed = fg_automap::revealedAreas();
    CHECK(revealed.size() == 2 && revealed[0] == 10 && revealed[1] == 11);
    CHECK(fg_automap::state().revealCalls == 4);
}

void test_markers() {
    Fixture f;
    const auto* api = f.api;
    // A labelled dot.
    ol_automap_marker_desc d = dot(120, 190);
    d.flags = OL_MARKER_FLAG_FULL_ONLY | OL_MARKER_FLAG_FIXED_SIZE;
    d.minZoom = 0.5f;
    d.zOrder = 7;
    std::string label = "Cow King";
    d.label = label.c_str();
    ol_automap_marker a{};
    CHECK(api->addMarker(kPluginA, &d, &a) == OL_OK);
    label.assign("XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX"); // the core keeps its own copy
    const auto* hm = hostMarker(f.map.MarkerHostId(a));
    CHECK(hm != nullptr);
    if (hm != nullptr) {
        CHECK(hm->label == "Cow King" && hm->hasLabel);
        CHECK(hm->desc.structSize == sizeof(ol_world_view_be_marker));
        CHECK(hm->desc.shape == OL_MARKER_DOT && hm->desc.areaId == 10);
        CHECK(hm->desc.world.x == 120 && hm->desc.world.y == 190);
        CHECK(hm->desc.flags == (OL_MARKER_FLAG_FULL_ONLY | OL_MARKER_FLAG_FIXED_SIZE));
        CHECK(hm->desc.color == 0xFFFF0000u && hm->desc.size == 3 && hm->desc.zOrder == 7);
        CHECK(hm->desc.minZoom == 0.5f && hm->desc.layerId == 0);
    }

    // Follow a unit: the host gets the (type, id) pair.
    ol_automap_marker_desc follow = dot(0, 0);
    follow.flags = OL_MARKER_FLAG_FOLLOW_UNIT;
    follow.shape = OL_MARKER_RING;
    follow.unit = contract::unitHandle(OL_UNIT_MONSTER, 2);
    ol_automap_marker b{};
    CHECK(api->addMarker(kPluginA, &follow, &b) == OL_OK);
    hm = hostMarker(f.map.MarkerHostId(b));
    CHECK(hm != nullptr && hm->desc.unit.type == OL_UNIT_MONSTER && hm->desc.unit.id == 2 && !hm->hasLabel);

    // An arrow and an image.
    ol_automap_marker_desc arrow = dot(100, 200);
    arrow.shape = OL_MARKER_ARROW;
    arrow.toward = ol_view_point{150, 200};
    ol_automap_marker c{};
    CHECK(api->addMarker(kPluginB, &arrow, &c) == OL_OK);
    hm = hostMarker(f.map.MarkerHostId(c));
    CHECK(hm != nullptr && hm->desc.toward.x == 150 && hm->desc.shape == OL_MARKER_ARROW);
    ol_automap_marker_desc image = dot(100, 200);
    image.shape = OL_MARKER_IMAGE;
    image.image = ol_image{0x77};
    ol_automap_marker e{};
    CHECK(api->addMarker(kPluginB, &image, &e) == OL_OK);
    hm = hostMarker(f.map.MarkerHostId(e));
    CHECK(hm != nullptr && hm->desc.imageId == 0x77);

    // Text only.
    ol_automap_marker_desc text = dot(105, 195);
    text.shape = OL_MARKER_TEXT;
    text.label = "Waypoint";
    ol_automap_marker t{};
    CHECK(api->addMarker(kPluginA, &text, &t) == OL_OK);

    // Update.
    d.color = 0xFF00FF00u;
    d.label = "Cow King (dead)";
    CHECK(api->updateMarker(kPluginA, a, &d) == OL_OK);
    hm = hostMarker(f.map.MarkerHostId(a));
    CHECK(hm != nullptr && hm->updates == 1 && hm->desc.color == 0xFF00FF00u && hm->label == "Cow King (dead)");
    CHECK(api->updateMarker(kPluginB, a, &d) == OL_ERR_DENIED);

    // Remove.
    const uint64_t hostA = f.map.MarkerHostId(a);
    CHECK(api->removeMarker(kPluginB, a) == OL_ERR_DENIED);
    CHECK(api->removeMarker(kPluginA, a) == OL_OK);
    CHECK(hostMarker(hostA) == nullptr);
    CHECK(!fg_automap::state().removedMarkers.empty() && fg_automap::state().removedMarkers.back() == hostA);
    CHECK(api->removeMarker(kPluginA, a) == OL_ERR_STALE_HANDLE);
    CHECK(api->updateMarker(kPluginA, a, &d) == OL_ERR_STALE_HANDLE);

    // Handles are never reused.
    ol_automap_marker again{};
    CHECK(api->addMarker(kPluginA, &d, &again) == OL_OK);
    CHECK(again.value != a.value && again.value != b.value && again.value != c.value && again.value != e.value &&
          again.value != t.value);
    CHECK(f.map.MarkerCount() == 5);
}

void test_marker_validation() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_marker m{};
    ol_automap_marker_desc d = dot(1, 1);

    d.structSize = OL_AUTOMAP_MARKER_DESC_V1_SIZE - 4;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_BAD_STRUCT_SIZE);
    d = dot(1, 1);
    d.shape = 0;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d.shape = OL_MARKER_TEXT + 1;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d = dot(1, 1);
    d.flags = 0x10u;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d.flags = OL_MARKER_FLAG_MINIMAP_ONLY | OL_MARKER_FLAG_FULL_ONLY;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d = dot(1, 1);
    d.shape = OL_MARKER_IMAGE;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG); // no image
    d = dot(1, 1);
    d.flags = OL_MARKER_FLAG_FOLLOW_UNIT;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG); // no unit
    d.unit = ol_unit{0x7FFFFFF0u};
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_STALE_HANDLE);
    d = dot(1, 1);
    d.shape = OL_MARKER_TEXT;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG); // text without a label
    d = dot(1, 1);
    d.size = -1;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d = dot(1, 1);
    d.minZoom = -0.5f;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d.minZoom = std::numeric_limits<float>::quiet_NaN();
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_INVALID_ARG);
    d = dot(1, 1);
    d.layer = ol_automap_layer{0xBEEF};
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_STALE_HANDLE);
    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.name = "plugB.layer";
    ol_automap_layer bLayer{};
    CHECK(api->registerLayer(kPluginB, &ld, &bLayer) == OL_OK);
    d.layer = bLayer;
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_DENIED); // another plugin's layer
    d = dot(1, 1);
    CHECK(api->addMarker(ol_plugin{0}, &d, &m) == OL_ERR_INVALID_ARG);
    CHECK(api->addMarker(kPluginA, nullptr, &m) == OL_ERR_INVALID_ARG);
    CHECK(api->addMarker(kPluginA, &d, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(f.map.MarkerCount() == 0);
    CHECK(fg_automap::state().markers.empty());

    // An update that fails validation leaves the marker as it was.
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_OK);
    ol_automap_marker_desc bad = dot(5, 5);
    bad.shape = 99;
    CHECK(api->updateMarker(kPluginA, m, &bad) == OL_ERR_INVALID_ARG);
    const auto* hm = hostMarker(f.map.MarkerHostId(m));
    CHECK(hm != nullptr && hm->updates == 0 && hm->desc.world.x == 1);
}

void test_marker_limit() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_marker m{};
    ol_automap_marker_desc d = dot(1, 1);
    for (uint32_t i = 0; i < fg_automap::kHostMarkerCapacity; ++i) CHECK(api->addMarker(kPluginA, &d, &m) == OL_OK);
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_ERR_LIMIT); // per plugin
    CHECK(api->addMarker(kPluginB, &d, &m) == OL_OK);
    CHECK(api->removeMarker(kPluginB, m) == OL_OK);

    // The host refusing a marker: its code, and no record kept.
    const size_t before = f.map.MarkerCount();
    fg_automap::state().failAddMarker = OL_ERR_INTERNAL;
    CHECK(api->addMarker(kPluginB, &d, &m) == OL_ERR_INTERNAL);
    CHECK(f.map.MarkerCount() == before);
    fg_automap::state().failAddMarker = 0;
}

// ---- LG-06 -----------------------------------------------------------------------

void test_layers() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.flags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY | OL_AUTOMAP_LAYER_USER_TOGGLE;
    std::string name = "plugA.explored";
    ld.name = name.c_str();
    ld.label = "Explored (A)";
    ol_automap_layer layer{};
    CHECK(api->registerLayer(kPluginA, &ld, &layer) == OL_OK);
    name.assign("changed-after-the-call");
    const auto* hl = hostLayer(f.map.LayerHostId(layer));
    CHECK(hl != nullptr && hl->name == "plugA.explored" && hl->label == "Explored (A)" && hl->visible == 1);

    // Names are unique per session.
    ld.name = "plugA.explored";
    ol_automap_layer dup{};
    CHECK(api->registerLayer(kPluginB, &ld, &dup) == OL_ERR_CONFLICT);
    CHECK(api->registerLayer(kPluginA, &ld, &dup) == OL_ERR_CONFLICT);

    ld.name = "plugA.bad";
    ld.flags = 0x4u;
    CHECK(api->registerLayer(kPluginA, &ld, &dup) == OL_ERR_INVALID_ARG);
    ld.flags = 0;
    ld.name = "";
    CHECK(api->registerLayer(kPluginA, &ld, &dup) == OL_ERR_INVALID_ARG);
    ld.name = nullptr;
    CHECK(api->registerLayer(kPluginA, &ld, &dup) == OL_ERR_INVALID_ARG);
    ld.name = "plugA.short";
    ld.structSize = 16;
    CHECK(api->registerLayer(kPluginA, &ld, &dup) == OL_ERR_BAD_STRUCT_SIZE);
    ld.structSize = sizeof(ld);

    // A marker on the layer carries the layer's host id.
    ol_automap_marker_desc d = dot(130, 180);
    d.layer = layer;
    ol_automap_marker m{};
    CHECK(api->addMarker(kPluginA, &d, &m) == OL_OK);
    const auto* hm = hostMarker(f.map.MarkerHostId(m));
    CHECK(hm != nullptr && hm->desc.layerId == f.map.LayerHostId(layer));

    // Visibility.
    CHECK(api->setLayerVisible(kPluginA, layer, 0) == OL_OK);
    hl = hostLayer(f.map.LayerHostId(layer));
    CHECK(hl != nullptr && hl->visible == 0);
    CHECK(api->setLayerVisible(kPluginA, layer, 5) == OL_OK);
    hl = hostLayer(f.map.LayerHostId(layer));
    CHECK(hl != nullptr && hl->visible == 1);
    CHECK(api->setLayerVisible(kPluginB, layer, 0) == OL_ERR_DENIED);
    CHECK(api->setLayerVisible(kPluginA, ol_automap_layer{0xF00D}, 0) == OL_ERR_STALE_HANDLE);

    // The host's own limit passes through, and the refused layer is dropped.
    const char* names[] = {"plugA.l2", "plugA.l3", "plugA.l4", "plugA.l5"};
    ol_result last = OL_OK;
    for (const char* n : names) {
        ld.name = n;
        last = api->registerLayer(kPluginA, &ld, &dup);
    }
    CHECK(last == OL_ERR_LIMIT);
    CHECK(f.map.LayerCount() == fg_automap::kHostPluginLayers);
}

void test_layer_unload_adoption() {
    Fixture f;
    const auto* api = f.api;
    ol_automap_layer_desc ld{};
    ld.structSize = sizeof(ld);
    ld.flags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY;
    ld.name = "plugA.explored";
    ol_automap_layer layer{};
    CHECK(api->registerLayer(kPluginA, &ld, &layer) == OL_OK);
    const uint64_t hostId = f.map.LayerHostId(layer);
    ol_automap_marker_desc d = dot(1, 1);
    d.layer = layer;
    ol_automap_marker m1{}, m2{};
    CHECK(api->addMarker(kPluginA, &d, &m1) == OL_OK);
    CHECK(api->addMarker(kPluginA, &d, &m2) == OL_OK);
    const uint64_t h1 = f.map.MarkerHostId(m1);
    const uint64_t h2 = f.map.MarkerHostId(m2);
    ol_automap_marker other{};
    ol_automap_marker_desc od = dot(2, 2);
    CHECK(api->addMarker(kPluginB, &od, &other) == OL_OK);

    f.unload(kPluginA);
    // Markers leave the host newest first; the layer stays hidden with its
    // explored memory.
    const auto& removed = fg_automap::state().removedMarkers;
    CHECK(removed.size() == 2 && removed[0] == h2 && removed[1] == h1);
    CHECK(fg_automap::state().markers.size() == 1);
    const auto* hl = hostLayer(hostId);
    CHECK(hl != nullptr && hl->visible == 0);
    CHECK(f.map.LayerCount() == 1);
    CHECK(api->setLayerVisible(kPluginA, layer, 1) == OL_ERR_STALE_HANDLE);
    CHECK(api->removeMarker(kPluginA, m1) == OL_ERR_STALE_HANDLE);

    // The plugin comes back (a new plugin handle): it adopts the layer.
    const size_t hostLayers = fg_automap::state().layers.size();
    ol_automap_layer again{};
    CHECK(api->registerLayer(kPluginC, &ld, &again) == OL_OK);
    CHECK(again.value != layer.value);
    CHECK(f.map.LayerHostId(again) == hostId);
    CHECK(fg_automap::state().layers.size() == hostLayers);
    hl = hostLayer(hostId);
    CHECK(hl != nullptr && hl->visible == 1);
    d.layer = layer;
    ol_automap_marker stale{};
    CHECK(api->addMarker(kPluginC, &d, &stale) == OL_ERR_STALE_HANDLE); // the old handle stays dead
    d.layer = again;
    CHECK(api->addMarker(kPluginC, &d, &stale) == OL_OK);

    // A layer the host never saw is simply dropped on unload.
    CHECK(f.view.SetBackend(nullptr, nullptr) == OL_OK);
    ld.name = "plugB.unsent";
    ol_automap_layer unsent{};
    CHECK(api->registerLayer(kPluginB, &ld, &unsent) == OL_OK);
    CHECK(f.map.LayerCount() == 2);
    f.unload(kPluginB);
    CHECK(f.map.LayerCount() == 1);
}

// ---- Providers [LG-04, LG-07] ---------------------------------------------------

uint32_t OL_CALL headerSeed(uint32_t, const ol_uix_text_sink* lines, void*) OL_NOEXCEPT {
    lines->append(lines->context, "Seed 5EED1234", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}
uint32_t OL_CALL headerNever(uint32_t, const ol_uix_text_sink* lines, void*) OL_NOEXCEPT {
    lines->append(lines->context, "never", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}
uint32_t OL_CALL headerConsume(uint32_t, const ol_uix_text_sink* lines, void*) OL_NOEXCEPT {
    lines->append(lines->context, "Level 15", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_CONSUME;
}
uint32_t OL_CALL displayNoop(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    return OL_DECIDE_PASS;
}

void test_header_provider() {
    Fixture f;
    const auto* api = f.api;
    ol_view_hook a{}, b{}, c{}, d{};
    CHECK(api->addHeaderProvider(kPluginB, 5, headerSeed, nullptr, &b) == OL_OK);
    CHECK(api->addHeaderProvider(kPluginA, 0, headerArea, nullptr, &a) == OL_OK);
    CHECK(api->addHeaderProvider(kPluginA, 9, headerNever, nullptr, &c) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0x4u);
    std::string lines;
    fg_automap::drawAutomapHeader(11, &lines);
    CHECK(lines == "Area 11\nSeed 5EED1234");

    // CONSUME cannot drop a header: PASS, its lines kept, one log line.
    CHECK(api->addHeaderProvider(kPluginC, -1, headerConsume, nullptr, &d) == OL_OK);
    fg_automap::drawAutomapHeader(10, &lines);
    CHECK(lines == "Level 15\nArea 10\nSeed 5EED1234");
    fg_automap::drawAutomapHeader(10, &lines);
    CHECK(f.rec.logs.size() == 1);

    // This table removes only its own kinds.
    ol_view_hook display{};
    CHECK(f.wv->addUnitDisplayHook(kPluginA, 0, displayNoop, nullptr, &display) == OL_OK);
    CHECK(api->removeHook(kPluginA, display) == OL_ERR_INVALID_ARG);
    CHECK(f.wv->removeHook(kPluginA, a) == OL_ERR_INVALID_ARG);
    CHECK(api->removeHook(kPluginA, b) == OL_ERR_DENIED);
    CHECK(api->removeHook(kPluginB, b) == OL_OK);
    CHECK(api->removeHook(kPluginA, a) == OL_OK);
    CHECK(api->removeHook(kPluginA, c) == OL_OK);
    CHECK(api->removeHook(kPluginC, d) == OL_OK);
    CHECK(api->removeHook(kPluginC, d) == OL_ERR_STALE_HANDLE);
    CHECK(fg_automap::state().activeMask == 0x1u);
    fg_automap::drawAutomapHeader(10, &lines);
    CHECK(lines.empty());
    CHECK(api->addHeaderProvider(kPluginA, 0, nullptr, nullptr, &a) == OL_ERR_INVALID_ARG);
}

uint32_t g_terrorArea = 0;
uint32_t OL_CALL terrorPassJunk(uint32_t areaId, const ol_uix_text_sink* label, void*) OL_NOEXCEPT {
    g_terrorArea = areaId;
    label->append(label->context, "junk", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}
uint32_t OL_CALL terrorHandled(uint32_t areaId, const ol_uix_text_sink* label, void*) OL_NOEXCEPT {
    if (areaId != 18) return OL_DECIDE_PASS;
    label->append(label->context, "Terrorized: Cold Plains", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

void test_terror_zones() {
    Fixture f;
    const auto* api = f.api;
    uint32_t count = 0;
    CHECK(api->enumTerrorZones(kPluginA, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 2);
    uint32_t zones[8] = {};
    CHECK(api->enumTerrorZones(kPluginA, zones, 8, &count) == OL_OK);
    CHECK(count == 2 && zones[0] == 17 && zones[1] == 18);
    CHECK(api->enumTerrorZones(kPluginA, nullptr, 3, &count) == OL_ERR_INVALID_ARG);
    CHECK(api->enumTerrorZones(kPluginA, zones, 8, nullptr) == OL_ERR_INVALID_ARG);

    // The host's change: one event, the new list.
    std::vector<uint32_t> many;
    for (uint32_t i = 0; i < 8; ++i) many.push_back(30 + i);
    fg_automap::setTerrorZones(many);
    CHECK(f.rec.count(OL_EVENT_TERROR_ZONES) == 1);
    uint32_t three[3] = {};
    CHECK(api->enumTerrorZones(kPluginA, three, 3, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 8 && three[0] == 30 && three[2] == 32);
    fg_automap::setTerrorZones({});
    CHECK(api->enumTerrorZones(kPluginA, nullptr, 0, &count) == OL_OK && count == 0);

    // Labels: PASS leaves the stock label, HANDLED replaces it.
    ol_view_hook p{}, h{};
    CHECK(api->addTerrorLabelProvider(kPluginA, 0, terrorPassJunk, nullptr, &p) == OL_OK);
    CHECK(api->addTerrorLabelProvider(kPluginB, 1, terrorHandled, nullptr, &h) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0x8u);
    std::string label = "Terror Zone";
    CHECK(fg_automap::drawTerrorLabel(17, &label) == OL_DECIDE_PASS);
    CHECK(label == "Terror Zone" && g_terrorArea == 17);
    CHECK(fg_automap::drawTerrorLabel(18, &label) == OL_DECIDE_HANDLED);
    CHECK(label == "Terrorized: Cold Plains");
    CHECK(api->removeHook(kPluginA, p) == OL_OK);
    CHECK(api->removeHook(kPluginB, h) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0);
}

// ---- UI-16 ----------------------------------------------------------------------

void test_waypoints() {
    Fixture f;
    const auto* api = f.api;
    uint32_t count = 0;
    CHECK(api->enumWaypoints(kPluginA, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 15);
    std::vector<ol_waypoint_entry> all(count);
    all[0].structSize = sizeof(ol_waypoint_entry);
    CHECK(api->enumWaypoints(kPluginA, all.data(), count, &count) == OL_OK);
    uint32_t act0 = 0;
    bool ordered = true;
    for (size_t i = 0; i < all.size(); ++i) {
        CHECK(all[i].structSize == sizeof(ol_waypoint_entry) && all[i].reserved == 0 && all[i].known <= 1);
        if (all[i].act == 0) ++act0;
        if (i > 0) {
            const auto& p = all[i - 1];
            ordered = ordered && (p.act < all[i].act || (p.act == all[i].act && p.index < all[i].index));
        }
    }
    CHECK(act0 == 11); // more than nine in one act tab, sized from data
    CHECK(ordered);    // act order, then index, though the host listed them unordered
    CHECK(all[0].act == 0 && all[0].index == 0 && all[0].areaId == 1 && all[0].known == 1);
    CHECK(all[10].act == 0 && all[10].index == 10 && all[10].areaId == 11);
    CHECK(all[11].act == 1 && all[11].index == 0 && all[11].areaId == 108);

    ol_waypoint_entry five[6] = {};
    five[0].structSize = sizeof(ol_waypoint_entry);
    five[5].areaId = 0xABCDu;
    CHECK(api->enumWaypoints(kPluginA, five, 5, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 15 && five[4].index == 4 && five[5].areaId == 0xABCDu);

    // An older caller's 12-byte elements.
    unsigned char raw[15 * 12];
    const uint32_t stride = 12;
    std::memcpy(raw, &stride, 4);
    CHECK(api->enumWaypoints(kPluginA, reinterpret_cast<ol_waypoint_entry*>(raw), 15, &count) == OL_OK);
    uint32_t size = 0, area = 0, act = 0;
    std::memcpy(&size, raw + 11 * 12, 4);
    std::memcpy(&area, raw + 11 * 12 + 4, 4);
    std::memcpy(&act, raw + 11 * 12 + 8, 4);
    CHECK(size == 12 && area == 108 && act == 1);
}

// ---- Re-entrancy -----------------------------------------------------------------

struct Reentry {
    const ol_automap_api* api = nullptr;
    const ol_world_view_api* wv = nullptr;
    ol_view_hook self{};
    ol_result addRc = 1, removeRc = 1, stateRc = 1, limitsRc = 1, zonesRc = 1, seedRc = 1, eventAddRc = 1;
    ol_automap_marker added{};
    int hostCalls = 0;
    int events = 0;
};
Reentry g_re;

uint32_t OL_CALL headerReenter(uint32_t areaId, const ol_uix_text_sink* lines, void*) OL_NOEXCEPT {
    ol_automap_marker_desc d = dot(100, 200);
    d.areaId = areaId;
    g_re.addRc = g_re.api->addMarker(kPluginA, &d, &g_re.added);
    ol_automap_state s{};
    s.structSize = sizeof(s);
    g_re.stateRc = g_re.api->getState(kPluginA, &s);
    g_re.removeRc = g_re.api->removeHook(kPluginA, g_re.self);
    lines->append(lines->context, "once", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}

void test_reentrant_callbacks() {
    Fixture f;
    g_re = Reentry{};
    g_re.api = f.api;
    g_re.wv = f.wv;
    CHECK(f.api->addHeaderProvider(kPluginA, 0, headerReenter, nullptr, &g_re.self) == OL_OK);

    // The host re-enters both tables from inside its addMarker.
    fg_automap::state().onBackendCall = [](const char* slot) {
        if (std::string(slot) != "addMarker") return;
        ++g_re.hostCalls;
        ol_automap_limits l{};
        l.structSize = sizeof(l);
        g_re.limitsRc = g_re.api->getLimits(kPluginB, &l);
        uint32_t count = 0;
        g_re.zonesRc = g_re.api->enumTerrorZones(kPluginB, nullptr, 0, &count);
        uint32_t seed = 0;
        g_re.seedRc = g_re.wv->getMapSeed(kPluginB, &seed);
    };
    std::string lines;
    fg_automap::drawAutomapHeader(10, &lines);
    CHECK(lines == "once");
    CHECK(g_re.addRc == OL_OK && g_re.stateRc == OL_OK && g_re.removeRc == OL_OK);
    CHECK(g_re.hostCalls == 1 && g_re.limitsRc == OL_OK && g_re.zonesRc == OL_ERR_BUFFER_TOO_SMALL && g_re.seedRc == OL_OK);
    CHECK(f.map.MarkerHostId(g_re.added) != 0);
    fg_automap::drawAutomapHeader(10, &lines);
    CHECK(lines.empty()); // the provider removed itself
    fg_automap::state().onBackendCall = nullptr;

    // A plugin's event handler re-enters from the host's automapChanged.
    f.rec.onEvent = [](uint32_t eventId) {
        if (eventId != OL_EVENT_AUTOMAP_STATE) return;
        ++g_re.events;
        ol_automap_marker_desc d = dot(1, 2);
        ol_automap_marker m{};
        g_re.eventAddRc = g_re.api->addMarker(kPluginB, &d, &m);
        ol_automap_state s{};
        s.structSize = sizeof(s);
        g_re.stateRc = g_re.api->getState(kPluginB, &s);
    };
    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_FULL, 100);
    CHECK(g_re.events == 1 && g_re.eventAddRc == OL_OK && g_re.stateRc == OL_OK);
    f.rec.onEvent = nullptr;
}

Fixture* g_fixture = nullptr;

void test_unload_during_host_call() {
    Fixture f;
    g_fixture = &f;
    // The plugin is unloaded while the host is still adding its marker.
    fg_automap::state().onBackendCall = [](const char* slot) {
        if (std::string(slot) == "addMarker") g_fixture->unload(kPluginA);
    };
    ol_automap_marker_desc d = dot(3, 3);
    ol_automap_marker m{};
    CHECK(f.api->addMarker(kPluginA, &d, &m) == OL_ERR_STALE_HANDLE);
    fg_automap::state().onBackendCall = nullptr;
    CHECK(f.map.MarkerCount() == 0);
    CHECK(fg_automap::state().markers.empty()); // the orphan left the host too
    CHECK(fg_automap::state().removedMarkers.size() == 1);
    g_fixture = nullptr;
}

// ---- Threads -----------------------------------------------------------------------

void test_wrong_thread() {
    Fixture f;
    f.view.SetUiThread(std::this_thread::get_id());
    const auto* api = f.api;
    ol_result add = 1, layer = 1, reveal = 1, state = 1, wps = 1, header = 1, limits = 1, zones = 1;
    std::thread worker([&] {
        ol_automap_marker_desc d = dot(1, 1);
        ol_automap_marker m{};
        add = api->addMarker(kPluginA, &d, &m);
        ol_automap_layer_desc ld{};
        ld.structSize = sizeof(ld);
        ld.name = "plugA.thread";
        ol_automap_layer l{};
        layer = api->registerLayer(kPluginA, &ld, &l);
        reveal = api->revealArea(kPluginA, 10);
        ol_automap_state s{};
        s.structSize = sizeof(s);
        state = api->getState(kPluginA, &s);
        uint32_t count = 0;
        wps = api->enumWaypoints(kPluginA, nullptr, 0, &count);
        ol_view_hook h{};
        header = api->addHeaderProvider(kPluginA, 0, headerArea, nullptr, &h);
        // ANY: limits and terror zones.
        ol_automap_limits lim{};
        lim.structSize = sizeof(lim);
        limits = api->getLimits(kPluginA, &lim);
        zones = api->enumTerrorZones(kPluginA, nullptr, 0, &count);
    });
    worker.join();
    CHECK(add == OL_ERR_WRONG_THREAD && layer == OL_ERR_WRONG_THREAD && reveal == OL_ERR_WRONG_THREAD);
    CHECK(state == OL_ERR_WRONG_THREAD && wps == OL_ERR_WRONG_THREAD && header == OL_ERR_WRONG_THREAD);
    CHECK(limits == OL_OK && zones == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(f.map.MarkerCount() == 0 && f.map.LayerCount() == 0 && fg_automap::revealedAreas().empty());
}

// ---- Image resolver ------------------------------------------------------------------

bool imageTable(void*, ol_image image, uint64_t* out) noexcept {
    if (image.value != 5) return false;
    *out = 0xA000000000000005ull;
    return true;
}

void test_image_resolver() {
    Fixture f;
    openloader::world_view::ImageResolver r{};
    r.toHostId = imageTable;
    f.view.SetImageResolver(&r);
    ol_automap_marker_desc d = dot(1, 1);
    d.shape = OL_MARKER_IMAGE;
    d.image = ol_image{5};
    ol_automap_marker m{};
    CHECK(f.api->addMarker(kPluginA, &d, &m) == OL_OK);
    const auto* hm = hostMarker(f.map.MarkerHostId(m));
    CHECK(hm != nullptr && hm->desc.imageId == 0xA000000000000005ull);
    d.image = ol_image{6};
    CHECK(f.api->addMarker(kPluginA, &d, &m) == OL_ERR_STALE_HANDLE);
}

const contract::Case kCases[] = {
    {"table_layout", test_table_layout},
    {"unbound_degrades", test_unbound_degrades},
    {"direct_rebind", test_direct_rebind},
    {"backend_null_slots", test_backend_null_slots},
    {"state_and_limits", test_state_and_limits},
    {"reveal", test_reveal},
    {"markers", test_markers},
    {"marker_validation", test_marker_validation},
    {"marker_limit", test_marker_limit},
    {"layers", test_layers},
    {"layer_unload_adoption", test_layer_unload_adoption},
    {"header_provider", test_header_provider},
    {"terror_zones", test_terror_zones},
    {"waypoints", test_waypoints},
    {"reentrant_callbacks", test_reentrant_callbacks},
    {"unload_during_host_call", test_unload_during_host_call},
    {"wrong_thread", test_wrong_thread},
    {"image_resolver", test_image_resolver},
};

} // namespace

int main(int argc, char** argv) {
    return contract::run("automap", kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv);
}
