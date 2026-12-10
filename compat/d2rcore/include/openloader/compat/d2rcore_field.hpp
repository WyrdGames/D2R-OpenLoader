/*
 * d2rcore_field.hpp — Game struct fields that know whether they are bound.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#ifndef OPENLOADER_COMPAT_D2RCORE_FIELD_HPP
#define OPENLOADER_COMPAT_D2RCORE_FIELD_HPP

#include "openloader/compat/d2rcore_record.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <mutex>
#include <set>
#include <string>

namespace ol::cr {

// Reaching an unbound field means a caller skipped its check, so this stops rather than use offset 0.
struct Field {
    intptr_t    off   = 0;
    bool        bound = false;
    const char* name  = "";

    operator intptr_t() const {
        if (!bound) {
            std::fprintf(stderr, "unbound field %s was accessed\n", name);
            record::fatal_hard(0, name);
            std::abort();
        }
        return off;
    }
};

inline Field find_field(const ol_cr_bindings_t* b, const char* name) {
    return {ol_cr_bindings_get_field(b, name), ol_cr_bindings_is_bound(b, name, OL_CR_BIND_FIELD), name};
}

inline char* field_at(const void* base, intptr_t off) {
    return const_cast<char*>(static_cast<const char*>(base)) + off;
}

/* Reports each export's missing binding once. */
class UnboundLog {
public:
    using Sink = void (*)(const char*);

    bool ready(const char* exportName, std::initializer_list<Field> fields, Sink sink) {
        for (const Field& f : fields) {
            if (f.bound) continue;
            report(exportName, f.name, sink);
            return false;
        }
        return true;
    }

    void report(const char* exportName, const char* binding, Sink sink) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!seen_.insert(std::string(exportName) + '|' + binding).second) return;
        }
        char line[192];
        std::snprintf(line, sizeof(line), "%s: %s is unbound; the added behaviour is skipped.",
                      exportName, binding);
        if (sink) sink(line);
        else std::fprintf(stderr, "%s\n", line);
    }

    void reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        seen_.clear();
    }

private:
    std::mutex mutex_;
    std::set<std::string> seen_;
};

} // namespace ol::cr

#endif /* OPENLOADER_COMPAT_D2RCORE_FIELD_HPP */
