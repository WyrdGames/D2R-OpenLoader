// PRIVATE. host.uiExt backend: holds the core's hooks and reports limits; the core draws plugin settings pages itself.

#include "host_internal.hpp"

#include <openloader/host/backend/ui_ext.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace olp::host {
namespace {

struct CoreBinding {
    std::mutex mutex;
    ol_ui_ext_core_hooks hooks{};  // structSize 0 = not bound
    void* context = nullptr;
};

CoreBinding g_core;

int32_t OL_CALL bindCore(const ol_ui_ext_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (!hooks) {
        resetUiExtBackend();
        return OL_OK;
    }
    if (hooks->structSize < OL_UI_EXT_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    ol_ui_ext_core_hooks copy{};
    const size_t covered = (std::min<size_t>)(hooks->structSize, sizeof copy);
    std::memcpy(&copy, hooks, covered);
    copy.structSize = static_cast<uint32_t>(covered);
    std::lock_guard lock(g_core.mutex);
    g_core.hooks = copy;
    g_core.context = coreContext;
    return OL_OK;
}

int32_t OL_CALL getLimits(ol_uix_limits* out, void*) noexcept {
    if (!out) return OL_ERR_INVALID_ARG;
    if (out->structSize < sizeof(ol_uix_limits)) return OL_ERR_BAD_STRUCT_SIZE;
    out->structSize = sizeof(ol_uix_limits);
    out->maxPanelsPerPlugin = 1024;
    out->maxOverlaysPerPlugin = 256;
    out->maxLayoutPatches = 256;
    out->maxImageBytes = 16u * 1024u * 1024u;
    out->maxImagesPerPlugin = 256;
    out->maxSettingsPerPage = 256;
    out->maxTextSinkBytes = 4096;
    return OL_OK;
}

// Nothing is built on the host side, and the hooks stay: a same-host rebind replaces them without a withdrawal.
int32_t OL_CALL discardSessionUi(void*) noexcept { return OL_OK; }

// Null slots answer OL_ERR_UNSUPPORTED; the core supplies the settings-page slots on top of this table.
constexpr ol_ui_ext_backend makeBackend() {
    ol_ui_ext_backend table{};
    table.structSize = sizeof(ol_ui_ext_backend);
    table.bindCore = &bindCore;
    table.getLimits = &getLimits;
    table.discardSessionUi = &discardSessionUi;
    return table;
}

constexpr ol_ui_ext_backend kBackend = makeBackend();

}  // namespace

const ol_ui_ext_backend* uiExtBackend() noexcept { return &kBackend; }

void resetUiExtBackend() noexcept {
    std::lock_guard lock(g_core.mutex);
    g_core.hooks = {};
    g_core.context = nullptr;
}

bool uiExtBindingForTest(ol_ui_ext_core_hooks* hooks, void** context) noexcept {
    std::lock_guard lock(g_core.mutex);
    if (g_core.hooks.structSize == 0) return false;
    *hooks = g_core.hooks;
    *context = g_core.context;
    return true;
}

}  // namespace olp::host
