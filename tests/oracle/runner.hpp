// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "replay.hpp"
#include "trace.hpp"

#include <string>

namespace oracle {

struct RunOptions {
    std::string results_path;
    std::string stderr_path;
    size_t batch = 4096;
    unsigned timeout_s = 10;
};

std::string result_line(const Call &c, const Outcome &o);

// Replays every call in seq order with fork checkpoints, writing one result line per call; false on a setup error.
bool run_isolated(const Trace &trace, Engine &engine, const RunOptions &opt, std::string *error);

} // namespace oracle
