#include <openloader/host/attach.h>

#include "../boot/boot.hpp"
#include "../runtime/runtime.hpp"

#include <atomic>
#include <cstring>

namespace {

std::atomic<bool> g_attached{false};

bool isNonEmptyString(const char* value) {
    return value != nullptr && value[0] != '\0';
}

}

extern "C" {

OL_HOST_API int32_t OL_CALL ol_host_attach(
    const ol_host_attach_info* info,
    const ol_host_services* services,
    ol_core_callbacks* outCallbacks) {
    if (info == nullptr || services == nullptr || outCallbacks == nullptr) {
        return OL_ERR_INVALID_ARG;
    }

    if (info->structSize != sizeof(ol_host_attach_info) ||
        services->structSize != sizeof(ol_host_services) ||
        outCallbacks->structSize != sizeof(ol_core_callbacks)) {
        return OL_ERR_BAD_STRUCT_SIZE;
    }

    if (info->interfaceVersion != OL_HOST_ATTACH_INTERFACE_VERSION) {
        return OL_ERR_UNSUPPORTED_VERSION;
    }

    if (info->moduleBase == nullptr || info->moduleSize == 0 ||
        !isNonEmptyString(info->imageKey) || !isNonEmptyString(info->manifestPath)) {
        return OL_ERR_INVALID_ARG;
    }

    bool expected = false;
    if (!g_attached.compare_exchange_strong(expected, true)) {
        return OL_ERR_ALREADY_ATTACHED;
    }

    const uint32_t cbSize = outCallbacks->structSize;
    std::memset(outCallbacks, 0, sizeof(ol_core_callbacks));
    outCallbacks->structSize = cbSize;

    openloader::boot::init(*info, *services);
    openloader::runtime::attach(*info, *outCallbacks);
    return OL_OK;
}

OL_HOST_API int32_t OL_CALL ol_host_detach(void) {
    bool expected = true;
    if (!g_attached.compare_exchange_strong(expected, false)) {
        return OL_ERR_NOT_ATTACHED;
    }

    openloader::runtime::detach();
    openloader::boot::shutdown();
    return OL_OK;
}

OL_HOST_API int32_t OL_CALL ol_host_get_stats(ol_host_stats* outStats) {
    if (outStats == nullptr) {
        return OL_ERR_INVALID_ARG;
    }
    if (outStats->structSize != sizeof(ol_host_stats)) {
        return OL_ERR_BAD_STRUCT_SIZE;
    }
    const uint32_t savedSize = outStats->structSize;
    std::memset(outStats, 0, sizeof(ol_host_stats));
    outStats->structSize = savedSize;
    openloader::runtime::getStats(*outStats);
    return OL_OK;
}

}
