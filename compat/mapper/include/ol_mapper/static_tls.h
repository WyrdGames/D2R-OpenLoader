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

// Holds the loader lock so bind or unbind and the process callbacks never interleave with a thread's attach or detach; needs a successful installStaticTls.
class LoaderLock {
public:
    LoaderLock();
    ~LoaderLock();
    LoaderLock(const LoaderLock&) = delete;
    LoaderLock& operator=(const LoaderLock&) = delete;

private:
    uintptr_t lockToken_{};
};

#endif

} // namespace ol::mapper

#endif
