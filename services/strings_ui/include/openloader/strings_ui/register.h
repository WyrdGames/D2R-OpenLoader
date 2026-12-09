/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Registration entry points of the strings UI service (internal: the core's
// composition calls these; plugins see only the ol_strings_ui_api table).
#pragma once

#include <openloader/strings_ui/strings_ui_service.h>

namespace openloader::strings_ui {

// Bind the host backend (NULL: unbound; the table still answers, queries
// OL_ERR_UNSUPPORTED) and return the process-wide ol_strings_ui_api table.
// resolvers maps ol_unit / ol_table handles (see Resolvers); localization
// (may be NULL) is the table getStringToSink reads before the providers.
// The returned pointer stays valid for the process.
const ol_strings_ui_api* register_strings_ui_service(const ol_strings_ui_backend* backend, void* userData,
                                                     const Resolvers& resolvers,
                                                     const ol_localization_api* localization) noexcept;
// Detach the backend; the table then answers OL_ERR_UNAVAILABLE.
void unregister_strings_ui_service() noexcept;
// The process-wide service behind register_strings_ui_service.
StringsUiService& strings_ui_service_instance() noexcept;

// Resolvers over the Wave 1 units service (ol_unit handles) and the Open
// API v1 data service (ol_table names). Defined by ol_strings_ui_bridge.
Resolvers wave1_resolvers() noexcept;

} // namespace openloader::strings_ui
