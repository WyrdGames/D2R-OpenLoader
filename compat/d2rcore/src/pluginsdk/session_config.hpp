/*
 * session_config.hpp - What the handoff tells the PluginSDK group about the session.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_SESSION_CONFIG_HPP
#define OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_SESSION_CONFIG_HPP

#include <string_view>

namespace ol::cr::pluginsdk {

/* The active mod's folder name as UTF-8; empty means no mod is active. */
void set_active_mod(std::string_view utf8_name);

} // namespace ol::cr::pluginsdk

#endif /* OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_SESSION_CONFIG_HPP */
