/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/handoff.h"
#include <cstring>
#include <vector>

namespace ol::mapper {

namespace {
std::vector<HandoffProfile*>& profiles() {
    static std::vector<HandoffProfile*> s;
    return s;
}
} // namespace

void registerProfile(HandoffProfile* profile) {
    profiles().push_back(profile);
}

HandoffProfile* findProfile(const char* name) {
    for (auto* p : profiles()) {
        if (p->name && std::strcmp(p->name, name) == 0)
            return p;
    }
    return nullptr;
}

HandoffProfile* defaultProfile() {
    auto& ps = profiles();
    if (ps.size() == 1)
        return ps[0];
    return nullptr;
}

int profileCount() {
    return static_cast<int>(profiles().size());
}

} // namespace ol::mapper
