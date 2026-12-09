/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/strings_ui/register.h>

namespace openloader::strings_ui {

namespace {
StringsUiService& Instance() noexcept {
    static StringsUiService service;
    return service;
}
} // namespace

const ol_strings_ui_api* register_strings_ui_service(const ol_strings_ui_backend* backend, void* userData,
                                                     const Resolvers& resolvers,
                                                     const ol_localization_api* localization) noexcept {
    StringsUiService& s = Instance();
    s.SetResolvers(resolvers);
    s.SetLocalization(localization);
    if (!s.SetBackend(backend, userData)) s.SetBackend(nullptr, nullptr);
    SetCurrentService(&s);
    return s.Table();
}

void unregister_strings_ui_service() noexcept {
    StringsUiService& s = Instance();
    if (CurrentService() == &s) SetCurrentService(nullptr);
    s.SetBackend(nullptr, nullptr);
}

StringsUiService& strings_ui_service_instance() noexcept { return Instance(); }

} // namespace openloader::strings_ui
