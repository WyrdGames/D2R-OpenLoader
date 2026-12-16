// Seam contract tests for Sm-MVP. Portable C++20, no OS calls, no image.
// Each test names the contract or gap ID it pins. Build on any platform:
//   g++ -std=c++20 -Isdk/include -Icore/include -Icore/compose
//       core/compose/seam_tests/seam_contract_tests.cpp -pthread
// Under CMake (Windows / msvc-wine) it is the SEAM-labelled ctest
// `seam.contract`.

#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>

#include <openloader_internal/attach_contract.h>
#include <openloader_internal/compat_adapter.h>
#include <openloader_internal/hook_service.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/registry.h>
#include <openloader_internal/thread_queue.h>

#include "compose.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

using namespace openloader::internal;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
        }                                                                              \
    } while (0)

struct TestCase {
    const char* name;
    void (*fn)();
};

// A host's v1 input, valid by default.
struct HostInput {
    std::array<unsigned char, 4096> image{}; // all zero: no PE header at all
    ol_host_attach_info info{};
    ol_host_services services{};
    ol_core_callbacks callbacks{};

    HostInput() {
        info.structSize = OL_HOST_ATTACH_INFO_V1_SIZE;
        info.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION;
        info.moduleBase = image.data();
        info.moduleSize = image.size();
        info.imageKey = "fakegame-phase0-x64";
        info.manifestPath = "manifests/fakegame";
        info.configPath = nullptr;
        info.pluginDir = "";
        info.imageHash = nullptr;
        services.structSize = OL_HOST_SERVICES_V1_SIZE;
        callbacks.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    }

    int32_t check() const { return checkAttachInputs(&info, &services, &callbacks).status; }
};

constexpr const char* kHashA = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr const char* kHashB = "f123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// ---- Freeze item 1: structSize growth ----------------------------------------

void structSizeGrowth() {
    static_assert(OL_HOST_ATTACH_INFO_V1_SIZE <= sizeof(ol_host_attach_info));
    static_assert(OL_HOST_SERVICES_V1_SIZE <= sizeof(ol_host_services));
    static_assert(OL_CORE_CALLBACKS_V1_SIZE <= sizeof(ol_core_callbacks));
    static_assert(offsetof(ol_host_attach_info, structSize) == 0);
    static_assert(offsetof(ol_host_services, structSize) == 0);
    static_assert(offsetof(ol_core_callbacks, structSize) == 0);
    constexpr size_t kPtr = sizeof(void*);
    static_assert(offsetof(ol_core_callbacks, tcpenvDeliverClientManifest) ==
                  offsetof(ol_core_callbacks, onPanelSetControllerRouteActive) + kPtr);
    static_assert(offsetof(ol_core_callbacks, tcpenvClassifyOutgoing) == offsetof(ol_core_callbacks, tcpenvDeliverClientManifest) + kPtr);
    static_assert(offsetof(ol_core_callbacks, tcpenvAdmit) == offsetof(ol_core_callbacks, tcpenvClassifyOutgoing) + kPtr);
    static_assert(offsetof(ol_core_callbacks, tcpenvIsAdmitted) == offsetof(ol_core_callbacks, tcpenvAdmit) + kPtr);
    static_assert(offsetof(ol_core_callbacks, tcpenvForgetClient) == offsetof(ol_core_callbacks, tcpenvIsAdmitted) + kPtr);
    static_assert(offsetof(ol_core_callbacks, tcpenvReset) == offsetof(ol_core_callbacks, tcpenvForgetClient) + kPtr);
    static_assert(offsetof(ol_core_callbacks, isCustomTownLevel) == offsetof(ol_core_callbacks, tcpenvReset) + kPtr);
    static_assert(sizeof(ol_core_callbacks) == offsetof(ol_core_callbacks, isCustomTownLevel) + kPtr);
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
    static_assert(sizeof(ol_core_callbacks) == 424u);
    static_assert(OL_HOST_ATTACH_INFO_V1_SIZE == 64u);
    static_assert(offsetof(ol_host_attach_info, gameVersion) == OL_HOST_ATTACH_INFO_V1_SIZE);
    static_assert(offsetof(ol_host_attach_info, gameBuild) == 72u);
    static_assert(offsetof(ol_host_attach_info, dataBuildNumber) == 80u);
    static_assert(offsetof(ol_host_attach_info, launchPlatform) == 84u);
    static_assert(offsetof(ol_host_attach_info, runtimeFlags) == 88u);
    static_assert(offsetof(ol_host_attach_info, reserved0) == 92u);
    static_assert(offsetof(ol_host_attach_info, manifestBuffers) == 96u);
    static_assert(offsetof(ol_host_attach_info, manifestBufferCount) == 104u);
    static_assert(offsetof(ol_host_attach_info, reserved1) == 108u);
    static_assert(offsetof(ol_host_attach_info, sessionPolicy) == 112u);
    static_assert(sizeof(ol_host_attach_info) == 120u);
    static_assert(offsetof(ol_host_manifest_buffer, name) == 0u);
    static_assert(offsetof(ol_host_manifest_buffer, bytes) == 8u);
    static_assert(offsetof(ol_host_manifest_buffer, byteLength) == 16u);
    static_assert(sizeof(ol_host_manifest_buffer) == 24u);
#endif

    HostInput ok;
    CHECK(ok.check() == OL_OK);

    // Older/smaller structs are refused, each one on its own.
    HostInput small1;
    small1.info.structSize = OL_HOST_ATTACH_INFO_V1_SIZE - 8u; // the pre-v1 draft size
    CHECK(small1.check() == OL_ERR_BAD_STRUCT_SIZE);
    HostInput small2;
    small2.services.structSize = 4u;
    CHECK(small2.check() == OL_ERR_BAD_STRUCT_SIZE);
    HostInput small3;
    small3.callbacks.structSize = 0u;
    CHECK(small3.check() == OL_ERR_BAD_STRUCT_SIZE);

    // Appended host-info fields are optional: v1, a partial tail and the full struct are all accepted.
    constexpr size_t kPartialInfo = offsetof(ol_host_attach_info, gameBuild) + sizeof(const char*);
    constexpr size_t kPreBufferInfo = offsetof(ol_host_attach_info, manifestBuffers);
    constexpr size_t kPrePolicyInfo = offsetof(ol_host_attach_info, sessionPolicy);
    for (const size_t size :
         {size_t{OL_HOST_ATTACH_INFO_V1_SIZE}, kPartialInfo, kPreBufferInfo, kPrePolicyInfo, sizeof(ol_host_attach_info)}) {
        HostInput input;
        input.info.structSize = static_cast<uint32_t>(size);
        CHECK(input.check() == OL_OK);
        CHECK(OL_STRUCT_HAS_FIELD(&input.info, ol_host_attach_info, gameVersion) == (size >= kPartialInfo));
        CHECK(OL_STRUCT_HAS_FIELD(&input.info, ol_host_attach_info, dataBuildNumber) == (size >= kPreBufferInfo));
        CHECK(OL_STRUCT_HAS_FIELD(&input.info, ol_host_attach_info, manifestBuffers) == (size >= kPrePolicyInfo));
        CHECK(OL_STRUCT_HAS_FIELD(&input.info, ol_host_attach_info, sessionPolicy) ==
              (size == sizeof(ol_host_attach_info)));
    }

    // reserved0 must be 0 when included in structSize, and ignored when structSize stops before it.
    {
        HostInput badReserved;
        badReserved.info.structSize = sizeof(ol_host_attach_info);
        badReserved.info.reserved0 = 1u;
        CHECK(badReserved.check() == OL_ERR_INVALID_ARG);
        HostInput shortReserved;
        shortReserved.info.structSize = static_cast<uint32_t>(offsetof(ol_host_attach_info, reserved0));
        shortReserved.info.reserved0 = 1u;
        CHECK(shortReserved.check() == OL_OK);
    }

    // A newer host with larger structs works.
    struct GrownInfo { ol_host_attach_info v1; const char* futureField; } grownInfo{};
    struct GrownServices { ol_host_services v1; void* futureBackend; } grownServices{};
    struct GrownCallbacks { ol_core_callbacks v1; void* futureCallback; } grownCallbacks{};
    HostInput base;
    grownInfo.v1 = base.info;
    grownInfo.v1.structSize = sizeof(GrownInfo);
    grownInfo.futureField = "ignored";
    grownServices.v1 = base.services;
    grownServices.v1.structSize = sizeof(GrownServices);
    grownServices.futureBackend = &grownServices;
    grownCallbacks.v1.structSize = sizeof(GrownCallbacks);
    grownCallbacks.futureCallback = &grownCallbacks;
    CHECK(checkAttachInputs(&grownInfo.v1, &grownServices.v1, &grownCallbacks.v1).status == OL_OK);

    // The core copies only what it knows; a missing tail is absent.
    const ol_host_services snap = snapshotServices(grownServices.v1);
    CHECK(snap.structSize == sizeof(ol_host_services));
    ol_host_services shortHost{};
    shortHost.structSize = OL_HOST_SERVICES_V1_SIZE;
    CHECK(OL_STRUCT_HAS_FIELD(&shortHost, ol_host_services, vfsRead));
    shortHost.structSize = OL_HOST_SERVICES_V1_SIZE - static_cast<uint32_t>(sizeof(void*));
    CHECK(!OL_STRUCT_HAS_FIELD(&shortHost, ol_host_services, vfsRead));

    // Whole fields only: a structSize that cuts into a field never copies part of it.
    ol_host_services cut = base.services;
    cut.logSink = [](int32_t, const char*, const char*, void*) {};
    cut.vfsRead = [](const char*, void*, size_t, size_t*, void*) -> int32_t { return OL_OK; };
    cut.structSize = OL_HOST_SERVICES_V1_SIZE - 3u; // ends inside vfsRead
    const ol_host_services cutSnap = snapshotServices(cut);
    CHECK(cutSnap.logSink == cut.logSink && cutSnap.vfsRead == nullptr);
    CHECK(cutSnap.structSize == offsetof(ol_host_services, postToGameThread) + sizeof(void*));
    struct Raw { ol_core_callbacks cb; } partial{};
    std::memset(&partial, 0xAB, sizeof(partial));
    partial.cb.structSize = OL_CORE_CALLBACKS_V1_SIZE - 3u; // ends inside onShutdown
    ol_core_callbacks full{};
    full.onFrame = [](uint64_t) noexcept {};
    full.onShutdown = [](void) noexcept {};
    writeCallbacks(partial.cb, full);
    CHECK(partial.cb.onFrame == full.onFrame);
    CHECK(partial.cb.structSize == offsetof(ol_core_callbacks, onGameDestroy) + sizeof(void*));
    unsigned char tail[sizeof(void*)];
    std::memcpy(tail, &partial.cb.onShutdown, sizeof(tail));
    CHECK(tail[0] == 0xAB && tail[sizeof(tail) - 1] == 0xAB); // never partly written

    // Callbacks: written only where both sides fit; the host's tail untouched.
    ol_core_callbacks core{};
    core.onShutdown = [](void) noexcept {};
    core.onSavedPageLoadBegin = [](void*, void*) noexcept -> void* { return nullptr; };
    core.onSavedPagePlace = [](void*, void*, void*, void**, void**) noexcept -> int32_t { return 0; };
    core.onSavedPageLoadEnd = [](void*, int32_t) noexcept -> int32_t { return 0; };
    core.onNativePageGridDimensions = [](uint32_t*, uint32_t*) noexcept -> int32_t { return 0; };
    core.readPluginResource = [](const char*, void*, size_t, size_t*) noexcept -> int32_t { return OL_OK; };
    core.onPanelVisitChildLayouts = [](void*, uint32_t, uint8_t, ol_panel_child_layout_visitor_fn, void*) noexcept -> uint8_t { return 0u; };
    core.onKeybindEnumActions = [](void*, ol_keybind_action_visitor_fn, void*) noexcept -> uint32_t { return 0u; };
    core.onKeybindAssign = [](void*, int32_t, int32_t, uint32_t, const char**) noexcept -> uint8_t { return 0u; };
    core.onKeybindClear = [](void*, int32_t, int32_t) noexcept -> uint8_t { return 0u; };
    core.onKeybindActionName = [](void*, int32_t) noexcept -> const char* { return nullptr; };
    core.onKeybindKeyText = [](void*, int32_t, int32_t) noexcept -> const char* { return nullptr; };
    core.onKeybindIsBound = [](void*, int32_t, int32_t) noexcept -> uint8_t { return 0u; };
    core.onKeybindPanelEvent = [](void*, uint32_t, uint32_t) noexcept {};
    core.onPanelVisitControllerRoutes = [](void*, uint8_t, ol_panel_controller_route_visitor_fn, void*) noexcept -> uint8_t { return 0u; };
    core.onPanelSetControllerRouteActive = [](void*, uint8_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvDeliverClientManifest = [](void*) noexcept -> uint8_t { return 0u; };
    core.tcpenvClassifyOutgoing = [](void*, const uint8_t*, uint32_t) noexcept -> int32_t { return OL_TCPENV_OUT_FORWARD; };
    core.tcpenvAdmit = [](void*, uint32_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvIsAdmitted = [](void*, uint32_t) noexcept -> uint8_t { return 0u; };
    core.tcpenvForgetClient = [](void*, uint32_t) noexcept {};
    core.tcpenvReset = [](void*) noexcept {};
    core.isCustomTownLevel = [](uint32_t) noexcept -> uint8_t { return 0u; };
    writeCallbacks(grownCallbacks.v1, core);
    CHECK(grownCallbacks.v1.structSize == sizeof(ol_core_callbacks));
    CHECK(grownCallbacks.v1.onShutdown == core.onShutdown);
    CHECK(grownCallbacks.v1.onSavedPageLoadBegin == core.onSavedPageLoadBegin);
    CHECK(grownCallbacks.v1.onSavedPagePlace == core.onSavedPagePlace);
    CHECK(grownCallbacks.v1.onSavedPageLoadEnd == core.onSavedPageLoadEnd);
    CHECK(grownCallbacks.v1.onNativePageGridDimensions == core.onNativePageGridDimensions);
    CHECK(grownCallbacks.v1.readPluginResource == core.readPluginResource);
    CHECK(grownCallbacks.v1.onPanelVisitChildLayouts == core.onPanelVisitChildLayouts);
    CHECK(grownCallbacks.v1.onKeybindEnumActions == core.onKeybindEnumActions);
    CHECK(grownCallbacks.v1.onKeybindAssign == core.onKeybindAssign);
    CHECK(grownCallbacks.v1.onKeybindClear == core.onKeybindClear);
    CHECK(grownCallbacks.v1.onKeybindActionName == core.onKeybindActionName);
    CHECK(grownCallbacks.v1.onKeybindKeyText == core.onKeybindKeyText);
    CHECK(grownCallbacks.v1.onKeybindIsBound == core.onKeybindIsBound);
    CHECK(grownCallbacks.v1.onKeybindPanelEvent == core.onKeybindPanelEvent);
    CHECK(grownCallbacks.v1.onPanelVisitControllerRoutes == core.onPanelVisitControllerRoutes);
    CHECK(grownCallbacks.v1.onPanelSetControllerRouteActive == core.onPanelSetControllerRouteActive);
    CHECK(grownCallbacks.v1.tcpenvDeliverClientManifest == core.tcpenvDeliverClientManifest);
    CHECK(grownCallbacks.v1.tcpenvClassifyOutgoing == core.tcpenvClassifyOutgoing);
    CHECK(grownCallbacks.v1.tcpenvAdmit == core.tcpenvAdmit);
    CHECK(grownCallbacks.v1.tcpenvIsAdmitted == core.tcpenvIsAdmitted);
    CHECK(grownCallbacks.v1.tcpenvForgetClient == core.tcpenvForgetClient);
    CHECK(grownCallbacks.v1.tcpenvReset == core.tcpenvReset);
    CHECK(grownCallbacks.v1.isCustomTownLevel == core.isCustomTownLevel);
    CHECK(grownCallbacks.futureCallback == &grownCallbacks);

    // A host built before the tcpenv callbacks keeps its tail untouched.
    ol_core_callbacks preTcpEnv{};
    std::memset(&preTcpEnv, 0xEF, sizeof(preTcpEnv));
    preTcpEnv.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, tcpenvDeliverClientManifest));
    writeCallbacks(preTcpEnv, core);
    CHECK(preTcpEnv.structSize == offsetof(ol_core_callbacks, tcpenvDeliverClientManifest));
    CHECK(preTcpEnv.onPanelSetControllerRouteActive == core.onPanelSetControllerRouteActive);
    CHECK(!OL_STRUCT_HAS_FIELD(&preTcpEnv, ol_core_callbacks, tcpenvDeliverClientManifest));
    unsigned char tcpEnvTail[sizeof(ol_core_callbacks) - offsetof(ol_core_callbacks, tcpenvDeliverClientManifest)];
    std::memcpy(tcpEnvTail, &preTcpEnv.tcpenvDeliverClientManifest, sizeof(tcpEnvTail));
    for (unsigned char b : tcpEnvTail) {
        CHECK(b == 0xEF);
    }

    // readPluginResource is omitted cleanly when structSize stops before it.
    ol_core_callbacks preResource{};
    std::memset(&preResource, 0xCD, sizeof(preResource));
    preResource.structSize = static_cast<uint32_t>(offsetof(ol_core_callbacks, readPluginResource));
    writeCallbacks(preResource, core);
    CHECK(preResource.structSize == offsetof(ol_core_callbacks, readPluginResource));
    CHECK(preResource.onShutdown == core.onShutdown);
    unsigned char untouched[sizeof(ol_read_plugin_resource_cb)];
    std::memcpy(untouched, &preResource.readPluginResource, sizeof(untouched));
    CHECK(untouched[0] == 0xCD && untouched[sizeof(untouched) - 1] == 0xCD);

    // On error every callback the host sees is null; structSize is kept.
    ol_core_callbacks dirty{};
    dirty.structSize = sizeof(ol_core_callbacks);
    dirty.onFrame = [](uint64_t) noexcept {};
    dirty.onSavedPageLoadBegin = core.onSavedPageLoadBegin;
    dirty.onSavedPagePlace = core.onSavedPagePlace;
    dirty.onSavedPageLoadEnd = core.onSavedPageLoadEnd;
    dirty.onNativePageGridDimensions = core.onNativePageGridDimensions;
    dirty.readPluginResource = core.readPluginResource;
    dirty.onPanelVisitChildLayouts = core.onPanelVisitChildLayouts;
    dirty.onKeybindPanelEvent = core.onKeybindPanelEvent;
    dirty.onPanelVisitControllerRoutes = core.onPanelVisitControllerRoutes;
    dirty.onPanelSetControllerRouteActive = core.onPanelSetControllerRouteActive;
    dirty.tcpenvAdmit = core.tcpenvAdmit;
    dirty.tcpenvReset = core.tcpenvReset;
    dirty.isCustomTownLevel = core.isCustomTownLevel;
    clearCallbacks(&dirty);
    CHECK(dirty.onFrame == nullptr && dirty.onSavedPageLoadBegin == nullptr && dirty.onSavedPagePlace == nullptr &&
          dirty.onSavedPageLoadEnd == nullptr && dirty.onNativePageGridDimensions == nullptr &&
          dirty.readPluginResource == nullptr && dirty.onPanelVisitChildLayouts == nullptr &&
          dirty.onKeybindPanelEvent == nullptr && dirty.onPanelVisitControllerRoutes == nullptr &&
          dirty.onPanelSetControllerRouteActive == nullptr && dirty.tcpenvAdmit == nullptr &&
          dirty.tcpenvReset == nullptr && dirty.isCustomTownLevel == nullptr && dirty.structSize == sizeof(ol_core_callbacks));
    ol_core_callbacks dirtyV1{};
    dirtyV1.structSize = OL_CORE_CALLBACKS_V1_SIZE;
    dirtyV1.onFrame = [](uint64_t) noexcept {};
    dirtyV1.readPluginResource = core.readPluginResource;
    clearCallbacks(&dirtyV1);
    CHECK(dirtyV1.onFrame == nullptr && dirtyV1.structSize == OL_CORE_CALLBACKS_V1_SIZE);
    CHECK(dirtyV1.readPluginResource == core.readPluginResource);
    clearCallbacks(nullptr);
}

// ---- Freeze item 2: no exception crosses the C ABI ----------------------------

void noExceptionsAcrossAbi() {
    static_assert(noexcept(ol_host_get_interface_version()));
    static_assert(noexcept(ol_host_attach(nullptr, nullptr, nullptr)));
    static_assert(noexcept(ol_host_detach()));
    static_assert(noexcept(ol_host_get_stats(nullptr)));
    static_assert(std::is_nothrow_invocable_v<ol_frame_cb, uint64_t>);
    static_assert(std::is_nothrow_invocable_v<ol_ui_frame_cb, uint64_t>);
    static_assert(std::is_nothrow_invocable_v<ol_game_lifecycle_cb, uint32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_shutdown_cb>);
    static_assert(std::is_nothrow_invocable_v<ol_saved_page_load_begin_cb, void*, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_saved_page_place_cb, void*, void*, void*, void**, void**>);
    static_assert(std::is_nothrow_invocable_v<ol_saved_page_load_end_cb, void*, int32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_native_page_grid_dimensions_cb, uint32_t*, uint32_t*>);
    static_assert(std::is_nothrow_invocable_v<ol_read_plugin_resource_cb, const char*, void*, size_t, size_t*>);
    static_assert(std::is_nothrow_invocable_v<ol_panel_visit_child_layouts_cb, void*, uint32_t, uint8_t, ol_panel_child_layout_visitor_fn, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_enum_actions_cb, void*, ol_keybind_action_visitor_fn, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_assign_cb, void*, int32_t, int32_t, uint32_t, const char**>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_clear_cb, void*, int32_t, int32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_action_name_cb, void*, int32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_key_text_cb, void*, int32_t, int32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_is_bound_cb, void*, int32_t, int32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_keybind_panel_event_cb, void*, uint32_t, uint32_t>);
    static_assert(std::is_nothrow_invocable_v<ol_panel_visit_controller_routes_cb, void*, uint8_t, ol_panel_controller_route_visitor_fn, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_panel_set_controller_route_active_cb, void*, uint8_t>);
    static_assert(offsetof(ol_panel_controller_route, structSize) == 0);
    GameEventSink defaultSink;
    static_assert(noexcept(defaultSink.onPanelVisitControllerRoutes(false, nullptr, nullptr)));
    static_assert(noexcept(defaultSink.onPanelSetControllerRouteActive(false)));
    int visitorCalls = 0;
    auto routeVisitor = [](const ol_panel_controller_route*, void* userData) {
        ++(*static_cast<int*>(userData));
    };
    CHECK(!defaultSink.onPanelVisitControllerRoutes(false, nullptr, nullptr));
    CHECK(!defaultSink.onPanelVisitControllerRoutes(true, nullptr, nullptr));
    CHECK(!defaultSink.onPanelVisitControllerRoutes(false, routeVisitor, &visitorCalls));
    CHECK(!defaultSink.onPanelVisitControllerRoutes(true, routeVisitor, &visitorCalls));
    CHECK(visitorCalls == 0);
    CHECK(!defaultSink.onPanelSetControllerRouteActive(false));
    CHECK(!defaultSink.onPanelSetControllerRouteActive(true));
    static_assert(std::is_nothrow_invocable_v<ol_task_fn, void*>);
    static_assert(std::is_nothrow_invocable_v<ol_host_attach_fn, const ol_host_attach_info*,
                                              const ol_host_services*, ol_core_callbacks*>);
    static_assert(std::is_nothrow_invocable_v<ol_host_detach_fn>);
    static_assert(std::is_nothrow_invocable_v<ol_host_get_interface_version_fn>);
    static_assert(std::is_nothrow_invocable_v<compat::UnsupportedLogFn, void*, const char*>);
    static_assert(std::is_nothrow_invocable_v<TaskFn, void*, TaskDisposition>);
    static_assert(std::is_nothrow_invocable_v<openloader::compose::ComposeFn, openloader::compose::ComposeContext&>);
    CHECK(true);
}

// ---- Freeze item 3: no PE header requirement ----------------------------------

void noPeHeaderRequired() {
    HostInput input; // image is all zero bytes: no MZ, no PE
    CHECK(input.check() == OL_OK);
    // Bounds come from moduleSize only.
    CHECK(entryInBounds(0, 16, input.info.moduleSize));
    CHECK(entryInBounds(4096 - 8, 8, input.info.moduleSize));
    CHECK(!entryInBounds(4096 - 7, 8, input.info.moduleSize));
    CHECK(!entryInBounds(0xFFFFFFFFu, 2, 0x100000000ull)); // no 32-bit wrap
    CHECK(entryInBounds(0xFFFFFFFFu, 1, 0x100000000ull));
    CHECK(!entryInBounds(0, 0, input.info.moduleSize));
    HostInput overflow;
    overflow.info.moduleBase = reinterpret_cast<void*>(UINTPTR_MAX - 15);
    overflow.info.moduleSize = 32;
    CHECK(overflow.check() == OL_ERR_INVALID_ARG);
}

// ---- Freeze item 4 + [LH-22]: image identity -----------------------------------

void imageIdentityLh22() {
    CHECK(isValidImageHash(""));
    CHECK(isValidImageHash(kHashA));
    CHECK(!isValidImageHash("0123"));
    std::string upper(kHashA);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'f' ? char(c - 32) : c; });
    CHECK(!isValidImageHash(upper));

    HostInput none; // NULL hash
    CHECK(none.check() == OL_OK);
    HostInput empty;
    empty.info.imageHash = "";
    CHECK(empty.check() == OL_OK);
    HostInput good;
    good.info.imageHash = kHashA;
    CHECK(good.check() == OL_OK);
    HostInput bad;
    bad.info.imageHash = upper.c_str();
    CHECK(bad.check() == OL_ERR_INVALID_ARG);

    CHECK(checkImageIdentity("k", "", "k", "") == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", kHashA, "k", "") == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", kHashA, "k", kHashA) == IdentityVerdict::Match);
    CHECK(checkImageIdentity("k", "", "k", kHashA) == IdentityVerdict::HashMissing);
    CHECK(checkImageIdentity("k", kHashB, "k", kHashA) == IdentityVerdict::HashMismatch);
    CHECK(checkImageIdentity("other", kHashA, "k", kHashA) == IdentityVerdict::KeyMismatch);

    ImageIdentity id{};
    CHECK(id.manifest == ManifestState::NotLoaded && !id.hashPinned);
}

// ---- Other attach input rules ---------------------------------------------------

void attachInputRules() {
    CHECK(checkAttachInputs(nullptr, nullptr, nullptr).status == OL_ERR_INVALID_ARG);
    for (const uint32_t v : {0u, 2u, 999u}) {
        HostInput in;
        in.info.interfaceVersion = v;
        CHECK(in.check() == OL_ERR_UNSUPPORTED_VERSION);
    }
    HostInput reserved;
    reserved.services.reserved = 1;
    CHECK(reserved.check() == OL_ERR_INVALID_ARG);
    HostInput noBase;
    noBase.info.moduleBase = nullptr;
    CHECK(noBase.check() == OL_ERR_INVALID_ARG);
    HostInput noSize;
    noSize.info.moduleSize = 0;
    CHECK(noSize.check() == OL_ERR_INVALID_ARG);
    HostInput noManifest;
    noManifest.info.manifestPath = "";
    CHECK(noManifest.check() == OL_ERR_INVALID_ARG);
    for (const char* key : {"", "has space", "slash/key", "\xc3\xa9"}) {
        HostInput in;
        in.info.imageKey = key;
        CHECK(in.check() == OL_ERR_INVALID_ARG);
    }
    const std::string key64(64, 'k');
    const std::string key65(65, 'k');
    HostInput k64;
    k64.info.imageKey = key64.c_str();
    CHECK(k64.check() == OL_OK);
    HostInput k65;
    k65.info.imageKey = key65.c_str();
    CHECK(k65.check() == OL_ERR_INVALID_ARG);
    // Status values are frozen.
    static_assert(OL_OK == 0 && OL_ERR_INVALID_ARG == -1 && OL_ERR_BAD_STRUCT_SIZE == -2 &&
                  OL_ERR_UNSUPPORTED_VERSION == -3 && OL_ERR_ALREADY_ATTACHED == -4 && OL_ERR_NOT_ATTACHED == -5 &&
                  OL_ERR_INTERNAL == -6 && OL_ERR_NOT_FOUND == -7 && OL_ERR_BUFFER_TOO_SMALL == -8 &&
                  OL_ERR_UNAVAILABLE == -9);
    static_assert(OL_HOST_ATTACH_INTERFACE_VERSION == 1u);
    static_assert(OL_HOST_STATS_V1_SIZE <= sizeof(ol_host_stats));
}

// ---- Host manifest buffers ------------------------------------------------------

void manifestBufferRules() {
    const char text[] = "schema_version = 2\n";
    const ol_host_manifest_buffer good[] = {{"boot.toml", text, sizeof(text) - 1}, {"core.toml", nullptr, 0}};
    const auto with = [](const ol_host_manifest_buffer* buffers, uint32_t count, const char* path) {
        HostInput in;
        in.info.structSize = sizeof(ol_host_attach_info);
        in.info.manifestPath = path;
        in.info.manifestBuffers = buffers;
        in.info.manifestBufferCount = count;
        return in.check();
    };
    CHECK(with(good, 2, nullptr) == OL_OK);
    CHECK(with(good, 2, "") == OL_OK);
    CHECK(with(good, 2, "diagnostic/only") == OL_OK);
    CHECK(with(nullptr, 0, "manifests/fakegame") == OL_OK);
    CHECK(with(nullptr, 0, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(with(good, 0, "manifests/fakegame") == OL_ERR_INVALID_ARG);
    CHECK(with(nullptr, 2, "manifests/fakegame") == OL_ERR_INVALID_ARG);

    const ol_host_manifest_buffer bad[][2] = {
        {good[0], {nullptr, text, 1}},
        {good[0], {"", text, 1}},
        {good[0], {"core.toml", nullptr, 1}},
        {good[0], {"boot.toml", nullptr, 0}},
    };
    for (const auto& buffers : bad) {
        CHECK(with(buffers, 2, "manifests/fakegame") == OL_ERR_INVALID_ARG);
    }

    HostInput reserved;
    reserved.info.structSize = sizeof(ol_host_attach_info);
    reserved.info.reserved1 = 1u;
    CHECK(reserved.check() == OL_ERR_INVALID_ARG);
    reserved.info.structSize = static_cast<uint32_t>(offsetof(ol_host_attach_info, reserved1));
    CHECK(reserved.check() == OL_OK);

    // A struct that stops before the fields ignores them: the path rule is unchanged.
    HostInput older;
    older.info.structSize = static_cast<uint32_t>(offsetof(ol_host_attach_info, manifestBuffers));
    older.info.manifestBufferCount = 7u;
    CHECK(older.check() == OL_OK);
    older.info.manifestPath = nullptr;
    older.info.manifestBuffers = good;
    CHECK(older.check() == OL_ERR_INVALID_ARG);

    // A struct that cuts the pair never falls back to the path.
    HostInput cut;
    cut.info.structSize = static_cast<uint32_t>(offsetof(ol_host_attach_info, manifestBufferCount));
    cut.info.manifestBuffers = good;
    cut.info.manifestBufferCount = 2u;
    CHECK(cut.check() == OL_ERR_INVALID_ARG);
}

void sessionPolicyRules() {
    const auto withPolicy = [](const ol_session_policy* policy,
                               uint32_t infoSize = static_cast<uint32_t>(sizeof(ol_host_attach_info))) {
        HostInput in;
        in.info.structSize = infoSize;
        in.info.sessionPolicy = policy;
        return in.check();
    };

    CHECK(withPolicy(nullptr) == OL_OK);

    const ol_session_policy spAllowed{
        OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_SINGLE_PLAYER, 1u, 0u, {0u, 0u}, OL_POLICY_ALLOW_ALL_DEV};
    const ol_session_policy spDenied{
        OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_SINGLE_PLAYER, 0u, 0u, {0u, 0u}, 0u};
    const ol_session_policy lanHost{
        OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_LAN_HOST, 1u, 0u, {0u, 0u}, OL_POLICY_ALLOW_CONSOLE_EXEC};
    const ol_session_policy serverDenied{
        OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_SERVER_MANAGED, 0u, 1u, {0u, 0u}, 0u};
    const ol_session_policy serverAllowed{
        OL_SESSION_POLICY_V1_SIZE, OL_SESSION_MODE_SERVER_MANAGED, 1u, 1u, {0u, 0u},
        OL_POLICY_ALLOW_DEBUG_MODE | OL_POLICY_ALLOW_DEV_PLUGINS};
    CHECK(withPolicy(&spAllowed) == OL_OK);
    CHECK(withPolicy(&spDenied) == OL_OK);
    CHECK(withPolicy(&lanHost) == OL_OK);
    CHECK(withPolicy(&serverDenied) == OL_OK);
    CHECK(withPolicy(&serverAllowed) == OL_OK);

    struct GrownPolicy { ol_session_policy v1; uint64_t futureField; } grownPolicy{spAllowed, 42u};
    grownPolicy.v1.structSize = static_cast<uint32_t>(sizeof(GrownPolicy));
    CHECK(withPolicy(&grownPolicy.v1) == OL_OK);

    ol_session_policy shortZero = spAllowed;
    shortZero.structSize = 0u;
    CHECK(withPolicy(&shortZero) == OL_ERR_BAD_STRUCT_SIZE);
    ol_session_policy shortByOne = spAllowed;
    shortByOne.structSize = OL_SESSION_POLICY_V1_SIZE - 1u;
    CHECK(withPolicy(&shortByOne) == OL_ERR_BAD_STRUCT_SIZE);

    // Older structSize before sessionPolicy ignores the pointer even if invalid.
    CHECK(withPolicy(&shortZero, static_cast<uint32_t>(offsetof(ol_host_attach_info, sessionPolicy))) == OL_OK);
    CHECK(withPolicy(&shortZero, static_cast<uint32_t>(sizeof(ol_host_attach_info) - 1u)) == OL_OK);

    for (const uint32_t mode : {3u, 0xFFFFFFFFu}) {
        ol_session_policy bad = spAllowed;
        bad.sessionMode = mode;
        CHECK(withPolicy(&bad) == OL_ERR_INVALID_ARG);
    }

    for (const uint8_t badBool : {uint8_t{2}, uint8_t{255}}) {
        ol_session_policy badAllow = spAllowed;
        badAllow.allowDevTools = badBool;
        CHECK(withPolicy(&badAllow) == OL_ERR_INVALID_ARG);

        ol_session_policy badManaged = spAllowed;
        badManaged.serverManaged = badBool;
        CHECK(withPolicy(&badManaged) == OL_ERR_INVALID_ARG);
    }

    ol_session_policy badReserved0 = spAllowed;
    badReserved0.reserved[0] = 1u;
    CHECK(withPolicy(&badReserved0) == OL_ERR_INVALID_ARG);

    ol_session_policy badReserved1 = spAllowed;
    badReserved1.reserved[1] = 1u;
    CHECK(withPolicy(&badReserved1) == OL_ERR_INVALID_ARG);

    for (const uint32_t badFlags : {0x8u, OL_POLICY_ALLOW_ALL_DEV | 0x80000000u}) {
        ol_session_policy bad = spAllowed;
        bad.policyFlags = badFlags;
        CHECK(withPolicy(&bad) == OL_ERR_INVALID_ARG);
    }

    for (const uint32_t deniedFlags : {uint32_t{OL_POLICY_ALLOW_CONSOLE_EXEC}, uint32_t{OL_POLICY_ALLOW_DEBUG_MODE},
                                       uint32_t{OL_POLICY_ALLOW_DEV_PLUGINS}, uint32_t{OL_POLICY_ALLOW_ALL_DEV}}) {
        ol_session_policy badSp = spDenied;
        badSp.policyFlags = deniedFlags;
        CHECK(withPolicy(&badSp) == OL_ERR_INVALID_ARG);

        ol_session_policy badServer = serverDenied;
        badServer.policyFlags = deniedFlags;
        CHECK(withPolicy(&badServer) == OL_ERR_INVALID_ARG);
    }

    ol_session_policy serverModeLocalFlag = serverDenied;
    serverModeLocalFlag.serverManaged = 0u;
    CHECK(withPolicy(&serverModeLocalFlag) == OL_ERR_INVALID_ARG);

    ol_session_policy spModeServerFlag = spDenied;
    spModeServerFlag.serverManaged = 1u;
    CHECK(withPolicy(&spModeServerFlag) == OL_ERR_INVALID_ARG);

    ol_session_policy lanModeServerFlag = lanHost;
    lanModeServerFlag.serverManaged = 1u;
    CHECK(withPolicy(&lanModeServerFlag) == OL_ERR_INVALID_ARG);
}

// ---- Schema v2 entry rules ----------------------------------------------------

void manifestEntryRules() {
    CHECK(isValidEntryName("site_frame"));
    CHECK(isValidEntryName("boot.attach-1"));
    CHECK(!isValidEntryName(""));
    CHECK(!isValidEntryName("a b"));
    CHECK(!isValidEntryName(std::string(65, 'a')));
    CHECK(isValidSectionName("core"));
    CHECK(isValidSectionName("data_items"));
    CHECK(!isValidSectionName("Core"));
    CHECK(!isValidSectionName("1core"));
    CHECK(!isValidSectionName("core-x"));

    ImageSide side{};
    CHECK(parseSide("client", side) && side == ImageSide::Client);
    CHECK(parseSide("fakegame", side) && side == ImageSide::Fakegame);
    CHECK(!parseSide("server", side));
    SiteKind kind{};
    CHECK(parseKind("function", kind) && kind == SiteKind::Function);
    CHECK(parseKind("iat_slot", kind) && kind == SiteKind::IatSlot);
    CHECK(parseKind("pointer_slot", kind) && kind == SiteKind::PointerSlot);
    CHECK(!parseKind("data", kind));

    std::array<uint8_t, 16> mask{};
    CHECK(parseMask("", 16, mask) == 16);
    CHECK(parseMask("ffffffffffffffff0000000000000000", 16, mask) == 8);
    CHECK(mask[7] == 0xFF && mask[8] == 0x00);
    CHECK(parseMask("ff", 16, mask) == -1);                               // wrong length
    CHECK(parseMask("FFFFFFFFFFFFFFFF0000000000000000", 16, mask) == -1); // upper case
    CHECK(parseMask("ffffffffffffffff0000000000000001", 16, mask) == -1); // not 00/ff
    CHECK(parseMask("", 0, mask) == -1);

    CHECK(entryShapeOk(SiteKind::Function, 24, 24));
    CHECK(entryShapeOk(SiteKind::Function, 24, 8));
    CHECK(!entryShapeOk(SiteKind::Function, 24, 7));
    CHECK(!entryShapeOk(SiteKind::Function, 4, 4));
    CHECK(entryShapeOk(SiteKind::PointerSlot, 8, 0));
    CHECK(!entryShapeOk(SiteKind::IatSlot, 16, 16));
    CHECK(!entryShapeOk(SiteKind::Function, 24, -1));

    const std::array<uint8_t, 4> bytes{0x12, 0x34, 0x56, 0x78};
    const std::array<uint8_t, 4> m{0xFF, 0x00, 0xFF, 0x00};
    std::array<uint8_t, 4> out{};
    applyMask(bytes, m, out);
    CHECK(out[0] == 0x12 && out[1] == 0x00 && out[2] == 0x56 && out[3] == 0x00);
}

// ---- [LH-01] [LH-02] chain order and admission ----------------------------------

void chainOrderLh01Lh02() {
    // The walking-skeleton chain: before(10) + after(20).
    std::vector<LinkOrderKey> keys{
        {HookPlacement::Replace, 0, 1},
        {HookPlacement::After, 20, 2},
        {HookPlacement::Before, 10, 3},
        {HookPlacement::Before, 10, 4},
        {HookPlacement::Before, -5, 5},
    };
    std::sort(keys.begin(), keys.end(), runsOuter);
    CHECK(keys[0].priority == -5);
    CHECK(keys[1].sequence == 3 && keys[2].sequence == 4); // tie: install order
    CHECK(keys[3].placement == HookPlacement::After);
    CHECK(keys[4].placement == HookPlacement::Replace); // innermost, next to original

    const std::vector<LinkRule> empty;
    const std::vector<LinkRule> one{{HookPlacement::Before, false}};
    const std::vector<LinkRule> withReplace{{HookPlacement::Replace, false}};
    const std::vector<LinkRule> exclusive{{HookPlacement::Replace, true}};
    CHECK(admitLink(empty, {HookPlacement::Before, false}) == HookStatus::Ok);
    CHECK(admitLink(one, {HookPlacement::After, false}) == HookStatus::Ok); // several plugins per site
    CHECK(admitLink(empty, {HookPlacement::Replace, true}) == HookStatus::Ok);
    CHECK(admitLink(one, {HookPlacement::Replace, true}) == HookStatus::SiteNotEmpty);
    CHECK(admitLink(exclusive, {HookPlacement::Before, false}) == HookStatus::ExclusiveHeld);
    CHECK(admitLink(withReplace, {HookPlacement::Replace, false}) == HookStatus::ReplaceHeld);
    CHECK(admitLink(withReplace, {HookPlacement::Before, false}) == HookStatus::Ok);
}

// ---- [LH-03] per-link owner and chain query shape ----------------------------------

void chainQueryShapeLh03() {
    HookLinkInfo info{};
    static_assert(std::is_same_v<decltype(info.owner), OwnerToken>);
    static_assert(std::is_same_v<decltype(info.id), HookLinkId>);
    CHECK(info.ownerName.size() == 64 && info.ownerName[0] == '\0');
    // queryChain(site, out, capacity) -> total count, const and noexcept.
    using QueryFn = size_t (HookService::*)(std::string_view, HookLinkInfo*, size_t) const noexcept;
    QueryFn q = &HookService::queryChain;
    CHECK(q != nullptr);
    HookRequest request{};
    CHECK(request.owner == kCoreOwner && request.next == nullptr);
}

// ---- [LH-13] in-flight tracking: unload waits ----------------------------------------

void inFlightLh13() {
    // 4 threads x 20k calls through one gate; removal closes it mid-run and
    // waits; once idle no call is inside and new calls bypass.
    InFlightGate gate;
    std::atomic<uint64_t> entered{0};
    std::atomic<uint64_t> bypassed{0};
    std::atomic<int64_t> inside{0};
    std::atomic<bool> violation{false};
    std::atomic<bool> closedSeen{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 20000; ++i) {
                if (gate.tryEnter()) {
                    inside.fetch_add(1);
                    if (closedSeen.load() && gate.inFlight() == 0) violation = true;
                    entered.fetch_add(1);
                    inside.fetch_sub(1);
                    gate.leave();
                } else {
                    bypassed.fetch_add(1);
                }
            }
        });
    }
    while (entered.load() < 1000) std::this_thread::yield();
    gate.close();
    closedSeen = true;
    CHECK(gate.waitIdle(std::chrono::steady_clock::now() + std::chrono::seconds(10)));
    CHECK(gate.inFlight() == 0);
    CHECK(inside.load() == 0);
    CHECK(!gate.tryEnter());
    for (auto& th : threads) th.join();
    CHECK(entered.load() + bypassed.load() == 80000u);
    CHECK(!violation.load());

    // A call that stays inside past the budget: removal reports not idle.
    InFlightGate busy;
    CHECK(busy.tryEnter());
    busy.close();
    CHECK(!busy.waitIdle(std::chrono::steady_clock::now() + std::chrono::milliseconds(20)));
    CHECK(busy.inFlight() == 1);
    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        busy.leave();
    });
    CHECK(busy.waitIdle(std::chrono::steady_clock::now() + std::chrono::seconds(10)));
    releaser.join();
}

// ---- [LH-21] thread identity ------------------------------------------------------------

void threadIdentityLh21() {
    ThreadRoleLatch game;
    CHECK(!game.latched());
    CHECK(!game.is());
    CHECK(game.enter() == ThreadRoleLatch::Result::Latched);
    CHECK(game.enter() == ThreadRoleLatch::Result::Matched);
    CHECK(game.is());
    ThreadRoleLatch::Result other = ThreadRoleLatch::Result::Latched;
    bool otherIs = true;
    std::thread th([&] {
        other = game.enter();
        otherIs = game.is();
    });
    th.join();
    CHECK(other == ThreadRoleLatch::Result::Mismatch);
    CHECK(!otherIs);
    game.reset();
    CHECK(!game.latched() && !game.is());

    static_assert(static_cast<uint8_t>(ThreadRole::Game) != static_cast<uint8_t>(ThreadRole::Ui));
    Task task{};
    CHECK(task.fn == nullptr && task.owner == kCoreOwner);
}

// ---- Registry typing ------------------------------------------------------------------

class TestRegistry final : public Registry {
public:
    bool publish(ComponentId id, uint32_t version, void* iface) noexcept override {
        if (iface == nullptr) return false;
        for (auto& e : entries_) {
            if (e.id == id) return false;
        }
        entries_.push_back({id, version, iface});
        return true;
    }
    void* find(ComponentId id, uint32_t minVersion) const noexcept override {
        for (const auto& e : entries_) {
            if (e.id == id && e.version >= minVersion) return e.iface;
        }
        return nullptr;
    }
    void withdraw(ComponentId id) noexcept override {
        std::erase_if(entries_, [&](const Entry& e) { return e.id == id; });
    }
    void setCapability(Capability, Availability a, const char* d) noexcept override { last_ = a; detail_ = d; }
    Availability capability(Capability) const noexcept override { return last_; }
    const char* capabilityDetail(Capability) const noexcept override { return detail_; }

private:
    struct Entry { ComponentId id; uint32_t version; void* iface; };
    std::vector<Entry> entries_;
    Availability last_ = Availability::NotSupplied;
    const char* detail_ = nullptr;
};

struct FakeTables final : compat::ServiceTableSource {
    int calls = 0;
    compat::QueryResult query(const void*, uint32_t id, uint32_t, const void** service) noexcept override {
        ++calls;
        static const int table = 0;
        *service = id == 1 ? &table : nullptr;
        return id == 1 ? compat::QueryResult::Success : compat::QueryResult::Unavailable;
    }
};

void registryTyping() {
    static_assert(RegistryInterface<HostServices>);
    static_assert(RegistryInterface<ThreadQueues>);
    static_assert(RegistryInterface<ManifestStore>);
    static_assert(RegistryInterface<HookService>);
    static_assert(RegistryInterface<compat::ServiceTableSource>);
    static_assert(RegistryInterface<compat::CompatAdapter>);
    TestRegistry reg;
    FakeTables tables;
    CHECK(reg.capability(Capability::Hooks) == Availability::NotSupplied);
    CHECK(reg.publishAs<compat::ServiceTableSource>(tables));
    CHECK(!reg.publishAs<compat::ServiceTableSource>(tables)); // once per id
    CHECK(reg.findAs<compat::ServiceTableSource>() == &tables);
    CHECK(reg.find(ComponentId::ServiceTables, 2) == nullptr); // version gate
    reg.withdraw(ComponentId::ServiceTables);
    CHECK(reg.findAs<compat::ServiceTableSource>() == nullptr);
    CHECK(availabilityName(Availability::Refused) == "refused");
}

// ---- ABI 4/5 compat: MVP set and the unsupported answer ----------------------------------

void compatUnsupportedAnswer() {
    std::vector<uint32_t> mvp;
    for (uint32_t id = 0; id <= 30; ++id) {
        if (compat::isMvpServiceId(id)) mvp.push_back(id);
    }
    CHECK((mvp == std::vector<uint32_t>{1, 2, 9, 10, 13, 19, 21}));
    CHECK(compat::isDefinedServiceId(4, 21) && !compat::isDefinedServiceId(4, 22));
    CHECK(compat::isDefinedServiceId(5, 24) && !compat::isDefinedServiceId(5, 25));
    CHECK(!compat::isDefinedServiceId(3, 1));
    CHECK(compat::isRegistrableServiceId(1) && compat::isRegistrableServiceId(compat::kMaxServiceId));
    CHECK(!compat::isRegistrableServiceId(0) && !compat::isRegistrableServiceId(compat::kMaxServiceId + 1));

    char line[64];
    CHECK(compat::formatUnsupportedLine(line, sizeof(line), 7, "sample") == std::strlen("OL-UNSUPPORTED 7 plugin=sample"));
    CHECK(std::strcmp(line, "OL-UNSUPPORTED 7 plugin=sample") == 0);
    char tiny[5];
    compat::formatUnsupportedLine(tiny, sizeof(tiny), 7, "x");
    CHECK(std::strcmp(tiny, "OL-U") == 0);

    struct Log { std::vector<std::string> lines; } log;
    auto sink = [](void* user, const char* text) noexcept { static_cast<Log*>(user)->lines.emplace_back(text); };
    FakeTables tables;
    compat::UnsupportedLogOnce once;
    const int ctx = 0;
    const void* service = &ctx;

    // Every non-MVP id of both ABIs: the source answers Unavailable, no table, one line each.
    for (uint32_t abi : {4u, 5u}) {
        const uint32_t last = abi == 4 ? 21u : 24u;
        for (uint32_t id = 1; id <= last; ++id) {
            if (compat::isMvpServiceId(id)) continue;
            service = &ctx;
            const auto r = compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", abi, id, 1, &service);
            CHECK(r == compat::QueryResult::Unavailable);
            CHECK(service == nullptr);
        }
    }
    CHECK(tables.calls == 31); // 14 ABI 4 ids + 17 ABI 5 ids: the source decides, not the rule
    CHECK(log.lines.size() == 17u); // 14 ABI 4 ids + 22, 23, 24; repeats not logged
    CHECK(log.lines.front() == "OL-UNSUPPORTED 3 plugin=p");
    CHECK(log.lines.back() == "OL-UNSUPPORTED 24 plugin=p");
    (void)compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "q", 4, 3, 1, &service);
    CHECK(log.lines.size() == 18u); // another plugin logs its own line

    // An id the source serves goes through with its table and no line.
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 1, 1, &service) == compat::QueryResult::Success);
    CHECK(service != nullptr && tables.calls == 33);
    CHECK(log.lines.size() == 18u);
    // No source at all answers Unavailable without a line.
    CHECK(compat::routeServiceQuery(nullptr, once, sink, &log, &ctx, "p", 4, 1, 1, &service) == compat::QueryResult::Unavailable);
    CHECK(service == nullptr && log.lines.size() == 18u);
    // Ids the ABI does not define, and bad arguments.
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 22, 1, &service) == compat::QueryResult::UnknownService);
    CHECK(service == nullptr);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 99, 1, &service) == compat::QueryResult::UnknownService);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 1, 1, nullptr) == compat::QueryResult::InvalidArgument);
    CHECK(compat::routeServiceQuery(&tables, once, sink, &log, nullptr, "p", 4, 1, 1, &service) == compat::QueryResult::InvalidArgument);
    once.reset();
    (void)compat::routeServiceQuery(&tables, once, sink, &log, &ctx, "p", 4, 3, 1, &service);
    CHECK(log.lines.size() == 19u); // new session logs again
}


// ---- Cross-lane wiring (RS-3 P0-1): compose, then link, through the Registry --

// M-L1 side: the callback fan-out.
class FakeHub final : public LifecycleHub {
public:
    bool addSink(LifecycleSink& sink) noexcept override {
        if (shutdown_ || std::find(sinks_.begin(), sinks_.end(), &sink) != sinks_.end()) return false;
        sinks_.push_back(&sink);
        return true;
    }
    void removeSink(LifecycleSink& sink) noexcept override { std::erase(sinks_, &sink); }
    bool shutdownRequested() const noexcept override { return shutdown_; }
    void frame(uint64_t i) noexcept { for (auto* s : sinks_) s->onFrame(i); }
    void shutdown() noexcept {
        shutdown_ = true;
        for (auto* s : sinks_) s->onShutdown();
    }

private:
    std::vector<LifecycleSink*> sinks_;
    bool shutdown_ = false;
};

// M-L3 side: plugin host, owners, provider tables and their registrar.
class FakeHost final : public PluginHost, public OwnerResolver, public LifecycleSink,
                       public compat::ServiceTableSource, public compat::ServiceTableRegistrar {
public:
    int frames = 0;
    bool workersStopped = false;
    std::vector<std::string> order;
    compat::CompatAdapter* compat = nullptr;
    const int ctxA = 0;
    const int ctxB = 0;

    int32_t loadAll() noexcept override {
        order.push_back("load a");
        order.push_back("load b");
        if (compat != nullptr) {
            compat->bindPlugin({&ctxA, "a", 4, 11});
            compat->bindPlugin({&ctxB, "b", 5, 12});
        }
        loaded_ = 2;
        return OL_OK;
    }
    void unloadAll() noexcept override {
        if (loaded_ == 0) return;
        order.push_back("unload b");
        if (compat != nullptr) compat->unbindPlugin(&ctxB);
        order.push_back("unload a");
        if (compat != nullptr) compat->unbindPlugin(&ctxA);
        loaded_ = 0;
    }
    size_t loadedCount() const noexcept override { return loaded_; }

    bool find(const void* ctx, OwnerRef& out) const noexcept override {
        if (ctx == &ctxA) { out = {11, "a", 4, true}; return true; }
        if (ctx == &ctxB) { out = {12, "b", 5, false}; return true; }
        return false;
    }
    bool acquireUse(const void* ctx, OwnerRef& out, uintptr_t& use) noexcept override {
        if (!find(ctx, out)) return false;
        use = static_cast<uintptr_t>(out.token);
        ++uses;
        return true;
    }
    void releaseUse(uintptr_t) noexcept override { --uses; }
    int uses = 0;

    void onFrame(uint64_t) noexcept override { ++frames; }
    void onShutdown() noexcept override { workersStopped = true; }

    bool registerTable(uint32_t id, uint32_t version, const void* table) noexcept override {
        if (!compat::isRegistrableServiceId(id) || table == nullptr || tables_[id].table != nullptr) return false;
        tables_[id] = {version, table};
        return true;
    }
    void unregisterTable(uint32_t id) noexcept override {
        if (id < tables_.size()) tables_[id] = {};
    }
    compat::QueryResult query(const void*, uint32_t id, uint32_t version, const void** service) noexcept override {
        *service = nullptr;
        if (id >= tables_.size() || tables_[id].table == nullptr) return compat::QueryResult::Unavailable;
        if (tables_[id].version != version) return compat::QueryResult::UnsupportedVersion;
        *service = tables_[id].table;
        return compat::QueryResult::Success;
    }

private:
    struct Slot { uint32_t version = 0; const void* table = nullptr; };
    std::array<Slot, 25> tables_{};
    size_t loaded_ = 0;
};

// M-L7 side: bindings.
class FakeCompat final : public compat::CompatAdapter {
public:
    bool supportsAbi(uint32_t abi) const noexcept override { return abi == 4 || abi == 5; }
    void resetSession() noexcept override { bindings_.clear(); }
    bool bindPlugin(const compat::PluginBinding& b) noexcept override {
        compat::PluginBinding existing{};
        if (!supportsAbi(b.abi) || b.pluginContext == nullptr || findBinding(b.pluginContext, existing)) return false;
        bindings_.push_back(b);
        return true;
    }
    void unbindPlugin(const void* ctx) noexcept override {
        std::erase_if(bindings_, [&](const compat::PluginBinding& b) { return b.pluginContext == ctx; });
    }
    bool findBinding(const void* ctx, compat::PluginBinding& out) const noexcept override {
        for (const auto& b : bindings_) {
            if (b.pluginContext == ctx) { out = b; return true; }
        }
        return false;
    }
    compat::QueryResult query(const void* ctx, uint32_t id, uint32_t version, const void** service) noexcept override {
        compat::PluginBinding b{};
        if (service == nullptr) return compat::QueryResult::InvalidArgument;
        *service = nullptr;
        if (!findBinding(ctx, b)) return compat::QueryResult::OwnerInactive;
        return compat::routeServiceQuery(source, once_, nullptr, nullptr, ctx, b.pluginId, b.abi, id, version, service);
    }
    size_t bound() const { return bindings_.size(); }
    compat::ServiceTableSource* source = nullptr;

private:
    std::vector<compat::PluginBinding> bindings_;
    compat::UnsupportedLogOnce once_;
};

void crossLaneWiring() {
    static_assert(RegistryInterface<PluginHost>);
    static_assert(RegistryInterface<LifecycleHub>);
    static_assert(RegistryInterface<OwnerResolver>);
    static_assert(RegistryInterface<compat::ServiceTableRegistrar>);
    using openloader::compose::Lane;
    using openloader::compose::publisherOf;
    static_assert(publisherOf(ComponentId::PluginHost) == Lane::Host);
    static_assert(publisherOf(ComponentId::LifecycleHub) == Lane::Boot);
    static_assert(publisherOf(ComponentId::ServiceTableRegistrar) == Lane::Host);
    static_assert(publisherOf(ComponentId::OwnerResolver) == Lane::Host);
    static_assert(std::is_nothrow_invocable_v<openloader::compose::LinkFn, openloader::compose::ComposeContext&>);

    TestRegistry reg;
    FakeHub hub;
    FakeHost host;
    FakeCompat compat;
    // Compose: each lane publishes only its own interfaces (Boot, Runtime, Host, Compat).
    CHECK(reg.publishAs<LifecycleHub>(hub));
    CHECK(reg.publishAs<PluginHost>(host));
    CHECK(reg.publishAs<OwnerResolver>(host));
    CHECK(reg.publishAs<compat::ServiceTableSource>(host));
    CHECK(reg.publishAs<compat::ServiceTableRegistrar>(host));
    CHECK(reg.publishAs<compat::CompatAdapter>(compat));

    // Link: Runtime registers Diagnostics 10 and Mutation 19 (M-L2 -> M-L3).
    static const int diagnostics = 10;
    static const int mutation = 19;
    auto* registrar = reg.findAs<compat::ServiceTableRegistrar>();
    CHECK(registrar != nullptr);
    CHECK(registrar->registerTable(10, 1, &diagnostics));
    CHECK(registrar->registerTable(19, 1, &mutation));
    CHECK(!registrar->registerTable(19, 1, &mutation)); // once
    CHECK(!registrar->registerTable(0, 1, &mutation));  // not a ServiceId
    CHECK(!registrar->registerTable(25, 1, &mutation)); // beyond ABI 5
    CHECK(registrar->registerTable(24, 1, &mutation));  // ABI 5 ids register too
    registrar->unregisterTable(24);
    // Link: Host adds its sink to the hub and finds the compat adapter (M-L1 <-> M-L3, M-L3 <-> M-L7).
    CHECK(reg.findAs<LifecycleHub>()->addSink(host));
    CHECK(!reg.findAs<LifecycleHub>()->addSink(host));
    host.compat = reg.findAs<compat::CompatAdapter>();
    CHECK(host.compat == &compat);

    // Attach step 6: plugins load and are bound for routing.
    CHECK(reg.findAs<PluginHost>()->loadAll() == OL_OK);
    CHECK(host.loadedCount() == 2 && compat.bound() == 2);
    compat::PluginBinding binding{};
    CHECK(compat.findBinding(&host.ctxA, binding) && binding.pluginId == "a" && binding.abi == 4 && binding.owner == 11);
    CHECK(!compat.bindPlugin({&host.ctxA, "a", 4, 11})); // already bound
    CHECK(!compat.bindPlugin({&host.ctxA + 1, "x", 3, 13})); // ABI 3

    // M-L7 routes a bound plugin's query to the tables M-L2 registered.
    compat::UnsupportedLogOnce once;
    const void* service = nullptr;
    CHECK(compat::routeServiceQuery(reg.findAs<compat::ServiceTableSource>(), once, nullptr, nullptr, binding.pluginContext,
                                    binding.pluginId, binding.abi, 10, 1, &service) == compat::QueryResult::Success);
    CHECK(service == &diagnostics);
    CHECK(compat::routeServiceQuery(&host, once, nullptr, nullptr, binding.pluginContext, binding.pluginId, binding.abi, 19, 2,
                                    &service) == compat::QueryResult::UnsupportedVersion);
    CHECK(service == nullptr);

    // M-L2 resolves an owner from a plugin context.
    auto* owners = reg.findAs<OwnerResolver>();
    OwnerRef ref{};
    uintptr_t use = 0;
    CHECK(owners->find(&host.ctxB, ref) && ref.token == 12 && ref.pluginId == "b");
    CHECK(owners->acquireUse(&host.ctxA, ref, use) && ref.nativeHooks && host.uses == 1);
    owners->releaseUse(use);
    CHECK(host.uses == 0);
    CHECK(!owners->find(&diagnostics, ref));

    // Callbacks reach the sink; shutdown signals workers once.
    hub.frame(0);
    hub.frame(1);
    CHECK(host.frames == 2);
    CHECK(!hub.shutdownRequested());
    hub.shutdown();
    CHECK(hub.shutdownRequested() && host.workersStopped);

    // Detach step 2: reverse order, every plugin unbound; idempotent.
    reg.findAs<PluginHost>()->unloadAll();
    reg.findAs<PluginHost>()->unloadAll();
    CHECK((host.order == std::vector<std::string>{"load a", "load b", "unload b", "unload a"}));
    CHECK(compat.bound() == 0 && host.loadedCount() == 0);

    // Unlink, then decompose, in reverse.
    hub.removeSink(host);
    registrar->unregisterTable(19);
    registrar->unregisterTable(10);
    CHECK(host.query(nullptr, 10, 1, &service) == compat::QueryResult::Unavailable);
    for (ComponentId id : {ComponentId::CompatAdapter, ComponentId::ServiceTableRegistrar, ComponentId::ServiceTables,
                           ComponentId::OwnerResolver, ComponentId::PluginHost, ComponentId::LifecycleHub}) {
        reg.withdraw(id);
        CHECK(reg.find(id, 1) == nullptr);
    }
}

// ---- Composition order ----------------------------------------------------------------

void composeOrder() {
    using namespace openloader::compose;
    static_assert(std::size(kComposeOrder) == 4);
    static_assert(kComposeOrder[0].lane == Lane::Boot);
    static_assert(kComposeOrder[1].lane == Lane::Runtime);
    static_assert(kComposeOrder[2].lane == Lane::Host);
    static_assert(kComposeOrder[3].lane == Lane::Compat);
    static_assert(publisherOf(ComponentId::HostServices) == Lane::Boot);
    static_assert(publisherOf(ComponentId::HookService) == Lane::Runtime);
    static_assert(publisherOf(ComponentId::PatchApi) == Lane::Runtime);
    static_assert(publisherOf(ComponentId::ServiceTables) == Lane::Host);
    static_assert(publisherOf(ComponentId::CompatAdapter) == Lane::Compat);
    CHECK(true);
}

} // namespace

int main() {
    const TestCase cases[] = {
        {"freeze-1 structSize growth", &structSizeGrowth},
        {"freeze-2 no exceptions across the ABI", &noExceptionsAcrossAbi},
        {"freeze-3 no PE header required", &noPeHeaderRequired},
        {"freeze-4 [LH-22] image identity", &imageIdentityLh22},
        {"attach input rules", &attachInputRules},
        {"host manifest buffer rules", &manifestBufferRules},
        {"host session policy rules", &sessionPolicyRules},
        {"schema-v2 entry rules", &manifestEntryRules},
        {"[LH-01][LH-02] chain order and admission", &chainOrderLh01Lh02},
        {"[LH-03] chain query shape", &chainQueryShapeLh03},
        {"[LH-13] in-flight tracking", &inFlightLh13},
        {"[LH-21] thread identity", &threadIdentityLh21},
        {"registry typing", &registryTyping},
        {"compat MVP set + unsupported answer", &compatUnsupportedAnswer},
        {"compose order", &composeOrder},
        {"cross-lane wiring (PluginHost, LifecycleHub, OwnerResolver, registrar, bindings)", &crossLaneWiring},
    };
    for (const TestCase& tc : cases) {
        const int before = g_failures;
        tc.fn();
        std::printf("[%s] %s\n", g_failures == before ? "PASS" : "FAIL", tc.name);
    }
    std::printf("seam contract: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
