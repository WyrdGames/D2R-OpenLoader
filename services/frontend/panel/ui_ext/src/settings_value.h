/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Settings values as TOML value text [UI-09]: what the host shows and edits,
// what the defaults are written in, and how they map to a plugin's typed
// config table. Internal to the UI-ext service.
#pragma once

#include <openloader/ui_ext/ui_ext_service.h>

#include <string>
#include <vector>

namespace openloader::ui_ext {

// TOML value text for one setting kind: BOOL true/false; INT and COLOR an
// integer (decimal, or 0x hex; COLOR 0..0xFFFFFFFF); FLOAT a finite float
// or integer; CHOICE, STRING and HOTKEY a basic "..." or literal '...'
// string. false for anything else (HEADER included).
[[nodiscard]] bool ParseSettingValue(uint32_t kind, const char* text, ConfigValue& out);

// INT and FLOAT within [minValue, maxValue] (when max > min), CHOICE one of
// the choices. OL_ERR_INVALID_ARG otherwise.
[[nodiscard]] ol_result CheckSettingRange(uint32_t kind, double minValue, double maxValue,
                                          const std::vector<std::string>& choices, const ConfigValue& v) noexcept;

// The config type a setting kind is stored as (FLOAT also accepts an
// integer already in the table).
[[nodiscard]] bool SettingAcceptsType(uint32_t kind, ConfigType type) noexcept;

[[nodiscard]] bool SameConfigValue(const ConfigValue& a, const ConfigValue& b) noexcept;

// Canonical TOML value text.
[[nodiscard]] std::string FormatConfigValue(const ConfigValue& v);

} // namespace openloader::ui_ext
