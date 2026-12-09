/* SPDX-License-Identifier: MIT
 * The plugin-facing Open API v1 headers and the host backend headers compile
 * together in one translation unit (C11; header_coexist.cpp is the C++20 twin).
 * host/backend/units.h names its area record ol_units_area_info so that it does
 * not collide with client_world.h's ol_area_info.
 */
#include <openloader/api.h>
#include <openloader/hooks.h>
#include <openloader/research.h>
#include <openloader/presentation.h>
#include <openloader/client_world.h>
#include <openloader/net.h>
#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>
#include <openloader/host/backend/boot.h>
#include <openloader/host/backend/data_items.h>
#include <openloader/host/backend/input.h>
#include <openloader/host/backend/lifecycle.h>
#include <openloader/host/backend/net.h>
#include <openloader/host/backend/replication.h>
#include <openloader/host/backend/ui.h>
#include <openloader/host/backend/units.h>

#include <stdint.h>

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_area_info) == 32u, "client_world ol_area_info");
OL_STATIC_ASSERT(OL_UNITS_AREA_INFO_V1_SIZE == 24u, "backend ol_units_area_info");
#endif

int main(void) {
    ol_area_info view;
    ol_units_area_info backend;
    view.structSize = (uint32_t)sizeof(view);
    backend.structSize = OL_UNITS_AREA_INFO_V1_SIZE;
    return (view.structSize == 32u && backend.structSize == 24u) ? 0 : 1;
}
