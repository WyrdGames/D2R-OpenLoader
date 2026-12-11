/*
 * test_ops_aggregate.cpp — Op engine: aggregate tests (no cases yet).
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
    return wsfake::finish("Op aggregate tests");
}
