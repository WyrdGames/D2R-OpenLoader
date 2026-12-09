/*
 * cr_harness.hpp — Zero-dependency synthetic mock binding harness
 * for clean-room D2RCore seam tests.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_TESTS_CR_HARNESS_HPP
#define OPENLOADER_COMPAT_D2RCORE_TESTS_CR_HARNESS_HPP

#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cr_test {

inline int g_tests_run    = 0;
inline int g_tests_failed = 0;

#define CR_CHECK(expr)                                                        \
    do {                                                                       \
        ++cr_test::g_tests_run;                                                \
        if (!(expr)) {                                                         \
            ++cr_test::g_tests_failed;                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,       \
                         #expr);                                               \
        }                                                                      \
    } while (0)

#define CR_CHECK_EQ(a, b)                                                     \
    do {                                                                       \
        ++cr_test::g_tests_run;                                                \
        if ((a) != (b)) {                                                      \
            ++cr_test::g_tests_failed;                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s\n", __FILE__,           \
                         __LINE__, #a, #b);                                    \
        }                                                                      \
    } while (0)

inline void stub_fn(void) {}
inline void stub_fn2(void) {}

inline void populate_sample_bindings(ol::cr::Bindings &b) {
    b.set_fn("game.fn.get_console", &stub_fn);
    int dummy_var = 42;
    b.set_var("game.var.debug_disabled", &dummy_var);
    b.set_field("game.field.unit_kind", 0x10);
    b.set_const("game.const.unit_kind_player", 0);
    b.set_const("game.const.unit_kind_monster", 1);
    b.set_const("game.const.unit_kind_item", 2);
}

inline void populate_sample_exports(ol::cr::ExportTable &t) {
    t.register_export(1, "Version", &stub_fn);
    t.register_export(2, "HasActiveMod", &stub_fn2);
}

} // namespace cr_test

#endif /* OPENLOADER_COMPAT_D2RCORE_TESTS_CR_HARNESS_HPP */
