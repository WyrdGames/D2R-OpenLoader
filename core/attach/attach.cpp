#include <openloader/host/attach.h>

#include "session.hpp"

#include <openloader_internal/attach_contract.h>

extern "C" {

OL_HOST_API uint32_t OL_CALL ol_host_get_interface_version(void) noexcept {
    return openloader::internal::kCoreInterfaceVersion;
}

OL_HOST_API int32_t OL_CALL ol_host_attach(const ol_host_attach_info* info, const ol_host_services* services,
                                           ol_core_callbacks* outCallbacks) noexcept {
    return openloader::attach::attachSession(info, services, outCallbacks);
}

OL_HOST_API int32_t OL_CALL ol_host_detach(void) noexcept {
    return openloader::attach::detachSession();
}

}
