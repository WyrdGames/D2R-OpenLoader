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

struct AttachCheck {
    int32_t status = OL_OK;
    const char* reason = nullptr; // static text for the log line, null on OL_OK
};

// The fail-closed input check of ol_host_attach, in its fixed order:
// null pointers, struct sizes, interface version, reserved fields, image
// bounds, image key, manifest path, image hash. Reads only v1 fields, all of
// which lie inside a structSize that passed the size check.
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
    if (info->moduleBase == nullptr || info->moduleSize == 0) {
        return {OL_ERR_INVALID_ARG, "moduleBase/moduleSize missing"};
    }
    if (reinterpret_cast<uintptr_t>(info->moduleBase) > UINTPTR_MAX - info->moduleSize) {
        return {OL_ERR_INVALID_ARG, "moduleBase + moduleSize overflows"};
    }
    if (!isValidImageKey(cstrView(info->imageKey))) {
        return {OL_ERR_INVALID_ARG, "imageKey must be 1..64 of [A-Za-z0-9_.-]"};
    }
    if (cstrView(info->manifestPath).empty()) {
        return {OL_ERR_INVALID_ARG, "manifestPath missing"};
    }
    if (!isValidImageHash(cstrView(info->imageHash))) {
        return {OL_ERR_INVALID_ARG, "imageHash must be empty or 64 lowercase hex digits"};
    }
    return {};
}

// Copies the fields the host supplied (those inside its structSize) and
// leaves every later field null. The copy's structSize is the number of
// bytes copied. Call only after checkAttachInputs passed.
[[nodiscard]] inline ol_host_services snapshotServices(const ol_host_services& host) noexcept {
    ol_host_services copy{};
    const size_t n = host.structSize < sizeof(ol_host_services) ? host.structSize : sizeof(ol_host_services);
    std::memcpy(&copy, &host, n);
    copy.structSize = static_cast<uint32_t>(n);
    return copy;
}

// Writes the core's callbacks into the host's buffer: only the bytes that fit
// in both, zero-filled first; structSize becomes the number of bytes written.
inline void writeCallbacks(ol_core_callbacks& out, const ol_core_callbacks& core) noexcept {
    const size_t n = out.structSize < sizeof(ol_core_callbacks) ? out.structSize : sizeof(ol_core_callbacks);
    ol_core_callbacks staged = core;
    staged.structSize = static_cast<uint32_t>(n);
    staged.reserved = 0;
    std::memset(&out, 0, n);
    std::memcpy(&out, &staged, n);
}

// On any attach error: every callback the host can see is null; structSize is
// left as the host set it. Writes nothing when callbacks is null.
inline void clearCallbacks(ol_core_callbacks* out) noexcept {
    if (out == nullptr) {
        return;
    }
    const uint32_t hostSize = out->structSize;
    const size_t n = hostSize < sizeof(ol_core_callbacks) ? hostSize : sizeof(ol_core_callbacks);
    if (n > sizeof(uint32_t)) {
        std::memset(reinterpret_cast<unsigned char*>(out) + sizeof(uint32_t), 0, n - sizeof(uint32_t));
    }
}

} // namespace openloader::internal
