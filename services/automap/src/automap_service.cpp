/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/automap/automap_service.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace openloader::automap {

using world_view::BackendRef;
using world_view::HookKind;

namespace {

AutomapService* g_current = nullptr;

constexpr uint32_t kKnownMarkerFlags = OL_MARKER_FLAG_FOLLOW_UNIT | OL_MARKER_FLAG_MINIMAP_ONLY |
                                       OL_MARKER_FLAG_FULL_ONLY | OL_MARKER_FLAG_FIXED_SIZE;
constexpr uint32_t kKnownLayerFlags = OL_AUTOMAP_LAYER_EXPLORED_MEMORY | OL_AUTOMAP_LAYER_USER_TOGGLE;

#define OL_AM_CURRENT_OR_UNAVAILABLE()           \
    AutomapService* svc = CurrentAutomapService(); \
    if (svc == nullptr) return OL_ERR_UNAVAILABLE

ol_result OL_CALL ApiGetState(ol_plugin self, ol_automap_state* out) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->GetState(self, out);
}
ol_result OL_CALL ApiGetLimits(ol_plugin self, ol_automap_limits* out) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->GetLimits(self, out);
}
ol_result OL_CALL ApiRevealArea(ol_plugin self, uint32_t areaId) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->RevealArea(self, areaId);
}
ol_result OL_CALL ApiAddMarker(ol_plugin self, const ol_automap_marker_desc* desc,
                               ol_automap_marker* outMarker) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->AddMarker(self, desc, outMarker);
}
ol_result OL_CALL ApiUpdateMarker(ol_plugin self, ol_automap_marker marker,
                                  const ol_automap_marker_desc* desc) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->UpdateMarker(self, marker, desc);
}
ol_result OL_CALL ApiRemoveMarker(ol_plugin self, ol_automap_marker marker) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->RemoveMarker(self, marker);
}
ol_result OL_CALL ApiAddHeaderProvider(ol_plugin self, int32_t priority, ol_automap_header_fn callback,
                                       void* userData, ol_view_hook* outHook) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->AddHeaderProvider(self, priority, callback, userData, outHook);
}
ol_result OL_CALL ApiRegisterLayer(ol_plugin self, const ol_automap_layer_desc* desc,
                                   ol_automap_layer* outLayer) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->RegisterLayer(self, desc, outLayer);
}
ol_result OL_CALL ApiSetLayerVisible(ol_plugin self, ol_automap_layer layer, int32_t visible) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->SetLayerVisible(self, layer, visible);
}
ol_result OL_CALL ApiEnumTerrorZones(ol_plugin self, uint32_t* out, uint32_t capacity,
                                     uint32_t* outCount) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->EnumTerrorZones(self, out, capacity, outCount);
}
ol_result OL_CALL ApiAddTerrorLabelProvider(ol_plugin self, int32_t priority, ol_terror_label_fn callback,
                                            void* userData, ol_view_hook* outHook) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->AddTerrorLabelProvider(self, priority, callback, userData, outHook);
}
ol_result OL_CALL ApiEnumWaypoints(ol_plugin self, ol_waypoint_entry* out, uint32_t capacity,
                                   uint32_t* outCount) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->EnumWaypoints(self, out, capacity, outCount);
}
ol_result OL_CALL ApiRemoveHook(ol_plugin self, ol_view_hook hook) OL_NOEXCEPT {
    OL_AM_CURRENT_OR_UNAVAILABLE();
    return svc->RemoveHook(self, hook);
}

#undef OL_AM_CURRENT_OR_UNAVAILABLE

} // namespace

AutomapService* CurrentAutomapService() noexcept { return g_current; }

AutomapService::AutomapService(world_view::WorldViewService& view) noexcept : view_(view) {
    table_.structSize = OL_AUTOMAP_API_V1_SIZE;
    table_.version = OL_AUTOMAP_VERSION;
    table_.getState = ApiGetState;
    table_.getLimits = ApiGetLimits;
    table_.revealArea = ApiRevealArea;
    table_.addMarker = ApiAddMarker;
    table_.updateMarker = ApiUpdateMarker;
    table_.removeMarker = ApiRemoveMarker;
    table_.addHeaderProvider = ApiAddHeaderProvider;
    table_.registerLayer = ApiRegisterLayer;
    table_.setLayerVisible = ApiSetLayerVisible;
    table_.enumTerrorZones = ApiEnumTerrorZones;
    table_.addTerrorLabelProvider = ApiAddTerrorLabelProvider;
    table_.enumWaypoints = ApiEnumWaypoints;
    table_.removeHook = ApiRemoveHook;
    view_.AddBindListener(&AutomapService::OnBind, this);
    g_current = this;
}

AutomapService::~AutomapService() {
    view_.RemoveBindListener(&AutomapService::OnBind, this);
    if (g_current == this) g_current = nullptr;
}

// ---- Bind / unbind -----------------------------------------------------

void AutomapService::OnBind(void* context, bool bound) noexcept {
    auto* self = static_cast<AutomapService*>(context);
    if (bound) {
        self->Replay();
    } else {
        self->ForgetHostIds();
    }
}

void AutomapService::ForgetHostIds() noexcept {
    std::lock_guard lock(mutex_);
    // A hidden orphan lives only in the host that is gone.
    std::erase_if(layers_, [](const Layer& l) { return l.plugin == 0; });
    for (auto& l : layers_) l.hostId = 0;
    for (auto& m : markers_) m.hostId = 0;
}

void AutomapService::Replay() noexcept {
    const BackendRef be = view_.Backend();
    if (!be) return;
    try {
        // Layers first, in registration order.
        std::vector<Layer> layers;
        {
            std::lock_guard lock(mutex_);
            for (const auto& l : layers_) {
                if (l.hostId == 0 && l.plugin != 0) layers.push_back(l);
            }
        }
        if (auto reg = OL_WV_SLOT(be, registerLayer)) {
            for (const auto& l : layers) {
                ol_automap_layer_desc d{};
                d.structSize = static_cast<uint32_t>(sizeof(d));
                d.flags = l.flags;
                d.name = l.name.c_str();
                d.label = l.hasLabel ? l.label.c_str() : nullptr;
                uint64_t hostId = 0;
                if (reg(&d, &hostId, be.userData) != OL_OK) {
                    view_.Log("automap: the host refused a layer on replay");
                    continue;
                }
                std::lock_guard lock(mutex_);
                for (auto& rec : layers_) {
                    if (rec.handle == l.handle) rec.hostId = hostId;
                }
            }
        }

        // Then markers.
        std::vector<std::pair<Marker, uint64_t>> markers;
        {
            std::lock_guard lock(mutex_);
            for (const auto& m : markers_) {
                if (m.hostId == 0) markers.emplace_back(m, LayerHostIdLocked(m.layer));
            }
        }
        if (auto add = OL_WV_SLOT(be, addMarker)) {
            for (const auto& [m, layerHost] : markers) {
                const ol_world_view_be_marker hm = ToHost(m, layerHost);
                uint64_t hostId = 0;
                if (add(&hm, &hostId, be.userData) != OL_OK) {
                    view_.Log("automap: the host refused a marker on replay");
                    continue;
                }
                bool kept = false;
                {
                    std::lock_guard lock(mutex_);
                    for (auto& rec : markers_) {
                        if (rec.handle == m.handle) {
                            rec.hostId = hostId;
                            kept = true;
                        }
                    }
                }
                if (!kept) {
                    if (auto remove = OL_WV_SLOT(be, removeMarker)) (void)remove(hostId, be.userData);
                }
            }
        }

        // Then hidden layers.
        std::vector<uint64_t> hidden;
        {
            std::lock_guard lock(mutex_);
            for (const auto& l : layers_) {
                if (l.hostId != 0 && l.visible == 0) hidden.push_back(l.hostId);
            }
        }
        if (auto vis = OL_WV_SLOT(be, setLayerVisible)) {
            for (uint64_t id : hidden) (void)vis(id, 0, be.userData);
        }
    } catch (...) {
        view_.Log("automap: replay stopped (out of memory)");
    }
}

// ---- Unload ------------------------------------------------------------

void AutomapService::OnPluginUnload(ol_plugin plugin) noexcept {
    if (OL_HANDLE_IS_NULL(plugin)) return;
    std::vector<uint64_t> markerIds;
    std::vector<uint64_t> layerIds;
    {
        std::lock_guard lock(mutex_);
        // Newest first.
        for (auto it = markers_.end(); it != markers_.begin();) {
            --it;
            if (it->plugin != plugin.value) continue;
            if (it->hostId != 0) {
                try {
                    markerIds.push_back(it->hostId);
                } catch (...) {
                }
            }
            it = markers_.erase(it);
        }
        for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
            if (it->plugin != plugin.value) continue;
            // The orphan keeps no handle: the unloaded plugin's handle is stale.
            it->handle = 0;
            it->plugin = 0;
            it->visible = 0;
            if (it->hostId != 0) {
                try {
                    layerIds.push_back(it->hostId);
                } catch (...) {
                }
            }
        }
        // An orphan the host never saw has nothing to keep.
        std::erase_if(layers_, [](const Layer& l) { return l.plugin == 0 && l.hostId == 0; });
    }
    const BackendRef be = view_.Backend();
    if (auto remove = OL_WV_SLOT(be, removeMarker)) {
        for (uint64_t id : markerIds) (void)remove(id, be.userData);
    }
    if (auto vis = OL_WV_SLOT(be, setLayerVisible)) {
        for (uint64_t id : layerIds) (void)vis(id, 0, be.userData);
    }
}

// ---- State and limits --------------------------------------------------

ol_result AutomapService::GetState(ol_plugin /*self*/, ol_automap_state* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!world_view::OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    const BackendRef be = view_.Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getAutomapState);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    ol_automap_state full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    const int32_t rc = get(&full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = static_cast<uint32_t>(sizeof(full));
    full.open = full.open != 0 ? 1u : 0u;
    if (full.open == 0) full.mode = 0; // no mode while closed
    if (!std::isfinite(full.zoom)) full.zoom = 0.0f;
    full.reserved = 0;
    world_view::CopyOut(out, full);
    return OL_OK;
}

uint32_t AutomapService::MarkerCapacity(const BackendRef& be) const noexcept {
    if (auto get = OL_WV_SLOT(be, getLimits)) {
        ol_automap_limits l{};
        l.structSize = static_cast<uint32_t>(sizeof(l));
        if (get(&l, be.userData) == OL_OK && l.markerCapacity != 0) return l.markerCapacity;
    }
    return kDefaultMarkerCapacity;
}

ol_result AutomapService::GetLimits(ol_plugin /*self*/, ol_automap_limits* out) noexcept {
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    if (!world_view::OutSizeOk(out)) return OL_ERR_BAD_STRUCT_SIZE;
    const BackendRef be = view_.Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto get = OL_WV_SLOT(be, getLimits);
    if (get == nullptr) return OL_ERR_UNSUPPORTED;
    ol_automap_limits full{};
    full.structSize = static_cast<uint32_t>(sizeof(full));
    const int32_t rc = get(&full, be.userData);
    if (rc != OL_OK) return rc;
    full.structSize = static_cast<uint32_t>(sizeof(full));
    if (full.markerCapacity == 0) full.markerCapacity = kDefaultMarkerCapacity;
    full.reserved = 0;
    world_view::CopyOut(out, full);
    return OL_OK;
}

ol_result AutomapService::RevealArea(ol_plugin /*self*/, uint32_t areaId) noexcept {
    if (areaId == 0) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    const BackendRef be = view_.Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto reveal = OL_WV_SLOT(be, revealArea);
    if (reveal == nullptr) return OL_ERR_UNSUPPORTED;
    return reveal(areaId, be.userData);
}

// ---- Markers [LG-04] ---------------------------------------------------

ol_result AutomapService::BuildMarker(ol_plugin self, const ol_automap_marker_desc* desc,
                                      Marker& out) const noexcept {
    if (desc->structSize < OL_AUTOMAP_MARKER_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    ol_automap_marker_desc d{};
    const uint32_t n = desc->structSize < sizeof(d) ? desc->structSize : static_cast<uint32_t>(sizeof(d));
    std::memcpy(&d, desc, n);
    d.structSize = static_cast<uint32_t>(sizeof(d));

    if ((d.flags & ~kKnownMarkerFlags) != 0) return OL_ERR_INVALID_ARG;
    if ((d.flags & OL_MARKER_FLAG_MINIMAP_ONLY) != 0 && (d.flags & OL_MARKER_FLAG_FULL_ONLY) != 0)
        return OL_ERR_INVALID_ARG;
    if (d.shape < OL_MARKER_DOT || d.shape > OL_MARKER_TEXT) return OL_ERR_INVALID_ARG;
    if (d.shape == OL_MARKER_TEXT && d.label == nullptr) return OL_ERR_INVALID_ARG;
    if (d.size < 0) return OL_ERR_INVALID_ARG;
    if (!std::isfinite(d.minZoom) || d.minZoom < 0.0f) return OL_ERR_INVALID_ARG;

    Marker m;
    m.plugin = self.value;
    m.layer = d.layer.value;
    if ((d.flags & OL_MARKER_FLAG_FOLLOW_UNIT) != 0) {
        if (OL_HANDLE_IS_NULL(d.unit)) return OL_ERR_INVALID_ARG;
        if (!view_.UnitToRef(d.unit, &m.unitRef)) return OL_ERR_STALE_HANDLE;
    }
    if (d.shape == OL_MARKER_IMAGE) {
        if (OL_HANDLE_IS_NULL(d.image)) return OL_ERR_INVALID_ARG;
        if (!view_.ImageToHostId(d.image, &m.imageId)) return OL_ERR_STALE_HANDLE;
    }
    try {
        if (d.label != nullptr) {
            m.label = d.label; // copied: the caller's string need not outlive the call
            m.hasLabel = true;
        }
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    d.label = nullptr;
    m.desc = d;
    out = std::move(m);
    return OL_OK;
}

ol_world_view_be_marker AutomapService::ToHost(const Marker& m, uint64_t layerHostId) const noexcept {
    ol_world_view_be_marker h{};
    h.structSize = static_cast<uint32_t>(sizeof(h));
    h.flags = m.desc.flags;
    h.shape = m.desc.shape;
    h.areaId = m.desc.areaId;
    h.world = m.desc.world;
    h.toward = m.desc.toward;
    h.unit = m.unitRef;
    h.imageId = m.imageId;
    h.layerId = layerHostId;
    h.color = m.desc.color;
    h.size = m.desc.size;
    h.label = m.hasLabel ? m.label.c_str() : nullptr;
    h.minZoom = m.desc.minZoom;
    h.zOrder = m.desc.zOrder;
    return h;
}

uint64_t AutomapService::LayerHostIdLocked(uint64_t layerHandle) const noexcept {
    if (layerHandle == 0) return 0;
    for (const auto& l : layers_) {
        if (l.handle == layerHandle) return l.hostId;
    }
    return 0;
}

ol_result AutomapService::AddMarker(ol_plugin self, const ol_automap_marker_desc* desc,
                                    ol_automap_marker* outMarker) noexcept {
    if (OL_HANDLE_IS_NULL(self) || desc == nullptr || outMarker == nullptr) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    Marker m;
    ol_result rc = BuildMarker(self, desc, m);
    if (rc != OL_OK) return rc;

    const BackendRef be = view_.Backend();
    auto add = OL_WV_SLOT(be, addMarker);
    if (be && add == nullptr) return OL_ERR_UNSUPPORTED;
    const uint32_t capacity = be ? MarkerCapacity(be) : kDefaultMarkerCapacity;

    uint64_t layerHost = 0;
    {
        std::lock_guard lock(mutex_);
        if (m.layer != 0) {
            auto it = std::find_if(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.handle == m.layer; });
            if (it == layers_.end() || it->plugin == 0) return OL_ERR_STALE_HANDLE;
            if (it->plugin != self.value) return OL_ERR_DENIED;
            layerHost = it->hostId;
        }
        const auto mine =
            std::count_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.plugin == self.value; });
        if (static_cast<uint32_t>(mine) >= capacity) return OL_ERR_LIMIT;
        m.handle = nextMarker_++;
        try {
            markers_.push_back(m);
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
    }

    if (add != nullptr) {
        const ol_world_view_be_marker hm = ToHost(m, layerHost);
        uint64_t hostId = 0;
        const int32_t hrc = add(&hm, &hostId, be.userData);
        bool kept = false;
        {
            std::lock_guard lock(mutex_);
            auto it = std::find_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.handle == m.handle; });
            if (it != markers_.end()) {
                if (hrc != OL_OK) {
                    markers_.erase(it);
                } else {
                    it->hostId = hostId;
                    kept = true;
                }
            }
        }
        if (hrc != OL_OK) return hrc;
        if (!kept) {
            // Removed while the host was adding it (an unload from a callback).
            if (auto remove = OL_WV_SLOT(be, removeMarker)) (void)remove(hostId, be.userData);
            return OL_ERR_STALE_HANDLE;
        }
    }
    outMarker->value = m.handle;
    return OL_OK;
}

ol_result AutomapService::UpdateMarker(ol_plugin self, ol_automap_marker marker,
                                       const ol_automap_marker_desc* desc) noexcept {
    if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(marker) || desc == nullptr) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.handle == marker.value; });
        if (it == markers_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
    }
    Marker m;
    ol_result rc = BuildMarker(self, desc, m);
    if (rc != OL_OK) return rc;

    const BackendRef be = view_.Backend();
    auto update = OL_WV_SLOT(be, updateMarker);
    if (be && update == nullptr) return OL_ERR_UNSUPPORTED;

    uint64_t hostId = 0;
    uint64_t layerHost = 0;
    {
        std::lock_guard lock(mutex_);
        if (m.layer != 0) {
            auto lt = std::find_if(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.handle == m.layer; });
            if (lt == layers_.end() || lt->plugin == 0) return OL_ERR_STALE_HANDLE;
            if (lt->plugin != self.value) return OL_ERR_DENIED;
            layerHost = lt->hostId;
        }
        auto it = std::find_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.handle == marker.value; });
        if (it == markers_.end()) return OL_ERR_STALE_HANDLE;
        hostId = it->hostId;
    }
    m.handle = marker.value;
    if (update != nullptr && hostId != 0) {
        const ol_world_view_be_marker hm = ToHost(m, layerHost);
        const int32_t hrc = update(hostId, &hm, be.userData);
        if (hrc != OL_OK) return hrc;
    }
    std::lock_guard lock(mutex_);
    auto it = std::find_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.handle == marker.value; });
    if (it == markers_.end()) return OL_ERR_STALE_HANDLE;
    m.hostId = it->hostId;
    try {
        *it = std::move(m);
    } catch (...) {
        return OL_ERR_INTERNAL;
    }
    return OL_OK;
}

ol_result AutomapService::RemoveMarker(ol_plugin self, ol_automap_marker marker) noexcept {
    if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(marker)) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    uint64_t hostId = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(markers_.begin(), markers_.end(), [&](const Marker& r) { return r.handle == marker.value; });
        if (it == markers_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        hostId = it->hostId;
        markers_.erase(it);
    }
    const BackendRef be = view_.Backend();
    if (hostId != 0) {
        if (auto remove = OL_WV_SLOT(be, removeMarker)) (void)remove(hostId, be.userData);
    }
    return OL_OK;
}

// ---- Providers [LG-04, LG-07] ------------------------------------------

ol_result AutomapService::AddHeaderProvider(ol_plugin self, int32_t priority, ol_automap_header_fn callback,
                                            void* userData, ol_view_hook* outHook) noexcept {
    return view_.AddHook(self, HookKind::AutomapHeader, priority, reinterpret_cast<void (*)(void)>(callback),
                         userData, outHook);
}

ol_result AutomapService::AddTerrorLabelProvider(ol_plugin self, int32_t priority, ol_terror_label_fn callback,
                                                 void* userData, ol_view_hook* outHook) noexcept {
    return view_.AddHook(self, HookKind::TerrorLabel, priority, reinterpret_cast<void (*)(void)>(callback),
                         userData, outHook);
}

ol_result AutomapService::RemoveHook(ol_plugin self, ol_view_hook hook) noexcept {
    return view_.RemoveHook(self, hook, world_view::kAutomapHookKinds);
}

// ---- Layers [LG-06] ----------------------------------------------------

ol_result AutomapService::RegisterLayer(ol_plugin self, const ol_automap_layer_desc* desc,
                                        ol_automap_layer* outLayer) noexcept {
    if (OL_HANDLE_IS_NULL(self) || desc == nullptr || outLayer == nullptr) return OL_ERR_INVALID_ARG;
    if (desc->structSize < OL_AUTOMAP_LAYER_DESC_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    if (desc->name == nullptr || desc->name[0] == '\0') return OL_ERR_INVALID_ARG;
    if ((desc->flags & ~kKnownLayerFlags) != 0) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;

    const BackendRef be = view_.Backend();
    auto reg = OL_WV_SLOT(be, registerLayer);
    if (be && reg == nullptr) return OL_ERR_UNSUPPORTED;

    Layer rec;
    uint64_t adoptedHost = 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.name == desc->name; });
        if (it != layers_.end() && it->plugin != 0) return OL_ERR_CONFLICT;
        try {
            if (it != layers_.end()) {
                // Adopt the hidden layer an unloaded plugin left with the host.
                it->handle = nextLayer_++;
                it->plugin = self.value;
                it->flags = desc->flags;
                it->hasLabel = desc->label != nullptr;
                it->label = desc->label != nullptr ? desc->label : "";
                it->visible = 1;
                adoptedHost = it->hostId;
                rec = *it;
            } else {
                rec.handle = nextLayer_++;
                rec.plugin = self.value;
                rec.flags = desc->flags;
                rec.name = desc->name;
                rec.hasLabel = desc->label != nullptr;
                rec.label = desc->label != nullptr ? desc->label : "";
                layers_.push_back(rec);
            }
        } catch (...) {
            return OL_ERR_INTERNAL;
        }
    }

    if (adoptedHost != 0) {
        if (auto vis = OL_WV_SLOT(be, setLayerVisible)) (void)vis(adoptedHost, 1, be.userData);
    } else if (reg != nullptr) {
        ol_automap_layer_desc d{};
        d.structSize = static_cast<uint32_t>(sizeof(d));
        d.flags = rec.flags;
        d.name = rec.name.c_str();
        d.label = rec.hasLabel ? rec.label.c_str() : nullptr;
        uint64_t hostId = 0;
        const int32_t hrc = reg(&d, &hostId, be.userData);
        std::lock_guard lock(mutex_);
        auto it = std::find_if(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.handle == rec.handle; });
        if (hrc != OL_OK) {
            if (it != layers_.end()) layers_.erase(it);
            return hrc;
        }
        if (it == layers_.end()) return OL_ERR_STALE_HANDLE;
        it->hostId = hostId;
    }
    outLayer->value = rec.handle;
    return OL_OK;
}

ol_result AutomapService::SetLayerVisible(ol_plugin self, ol_automap_layer layer, int32_t visible) noexcept {
    if (OL_HANDLE_IS_NULL(self) || OL_HANDLE_IS_NULL(layer)) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    const BackendRef be = view_.Backend();
    auto vis = OL_WV_SLOT(be, setLayerVisible);
    if (be && vis == nullptr) return OL_ERR_UNSUPPORTED;
    uint64_t hostId = 0;
    const int32_t v = visible != 0 ? 1 : 0;
    {
        std::lock_guard lock(mutex_);
        auto it = std::find_if(layers_.begin(), layers_.end(), [&](const Layer& l) { return l.handle == layer.value; });
        if (it == layers_.end()) return OL_ERR_STALE_HANDLE;
        if (it->plugin != self.value) return OL_ERR_DENIED;
        it->visible = v;
        hostId = it->hostId;
    }
    if (vis != nullptr && hostId != 0) return vis(hostId, v, be.userData);
    return OL_OK;
}

// ---- Terror zones [LG-07] and waypoints [UI-16] ------------------------

ol_result AutomapService::EnumTerrorZones(ol_plugin /*self*/, uint32_t* out, uint32_t capacity,
                                          uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (capacity != 0 && out == nullptr) return OL_ERR_INVALID_ARG;
    const BackendRef be = view_.Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto en = OL_WV_SLOT(be, enumTerrorZones);
    if (en == nullptr) return OL_ERR_UNSUPPORTED;
    std::vector<uint32_t> all;
    const ol_result rc = world_view::FetchArray<uint32_t>(
        [&](uint32_t* buf, uint32_t cap, uint32_t* count) { return en(buf, cap, count, be.userData); }, all);
    if (rc != OL_OK) return rc;
    return world_view::CopyOutValues(all, out, capacity, outCount);
}

ol_result AutomapService::EnumWaypoints(ol_plugin /*self*/, ol_waypoint_entry* out, uint32_t capacity,
                                        uint32_t* outCount) noexcept {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (capacity != 0 && out == nullptr) return OL_ERR_INVALID_ARG;
    if (!view_.OnUiThread()) return OL_ERR_WRONG_THREAD;
    const BackendRef be = view_.Backend();
    if (!be) return OL_ERR_UNAVAILABLE;
    auto en = OL_WV_SLOT(be, enumWaypoints);
    if (en == nullptr) return OL_ERR_UNSUPPORTED;
    std::vector<ol_waypoint_entry> all;
    const ol_result rc = world_view::FetchArray<ol_waypoint_entry>(
        [&](ol_waypoint_entry* buf, uint32_t cap, uint32_t* count) { return en(buf, cap, count, be.userData); },
        all);
    if (rc != OL_OK) return rc;
    // Act order, then position in the act tab, whatever order the host used.
    std::stable_sort(all.begin(), all.end(), [](const ol_waypoint_entry& a, const ol_waypoint_entry& b) {
        if (a.act != b.act) return a.act < b.act;
        return a.index < b.index;
    });
    for (auto& e : all) {
        e.known = e.known != 0 ? 1u : 0u;
        e.reserved = 0;
    }
    return world_view::CopyOutStructs(all, out, capacity, outCount);
}

// ---- Diagnostics -------------------------------------------------------

size_t AutomapService::MarkerCount() const noexcept {
    std::lock_guard lock(mutex_);
    return markers_.size();
}

size_t AutomapService::LayerCount() const noexcept {
    std::lock_guard lock(mutex_);
    return layers_.size();
}

uint64_t AutomapService::MarkerHostId(ol_automap_marker marker) const noexcept {
    std::lock_guard lock(mutex_);
    for (const auto& m : markers_) {
        if (m.handle == marker.value) return m.hostId;
    }
    return 0;
}

uint64_t AutomapService::LayerHostId(ol_automap_layer layer) const noexcept {
    std::lock_guard lock(mutex_);
    return LayerHostIdLocked(layer.value);
}

} // namespace openloader::automap
