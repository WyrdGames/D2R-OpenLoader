/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_STATIC_TLS_H
#define OL_MAPPER_STATIC_TLS_H

#include "ol_mapper/tls.h"
#include <cstdint>
#include <string>

namespace ol::mapper {

#ifdef _WIN32

struct StaticTlsResult {
    bool        ok{false};
    std::string diagnostic;
};

// Loads and pins ol_tls_host.dll, loads the image template into its static TLS block on every thread and writes its index into the image slot.
StaticTlsResult installStaticTls(uint8_t* imageBase, const TlsLayout& tls);

// Forwards thread attach and detach to the image callbacks; call once the image pages carry their final protection.
void bindStaticTls(uint8_t* imageBase, const TlsLayout& tls);

void unbindStaticTls();

#endif

} // namespace ol::mapper

#endif
