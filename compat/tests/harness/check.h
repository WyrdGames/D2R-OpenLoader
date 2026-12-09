#pragma once

#include <cstdio>

namespace ol_compat_test {

inline int g_failures = 0;
inline int g_checks = 0;

} // namespace ol_compat_test

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++ol_compat_test::g_checks;                                                      \
        if (!(cond)) {                                                                   \
            ++ol_compat_test::g_failures;                                                \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            std::fflush(stdout);                                                         \
        }                                                                                \
    } while (0)
