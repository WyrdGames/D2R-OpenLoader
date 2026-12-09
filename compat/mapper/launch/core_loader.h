/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_CORE_LOADER_H
#define OL_MAPPER_CORE_LOADER_H

#ifdef _WIN32

#include <openloader/host/attach.h>
#include <cstdint>
#include <string>

namespace ol::mapper {

struct CoreModule {
    void*                              handle{nullptr};
    ol_host_get_interface_version_fn   getVersion{nullptr};
    ol_host_attach_fn                  attach{nullptr};
    ol_host_detach_fn                  detach{nullptr};
};

struct CoreLoadResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
    CoreModule  module;
};

CoreLoadResult loadCore(const std::string& dir);
void unloadCore(CoreModule& m);

} // namespace ol::mapper

#endif // _WIN32
#endif
