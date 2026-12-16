// PRIVATE. Wine check of the host.uiExt backend: table shape, limits, core hook binding and host services wiring.

#include "host_internal.hpp"

#include <openloader/host/backend/ui_ext.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace olp::host;

extern "C" const olp_host_api* olp_host_get_api(uint32_t version);

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void OL_CALL widgetEventA(const ol_ui_ext_be_widget_event*, void*) noexcept {}
void OL_CALL widgetEventB(const ol_ui_ext_be_widget_event*, void*) noexcept {}

int g_contextA = 0, g_contextB = 0;

ol_ui_ext_core_hooks coreHooks(void(OL_CALL* widgetEvent)(const ol_ui_ext_be_widget_event*, void*) noexcept) {
    ol_ui_ext_core_hooks hooks{};
    hooks.structSize = sizeof hooks;
    hooks.widgetEvent = widgetEvent;
    return hooks;
}

bool boundTo(void(OL_CALL* widgetEvent)(const ol_ui_ext_be_widget_event*, void*) noexcept, const void* context) {
    ol_ui_ext_core_hooks hooks{};
    void* bound = nullptr;
    return uiExtBindingForTest(&hooks, &bound) && hooks.structSize == sizeof hooks &&
           hooks.widgetEvent == widgetEvent && bound == context;
}

bool unbound() {
    ol_ui_ext_core_hooks hooks{};
    void* context = nullptr;
    return !uiExtBindingForTest(&hooks, &context);
}

void testTable(const ol_ui_ext_backend& be) {
    check(be.structSize == sizeof(ol_ui_ext_backend), "structSize covers the whole table");
    check(be.reserved == 0, "reserved is 0");
    check(be.bindCore && be.getLimits && be.discardSessionUi, "bindCore, getLimits and discardSessionUi are filled");
    check(!be.addSettingsPage && !be.removeSettingsPage && !be.openSettingsPage, "settings-page slots are the core's");
    check(!be.attachChildLayout && !be.getStockPanel && !be.findWidget && !be.setLayoutOps,
          "stock-panel and layout slots are null");
    check(!be.setWidgetOpacity && !be.setWidgetScale && !be.setWidgetFrame && !be.selectTab && !be.setTabEnabled &&
              !be.getSelectedTab && !be.hitTestAll && !be.getWidgetPath && !be.setPanelFlags &&
              !be.setWidgetEventMask,
          "widget slots are null");
    check(!be.getDrawApi && !be.setOverlayPlacement && !be.updateImage, "draw slots are null");
}

void testLimits(const ol_ui_ext_backend& be) {
    ol_uix_limits limits{};
    limits.structSize = sizeof limits;
    check(be.getLimits(&limits, nullptr) == OL_OK, "getLimits answers");
    check(limits.structSize == sizeof limits, "limits structSize");
    check(limits.maxPanelsPerPlugin >= 1024, "maxPanelsPerPlugin >= 1024");
    check(limits.maxOverlaysPerPlugin >= 256, "maxOverlaysPerPlugin >= 256");
    check(limits.maxLayoutPatches >= 256, "maxLayoutPatches >= 256");
    check(limits.maxImageBytes == 16u * 1024u * 1024u, "maxImageBytes is 16 MiB");
    check(limits.maxImagesPerPlugin == 256, "maxImagesPerPlugin is 256");
    check(limits.maxSettingsPerPage >= 256, "maxSettingsPerPage >= 256");
    check(limits.maxTextSinkBytes == 4096, "maxTextSinkBytes is 4096");

    check(be.getLimits(nullptr, nullptr) == OL_ERR_INVALID_ARG, "getLimits refuses null");
    ol_uix_limits small{};
    small.structSize = sizeof small - 1;
    check(be.getLimits(&small, nullptr) == OL_ERR_BAD_STRUCT_SIZE, "getLimits refuses an undersized struct");
    check(small.maxPanelsPerPlugin == 0 && small.maxTextSinkBytes == 0, "an undersized struct is left alone");
}

void testBinding(const ol_ui_ext_backend& be) {
    check(unbound(), "no hooks before bindCore");

    ol_ui_ext_core_hooks hooks = coreHooks(&widgetEventA);
    check(be.bindCore(&hooks, &g_contextA, nullptr) == OL_OK, "bindCore accepts v1 hooks");
    hooks = {};
    check(boundTo(&widgetEventA, &g_contextA), "the host keeps its own copy of the hooks");

    ol_ui_ext_core_hooks undersized = coreHooks(&widgetEventB);
    undersized.structSize = OL_UI_EXT_CORE_HOOKS_V1_SIZE - 1;
    check(be.bindCore(&undersized, &g_contextB, nullptr) == OL_ERR_BAD_STRUCT_SIZE, "bindCore refuses undersized hooks");
    check(boundTo(&widgetEventA, &g_contextA), "a refused bind keeps the earlier hooks");

    check(be.discardSessionUi(nullptr) == OL_OK, "discardSessionUi answers");
    check(boundTo(&widgetEventA, &g_contextA), "discardSessionUi leaves the hooks bound");

    struct {
        ol_ui_ext_core_hooks hooks;
        void* later;
    } longer{coreHooks(&widgetEventB), nullptr};
    longer.hooks.structSize = sizeof longer;
    check(be.bindCore(&longer.hooks, &g_contextB, nullptr) == OL_OK, "bindCore accepts longer hooks");
    check(boundTo(&widgetEventB, &g_contextB), "a rebind replaces the hooks");

    check(be.bindCore(nullptr, nullptr, nullptr) == OL_OK, "bindCore withdraws");
    check(unbound(), "no hooks after withdrawal");

    hooks = coreHooks(&widgetEventA);
    check(be.bindCore(&hooks, nullptr, nullptr) == OL_OK && boundTo(&widgetEventA, nullptr),
          "bindCore accepts a null context");
    check(be.bindCore(nullptr, &g_contextA, nullptr) == OL_OK && unbound(), "null hooks withdraw with any context");

    check(be.bindCore(&hooks, &g_contextA, nullptr) == OL_OK, "bind before reset");
    resetUiExtBackend();
    check(unbound(), "reset drops the hooks");
}

void testHostServices() {
    const olp_host_api* api = olp_host_get_api(OLP_HOST_API_VERSION);
    check(api != nullptr, "host api");
    if (!api) return;
    ol_host_services services{};
    api->services(&services);
    check(services.structSize == sizeof(ol_host_services), "services structSize");
    check(services.uiExt == uiExtBackend(), "services hands out the uiExt backend without a binding table");

    ol_ui_ext_core_hooks hooks = coreHooks(&widgetEventA);
    check(services.uiExt && services.uiExt->bindCore(&hooks, &g_contextA, services.userData) == OL_OK,
          "bind through the services table");
    char err[256] = {};
    check(api->close(err, sizeof err) == OL_OK, "close");
    check(unbound(), "close drops the hooks");
}

}  // namespace

int main() {
    const ol_ui_ext_backend* be = uiExtBackend();
    check(be != nullptr, "backend exists");
    if (be) {
        testTable(*be);
        testLimits(*be);
        testBinding(*be);
    }
    testHostServices();
    std::printf("%s ui_ext: %d failure(s)\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
