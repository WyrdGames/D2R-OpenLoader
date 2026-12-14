#ifndef OPENLOADER_COMPAT_D2RCORE_TCPIP_H
#define OPENLOADER_COMPAT_D2RCORE_TCPIP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_COMPAT_TCPIP_DIFFICULTY_NORMAL    0x1u
#define OL_COMPAT_TCPIP_DIFFICULTY_NIGHTMARE 0x2u
#define OL_COMPAT_TCPIP_DIFFICULTY_HELL      0x4u

#define OL_COMPAT_SELECTED_CHAR_NAME_MAX 64u
#define OL_COMPAT_SELECTED_CHAR_REF_MAX  64u

typedef struct ol_compat_selected_character {
    bool    selected;
    bool    offline;
    uint8_t class_id;
    uint8_t level;
    uint8_t difficulty_mask;
    uint8_t ref_size;
    uint8_t ref[OL_COMPAT_SELECTED_CHAR_REF_MAX];
    char    name[OL_COMPAT_SELECTED_CHAR_NAME_MAX];
} ol_compat_selected_character_t;

void ol_compat_set_tcpip_host_port(uint16_t port);
uint16_t ol_compat_get_tcpip_host_port(void);
uint32_t ol_compat_tcpip_join_attempts(void);
int32_t ol_compat_tcpip_listener_state(uint16_t *port, int32_t *error, uint32_t *generation);
bool ol_compat_get_selected_offline_character(ol_compat_selected_character_t *out);

#ifdef __cplusplus
}
#endif

#endif
