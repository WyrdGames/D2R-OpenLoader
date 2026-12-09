/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Client v1.1 automap service (OL_SERVICE_AUTOMAP, 1601): reveal, plugin
// markers and map layers, header and terror label providers, the automap
// limits, terror zones and the data-sized waypoint panel [LG-04..LG-07,
// UI-16].
//
// The automap shares the world view's host backend, decision chains and
// events (openloader::world_view::WorldViewService). This service keeps the
// plugin markers and layers: each one's owner, its plugin-facing handle and
// the host id the backend returned. Locking follows the world view: one
// non-recursive mutex, never held while the backend, a plugin or a listener
// runs.
//
// Degradation: while no backend is bound, markers and layers are kept with
// host id 0 and are sent to the host when one binds (layers first, then
// markers, then layer visibility). Unloading a plugin removes its markers
// from the host and hides its layers; the host keeps a hidden layer (and
// its explored-map memory [LG-06]) and a later registerLayer of the same
// name adopts it.
#pragma once

#include <openloader/world_view/world_view_service.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace openloader::automap {

// Markers per plugin when the host reports no markerCapacity.
inline constexpr uint32_t kDefaultMarkerCapacity = 512u;

class AutomapService {
public:
    explicit AutomapService(world_view::WorldViewService& view) noexcept;
    ~AutomapService();
    AutomapService(const AutomapService&) = delete;
    AutomapService& operator=(const AutomapService&) = delete;

    const ol_automap_api* Table() const noexcept { return &table_; }

    // Remove the plugin's markers from the host and hide its layers. Its
    // header and terror label providers live in the world view's chains and
    // go with WorldViewService::OnPluginUnload.
    void OnPluginUnload(ol_plugin plugin) noexcept;

    // ---- Plugin entry points --------------------------------------------
    ol_result GetState(ol_plugin self, ol_automap_state* out) noexcept;
    ol_result GetLimits(ol_plugin self, ol_automap_limits* out) noexcept;
    ol_result RevealArea(ol_plugin self, uint32_t areaId) noexcept;
    ol_result AddMarker(ol_plugin self, const ol_automap_marker_desc* desc, ol_automap_marker* outMarker) noexcept;
    ol_result UpdateMarker(ol_plugin self, ol_automap_marker marker, const ol_automap_marker_desc* desc) noexcept;
    ol_result RemoveMarker(ol_plugin self, ol_automap_marker marker) noexcept;
    ol_result AddHeaderProvider(ol_plugin self, int32_t priority, ol_automap_header_fn callback, void* userData,
                                ol_view_hook* outHook) noexcept;
    ol_result RegisterLayer(ol_plugin self, const ol_automap_layer_desc* desc, ol_automap_layer* outLayer) noexcept;
    ol_result SetLayerVisible(ol_plugin self, ol_automap_layer layer, int32_t visible) noexcept;
    ol_result EnumTerrorZones(ol_plugin self, uint32_t* out, uint32_t capacity, uint32_t* outCount) noexcept;
    ol_result AddTerrorLabelProvider(ol_plugin self, int32_t priority, ol_terror_label_fn callback, void* userData,
                                     ol_view_hook* outHook) noexcept;
    ol_result EnumWaypoints(ol_plugin self, ol_waypoint_entry* out, uint32_t capacity, uint32_t* outCount) noexcept;
    ol_result RemoveHook(ol_plugin self, ol_view_hook hook) noexcept;

    // Diagnostics and tests.
    size_t MarkerCount() const noexcept;
    size_t LayerCount() const noexcept;
    // The host id behind a marker or layer handle (0 = none yet).
    uint64_t MarkerHostId(ol_automap_marker marker) const noexcept;
    uint64_t LayerHostId(ol_automap_layer layer) const noexcept;

private:
    struct Marker {
        uint64_t handle = 0;
        uint64_t plugin = 0;
        uint64_t hostId = 0;
        uint64_t layer = 0; // plugin layer handle; 0 = default
        ol_automap_marker_desc desc{};
        std::string label;
        bool hasLabel = false;
        ol_unit_ref unitRef{};
        uint64_t imageId = 0;
    };
    struct Layer {
        uint64_t handle = 0; // 0 once orphaned
        uint64_t plugin = 0; // 0 = orphaned by an unload (hidden, adoptable)
        uint64_t hostId = 0;
        uint32_t flags = 0;
        std::string name;
        std::string label;
        bool hasLabel = false;
        int32_t visible = 1;
    };

    static void OnBind(void* context, bool bound) noexcept;
    void Replay() noexcept;
    void ForgetHostIds() noexcept;

    // Validate a marker desc and build the stored record (no host id).
    ol_result BuildMarker(ol_plugin self, const ol_automap_marker_desc* desc, Marker& out) const noexcept;
    ol_world_view_be_marker ToHost(const Marker& m, uint64_t layerHostId) const noexcept;
    uint64_t LayerHostIdLocked(uint64_t layerHandle) const noexcept;
    uint32_t MarkerCapacity(const world_view::BackendRef& be) const noexcept;

    world_view::WorldViewService& view_;
    ol_automap_api table_{};

    mutable std::mutex mutex_;
    std::vector<Marker> markers_;
    std::vector<Layer> layers_;
    uint64_t nextMarker_ = 1;
    uint64_t nextLayer_ = 1;
};

AutomapService* CurrentAutomapService() noexcept;

} // namespace openloader::automap
