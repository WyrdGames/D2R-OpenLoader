/*
 * test_ops_write.cpp — Op engine: write tests (no cases yet).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "ws_fake_game.hpp"

int main() {
    {
        wsfake::World world;
        CR_CHECK(world.ready());
    }
    return wsfake::finish("Op write tests");
}
