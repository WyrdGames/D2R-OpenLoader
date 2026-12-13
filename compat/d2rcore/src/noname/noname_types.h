// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef OL_CR_NONAME_TYPES_H
#define OL_CR_NONAME_TYPES_H

namespace ol::cr::noname {

struct AutomapSettings {
    bool show_area_name           = true;
    bool show_game_version        = false;
    bool show_game_difficulty     = true;
    bool show_game_ip_address     = true;
    bool show_game_type_expansion = false;
    bool show_game_id             = true;
    bool show_current_mod         = true;
};

struct LocaleCode {
    char value[32] = {};
};

} // namespace ol::cr::noname

extern "C" void ol_cr_noname_apply_rotw_legacy_graphics_keybind(void);

#endif
