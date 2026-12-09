#pragma once

// What the boot lane's attach step has to install, decided from Settings alone (host-neutral, header-only).

#include <openloader_boot/settings.hpp>

namespace openloader::boot {

// [boot] attach_hooks, or [boot] dialog_sites while no_dialogs is on.
[[nodiscard]] inline bool wantsAttachHooks(const Settings& settings) noexcept {
    return !settings.attachHooks.empty() || (settings.noDialogs && !settings.dialogSites.empty());
}

// Any [[guards.sites]] entry configured (enabled or not: a disabled list still reports OL-GUARDS-DISABLED).
[[nodiscard]] inline bool wantsGuards(const Settings& settings) noexcept {
    return !settings.guardSettings.guards.empty();
}

// Nothing configured: the attach step returns before any hook-state line (OL-HOOKS-DISABLED, attach-phase-closed),
// so a quiet boot logs no WARN or ERROR.
[[nodiscard]] inline bool attachStepIsQuiet(const Settings& settings) noexcept {
    return !wantsAttachHooks(settings) && !wantsGuards(settings);
}

// The guard settings the attach step installs: [guards] plus the live no_dialogs value (config or environment).
[[nodiscard]] inline guards::GuardSettings effectiveGuardSettings(const Settings& settings) {
    guards::GuardSettings out = settings.guardSettings;
    out.noDialogs = settings.noDialogs;
    return out;
}

} // namespace openloader::boot
