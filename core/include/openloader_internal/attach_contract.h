#pragma once

// The host-attach input rules of <openloader/host/attach.h>, as executable
// code. M-L1's ol_host_attach calls checkAttachInputs before it touches any
// state, copies the services with snapshotServices and returns callbacks
// with writeCallbacks / clearCallbacks. The seam contract tests run the same
// functions, so the rules in the header, the design doc and the core cannot
// drift apart.
//
// Header-only, no allocation, no exceptions, no OS calls.

#include <openloader/host/attach.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace openloader::internal {

inline constexpr uint32_t kCoreInterfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION;
inline constexpr size_t kImageKeyMax = 64;
inline constexpr size_t kSha256HexLength = 64;

[[nodiscard]] constexpr std::string_view cstrView(const char* text) noexcept {
    return text == nullptr ? std::string_view{} : std::string_view{text};
}

// 1..64 characters of [A-Za-z0-9_.-].
[[nodiscard]] constexpr bool isValidImageKey(std::string_view key) noexcept {
    if (key.empty() || key.size() > kImageKeyMax) {
        return false;
    }
    for (const char c : key) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// Exactly 64 lowercase hex digits.
[[nodiscard]] constexpr bool isSha256Hex(std::string_view hex) noexcept {
    if (hex.size() != kSha256HexLength) {
        return false;
    }
    for (const char c : hex) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

// imageHash: absent (null or "") or a SHA-256 in lowercase hex.
[[nodiscard]] constexpr bool isValidImageHash(std::string_view hash) noexcept {
    return hash.empty() || isSha256Hex(hash);
}

// True when a field at [offset, offset + size) lies inside structSize.
[[nodiscard]] constexpr bool fieldFits(uint32_t structSize, size_t offset, size_t size) noexcept {
    return static_cast<size_t>(structSize) >= offset + size;
}

// Empty = none supplied (load manifestPath). A field outside structSize counts as absent.
struct ManifestBufferInput {
    const ol_host_manifest_buffer* buffers = nullptr;
    uint32_t count = 0;
};

[[nodiscard]] constexpr ManifestBufferInput manifestBufferInput(const ol_host_attach_info& info) noexcept {
    ManifestBufferInput input;
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, manifestBuffers)) {
        input.buffers = info.manifestBuffers;
    }
    if (OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, manifestBufferCount)) {
        input.count = info.manifestBufferCount;
    }
    return input;
}

// Maximum size in bytes of a single manifest section (file or in-memory buffer).
inline constexpr size_t kMaxManifestSectionBytes = 4u * 1024u * 1024u;

// Null when every entry is usable and no name repeats, else the refusal reason.
[[nodiscard]] constexpr const char* checkManifestBuffers(const ManifestBufferInput& input) noexcept {
    if ((input.buffers == nullptr) != (input.count == 0)) {
        return "manifestBuffers and manifestBufferCount disagree";
    }
    for (uint32_t i = 0; i < input.count; ++i) {
        const ol_host_manifest_buffer& entry = input.buffers[i];
        if (cstrView(entry.name).empty()) {
            return "manifest buffer name missing";
        }
        if (entry.bytes == nullptr && entry.byteLength != 0) {
            return "manifest buffer bytes missing";
        }
        if (entry.byteLength > kMaxManifestSectionBytes) {
            return "manifest buffer exceeds 4 MiB limit";
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (cstrView(input.buffers[j].name) == cstrView(entry.name)) {
                return "duplicate manifest buffer name";
            }
        }
    }
    return nullptr;
}

struct AttachCheck {
    int32_t status = OL_OK;
    const char* reason = nullptr; // static text for the log line, null on OL_OK
};

// The fail-closed input check of ol_host_attach, in its fixed order:
// null pointers, struct sizes, interface version, reserved fields, image
// bounds, image key, manifest source (buffers, else path), image hash. Appended
// fields are read only when structSize covers them.
[[nodiscard]] inline AttachCheck checkAttachInputs(const ol_host_attach_info* info, const ol_host_services* services,
                                                   const ol_core_callbacks* callbacks,
                                                   uint32_t coreVersion = kCoreInterfaceVersion) noexcept {
    if (info == nullptr || services == nullptr || callbacks == nullptr) {
        return {OL_ERR_INVALID_ARG, "null attach argument"};
    }
    if (info->structSize < OL_HOST_ATTACH_INFO_V1_SIZE) {
        return {OL_ERR_BAD_STRUCT_SIZE, "ol_host_attach_info.structSize below v1"};
    }
    if (services->structSize < OL_HOST_SERVICES_V1_SIZE) {
        return {OL_ERR_BAD_STRUCT_SIZE, "ol_host_services.structSize below v1"};
    }
    if (callbacks->structSize < OL_CORE_CALLBACKS_V1_SIZE) {
        return {OL_ERR_BAD_STRUCT_SIZE, "ol_core_callbacks.structSize below v1"};
    }
    if (info->interfaceVersion == 0 || info->interfaceVersion > coreVersion) {
        return {OL_ERR_UNSUPPORTED_VERSION, "interfaceVersion not supported by this core"};
    }
    if (services->reserved != 0) {
        return {OL_ERR_INVALID_ARG, "ol_host_services.reserved must be 0"};
    }
    if (OL_STRUCT_HAS_FIELD(info, ol_host_attach_info, reserved0) && info->reserved0 != 0) {
        return {OL_ERR_INVALID_ARG, "ol_host_attach_info.reserved0 must be 0"};
    }
    if (OL_STRUCT_HAS_FIELD(info, ol_host_attach_info, reserved1) && info->reserved1 != 0) {
        return {OL_ERR_INVALID_ARG, "ol_host_attach_info.reserved1 must be 0"};
    }
    if (info->moduleBase == nullptr || info->moduleSize == 0) {
        return {OL_ERR_INVALID_ARG, "moduleBase/moduleSize missing"};
    }
    if (reinterpret_cast<uintptr_t>(info->moduleBase) > UINTPTR_MAX - info->moduleSize) {
        return {OL_ERR_INVALID_ARG, "moduleBase + moduleSize overflows"};
    }
    if (!isValidImageKey(cstrView(info->imageKey))) {
        return {OL_ERR_INVALID_ARG, "imageKey must be 1..64 of [A-Za-z0-9_.-]"};
    }
    const ManifestBufferInput manifest = manifestBufferInput(*info);
    if (const char* reason = checkManifestBuffers(manifest)) {
        return {OL_ERR_INVALID_ARG, reason};
    }
    if (manifest.count == 0 && cstrView(info->manifestPath).empty()) {
        return {OL_ERR_INVALID_ARG, "manifestPath missing"};
    }
    if (!isValidImageHash(cstrView(info->imageHash))) {
        return {OL_ERR_INVALID_ARG, "imageHash must be empty or 64 lowercase hex digits"};
    }
    if (OL_STRUCT_HAS_FIELD(info, ol_host_attach_info, sessionPolicy) && info->sessionPolicy != nullptr) {
        const ol_session_policy* policy = info->sessionPolicy;
        if (policy->structSize < OL_SESSION_POLICY_V1_SIZE) {
            return {OL_ERR_BAD_STRUCT_SIZE, "ol_session_policy.structSize below v1"};
        }
        if (policy->sessionMode > static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED)) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy.sessionMode invalid"};
        }
        if (policy->allowDevTools > uint8_t{1} || policy->serverManaged > uint8_t{1}) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy boolean field must be 0 or 1"};
        }
        if (policy->reserved[0] != uint8_t{0} || policy->reserved[1] != uint8_t{0}) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy.reserved must be 0"};
        }
        if ((policy->policyFlags & ~static_cast<uint32_t>(OL_POLICY_ALLOW_ALL_DEV)) != 0u) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy.policyFlags has unknown bits"};
        }
        if (policy->allowDevTools == uint8_t{0} && policy->policyFlags != 0u) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy.policyFlags must be 0 when allowDevTools is 0"};
        }
        if ((policy->sessionMode == static_cast<uint32_t>(OL_SESSION_MODE_SERVER_MANAGED)) !=
            (policy->serverManaged == uint8_t{1})) {
            return {OL_ERR_INVALID_ARG, "ol_session_policy.sessionMode disagrees with serverManaged"};
        }
    }
    return {};
}

// Copies the fields the host supplied (whole fields inside its structSize)
// and leaves every other field null. The copy's structSize is the end of the
// last field copied. Call only after checkAttachInputs passed.
[[nodiscard]] inline ol_host_services snapshotServices(const ol_host_services& host) noexcept {
    ol_host_services copy{};
    uint32_t end = 0;
#define OL_SNAPSHOT_FIELD(field)                                                                  \
    if (OL_STRUCT_HAS_FIELD(&host, ol_host_services, field)) {                                    \
        copy.field = host.field;                                                                  \
        end = static_cast<uint32_t>(offsetof(ol_host_services, field) + sizeof(copy.field));      \
    }
    OL_SNAPSHOT_FIELD(reserved)
    OL_SNAPSHOT_FIELD(userData)
    OL_SNAPSHOT_FIELD(logSink)
    OL_SNAPSHOT_FIELD(postToGameThread)
    OL_SNAPSHOT_FIELD(vfsRead)
    OL_SNAPSHOT_FIELD(resolveGameSymbol)
    OL_SNAPSHOT_FIELD(renderAudio)
    OL_SNAPSHOT_FIELD(uiExt)
#undef OL_SNAPSHOT_FIELD
    copy.structSize = end;
    return copy;
}

// Writes the core's callbacks into the host's buffer: only whole fields that
// fit in the host's structSize, after zero-filling those fields; structSize
// becomes the end of the last field written. Bytes past it are untouched.
inline void writeCallbacks(ol_core_callbacks& out, const ol_core_callbacks& core) noexcept {
    const uint32_t hostSize = out.structSize; // as the host set it
    uint32_t end = static_cast<uint32_t>(sizeof(uint32_t));
#define OL_WRITE_FIELD(field, value)                                                              \
    if (fieldFits(hostSize, offsetof(ol_core_callbacks, field), sizeof(out.field))) {              \
        out.field = value;                                                                        \
        end = static_cast<uint32_t>(offsetof(ol_core_callbacks, field) + sizeof(out.field));      \
    }
    OL_WRITE_FIELD(reserved, 0u)
    OL_WRITE_FIELD(onFrame, core.onFrame)
    OL_WRITE_FIELD(onUiFrame, core.onUiFrame)
    OL_WRITE_FIELD(onGameCreate, core.onGameCreate)
    OL_WRITE_FIELD(onGameDestroy, core.onGameDestroy)
    OL_WRITE_FIELD(onShutdown, core.onShutdown)
    OL_WRITE_FIELD(onOverlayFrame, core.onOverlayFrame)
    OL_WRITE_FIELD(onKeyEvent, core.onKeyEvent)
    OL_WRITE_FIELD(onUiMessage, core.onUiMessage)
    OL_WRITE_FIELD(onItemGridEvent, core.onItemGridEvent)
    OL_WRITE_FIELD(onPluginPacket, core.onPluginPacket)
    OL_WRITE_FIELD(onSavedPageLoadBegin, core.onSavedPageLoadBegin)
    OL_WRITE_FIELD(onSavedPagePlace, core.onSavedPagePlace)
    OL_WRITE_FIELD(onSavedPageLoadEnd, core.onSavedPageLoadEnd)
    OL_WRITE_FIELD(onNativePageGridDimensions, core.onNativePageGridDimensions)
    OL_WRITE_FIELD(readPluginResource, core.readPluginResource)
    OL_WRITE_FIELD(onCheckInventoryPage, core.onCheckInventoryPage)
    OL_WRITE_FIELD(onDispatchMonsterDeath, core.onDispatchMonsterDeath)
    OL_WRITE_FIELD(onInventoryResolvePage, core.onInventoryResolvePage)
    OL_WRITE_FIELD(onInventoryLocalPageMove, core.onInventoryLocalPageMove)
    OL_WRITE_FIELD(onInventoryMovePageToStock, core.onInventoryMovePageToStock)
    OL_WRITE_FIELD(onInventoryMoveStockToPage, core.onInventoryMoveStockToPage)
    OL_WRITE_FIELD(onInventoryAcquirePageUse, core.onInventoryAcquirePageUse)
    OL_WRITE_FIELD(onInventoryReleasePageUse, core.onInventoryReleasePageUse)
    OL_WRITE_FIELD(onInventoryPageUseValid, core.onInventoryPageUseValid)
    OL_WRITE_FIELD(onInventoryPageCellOf, core.onInventoryPageCellOf)
    OL_WRITE_FIELD(onInventoryPageSnapshot, core.onInventoryPageSnapshot)
    OL_WRITE_FIELD(onInventoryPageSnapshotConsistent, core.onInventoryPageSnapshotConsistent)
    OL_WRITE_FIELD(onInventoryCharmContainerActive, core.onInventoryCharmContainerActive)
    OL_WRITE_FIELD(onInventoryInactiveCharmTint, core.onInventoryInactiveCharmTint)
    OL_WRITE_FIELD(onInventoryEvaluateItemPolicy, core.onInventoryEvaluateItemPolicy)
    OL_WRITE_FIELD(onPanelClassifyGridWidget, core.onPanelClassifyGridWidget)
    OL_WRITE_FIELD(onPanelApplyPageGrid, core.onPanelApplyPageGrid)
    OL_WRITE_FIELD(onPanelGridAcceptsPage, core.onPanelGridAcceptsPage)
    OL_WRITE_FIELD(onPanelPlayerPageOpenWithStockInventory, core.onPanelPlayerPageOpenWithStockInventory)
    OL_WRITE_FIELD(onSharedEventRunItemTooltipListeners, core.onSharedEventRunItemTooltipListeners)
    OL_WRITE_FIELD(onPanelVisitChildLayouts, core.onPanelVisitChildLayouts)
    OL_WRITE_FIELD(onKeybindEnumActions, core.onKeybindEnumActions)
    OL_WRITE_FIELD(onKeybindAssign, core.onKeybindAssign)
    OL_WRITE_FIELD(onKeybindClear, core.onKeybindClear)
    OL_WRITE_FIELD(onKeybindActionName, core.onKeybindActionName)
    OL_WRITE_FIELD(onKeybindKeyText, core.onKeybindKeyText)
    OL_WRITE_FIELD(onKeybindIsBound, core.onKeybindIsBound)
    OL_WRITE_FIELD(onKeybindPanelEvent, core.onKeybindPanelEvent)
    OL_WRITE_FIELD(onPanelVisitControllerRoutes, core.onPanelVisitControllerRoutes)
    OL_WRITE_FIELD(onPanelSetControllerRouteActive, core.onPanelSetControllerRouteActive)
    OL_WRITE_FIELD(tcpenvDeliverClientManifest, core.tcpenvDeliverClientManifest)
    OL_WRITE_FIELD(tcpenvClassifyOutgoing, core.tcpenvClassifyOutgoing)
    OL_WRITE_FIELD(tcpenvAdmit, core.tcpenvAdmit)
    OL_WRITE_FIELD(tcpenvIsAdmitted, core.tcpenvIsAdmitted)
    OL_WRITE_FIELD(tcpenvForgetClient, core.tcpenvForgetClient)
    OL_WRITE_FIELD(tcpenvReset, core.tcpenvReset)
    OL_WRITE_FIELD(isCustomTownLevel, core.isCustomTownLevel)
#undef OL_WRITE_FIELD
    out.structSize = end;
}

// On any attach error: every callback the host can see is null; structSize is
// left as the host set it. Writes nothing when callbacks is null.
inline void clearCallbacks(ol_core_callbacks* out) noexcept {
    if (out == nullptr) {
        return;
    }
    const uint32_t hostSize = out->structSize; // never read past it
#define OL_CLEAR_FIELD(field)                                     \
    if (fieldFits(hostSize, offsetof(ol_core_callbacks, field), sizeof(out->field))) { \
        out->field = {};                                          \
    }
    OL_CLEAR_FIELD(reserved)
    OL_CLEAR_FIELD(onFrame)
    OL_CLEAR_FIELD(onUiFrame)
    OL_CLEAR_FIELD(onGameCreate)
    OL_CLEAR_FIELD(onGameDestroy)
    OL_CLEAR_FIELD(onShutdown)
    OL_CLEAR_FIELD(onOverlayFrame)
    OL_CLEAR_FIELD(onKeyEvent)
    OL_CLEAR_FIELD(onUiMessage)
    OL_CLEAR_FIELD(onItemGridEvent)
    OL_CLEAR_FIELD(onPluginPacket)
    OL_CLEAR_FIELD(onSavedPageLoadBegin)
    OL_CLEAR_FIELD(onSavedPagePlace)
    OL_CLEAR_FIELD(onSavedPageLoadEnd)
    OL_CLEAR_FIELD(onNativePageGridDimensions)
    OL_CLEAR_FIELD(readPluginResource)
    OL_CLEAR_FIELD(onCheckInventoryPage)
    OL_CLEAR_FIELD(onDispatchMonsterDeath)
    OL_CLEAR_FIELD(onInventoryResolvePage)
    OL_CLEAR_FIELD(onInventoryLocalPageMove)
    OL_CLEAR_FIELD(onInventoryMovePageToStock)
    OL_CLEAR_FIELD(onInventoryMoveStockToPage)
    OL_CLEAR_FIELD(onInventoryAcquirePageUse)
    OL_CLEAR_FIELD(onInventoryReleasePageUse)
    OL_CLEAR_FIELD(onInventoryPageUseValid)
    OL_CLEAR_FIELD(onInventoryPageCellOf)
    OL_CLEAR_FIELD(onInventoryPageSnapshot)
    OL_CLEAR_FIELD(onInventoryPageSnapshotConsistent)
    OL_CLEAR_FIELD(onInventoryCharmContainerActive)
    OL_CLEAR_FIELD(onInventoryInactiveCharmTint)
    OL_CLEAR_FIELD(onInventoryEvaluateItemPolicy)
    OL_CLEAR_FIELD(onPanelClassifyGridWidget)
    OL_CLEAR_FIELD(onPanelApplyPageGrid)
    OL_CLEAR_FIELD(onPanelGridAcceptsPage)
    OL_CLEAR_FIELD(onPanelPlayerPageOpenWithStockInventory)
    OL_CLEAR_FIELD(onSharedEventRunItemTooltipListeners)
    OL_CLEAR_FIELD(onPanelVisitChildLayouts)
    OL_CLEAR_FIELD(onKeybindEnumActions)
    OL_CLEAR_FIELD(onKeybindAssign)
    OL_CLEAR_FIELD(onKeybindClear)
    OL_CLEAR_FIELD(onKeybindActionName)
    OL_CLEAR_FIELD(onKeybindKeyText)
    OL_CLEAR_FIELD(onKeybindIsBound)
    OL_CLEAR_FIELD(onKeybindPanelEvent)
    OL_CLEAR_FIELD(onPanelVisitControllerRoutes)
    OL_CLEAR_FIELD(onPanelSetControllerRouteActive)
    OL_CLEAR_FIELD(tcpenvDeliverClientManifest)
    OL_CLEAR_FIELD(tcpenvClassifyOutgoing)
    OL_CLEAR_FIELD(tcpenvAdmit)
    OL_CLEAR_FIELD(tcpenvIsAdmitted)
    OL_CLEAR_FIELD(tcpenvForgetClient)
    OL_CLEAR_FIELD(tcpenvReset)
    OL_CLEAR_FIELD(isCustomTownLevel)
#undef OL_CLEAR_FIELD
}

} // namespace openloader::internal
