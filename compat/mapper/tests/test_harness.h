/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_TEST_HARNESS_H
#define OL_MAPPER_TEST_HARNESS_H

#include <cstdio>
#include <cstdlib>
#include <string>

namespace mt {

inline int g_run    = 0;
inline int g_fail   = 0;
inline int g_skip   = 0;

#define MT_CHECK(expr)                                                       \
    do {                                                                      \
        ++mt::g_run;                                                          \
        if (!(expr)) {                                                        \
            ++mt::g_fail;                                                     \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                         #expr);                                              \
        }                                                                     \
    } while (0)

#define MT_CHECK_EQ(a, b)                                                    \
    do {                                                                      \
        ++mt::g_run;                                                          \
        if ((a) != (b)) {                                                     \
            ++mt::g_fail;                                                     \
            std::fprintf(stderr, "  FAIL %s:%d: %s != %s\n", __FILE__,        \
                         __LINE__, #a, #b);                                   \
        }                                                                     \
    } while (0)

#define MT_CHECK_STR_CONTAINS(haystack, needle)                              \
    do {                                                                      \
        ++mt::g_run;                                                          \
        if (std::string(haystack).find(needle) == std::string::npos) {        \
            ++mt::g_fail;                                                     \
            std::fprintf(stderr, "  FAIL %s:%d: \"%s\" not in \"%s\"\n",      \
                         __FILE__, __LINE__, needle, (haystack).c_str());     \
        }                                                                     \
    } while (0)

#define MT_RUN(fn)                                                           \
    do {                                                                      \
        std::fprintf(stdout, "  %s ...\n", #fn);                              \
        std::fflush(stdout);                                                  \
        fn();                                                                 \
    } while (0)

#define MT_SKIP(fn, reason)                                                  \
    do {                                                                      \
        ++mt::g_skip;                                                         \
        std::fprintf(stdout, "  SKIP %s (%s)\n", #fn, reason);               \
        std::fflush(stdout);                                                  \
    } while (0)

} // namespace mt

#endif
