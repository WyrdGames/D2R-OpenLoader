/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_HANDOFF_H
#define OL_MAPPER_HANDOFF_H

#include <cstdint>

namespace ol::mapper {

struct ImportRedirect {
    const char* originalDll;
    const char* redirectDll;
};

struct HandoffProfile {
    const char*          name;
    const char*          imageKey;
    const ImportRedirect* importRedirects;
    int (*populateAttachInfo)(void* info, void* profileContext);
    void (*teardown)(void* profileContext);
    void* context;
};

void registerProfile(HandoffProfile* profile);
HandoffProfile* findProfile(const char* name);
HandoffProfile* defaultProfile();
int profileCount();

} // namespace ol::mapper

#endif
