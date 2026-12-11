/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_LAUNCH_ENV_H
#define OL_MAPPER_LAUNCH_ENV_H

#include "ol_mapper/cli.h"

#include <string>

namespace ol::mapper {

// Enters --game-dir and exports it and --mod for the host and compat core; gameRoot is empty without --game-dir.
bool applyLaunchEnvironment(const CliArgs& args, std::string& gameRoot);

} // namespace ol::mapper

#endif
