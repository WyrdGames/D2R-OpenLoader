/* HDR: the public host headers compile as strict C11. */
#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>

int ol_hdr_c11_anchor(void);
int ol_hdr_c11_anchor(void) {
    ol_host_attach_info info = {0};
    info.structSize = OL_HOST_ATTACH_INFO_V1_SIZE;
    return OL_STRUCT_HAS_FIELD(&info, ol_host_attach_info, imageHash) ? 0 : 1;
}
