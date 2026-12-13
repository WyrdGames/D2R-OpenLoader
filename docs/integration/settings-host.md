# The `[d2rcore.*]` settings host provider

The compat groups read a mod's `d2rloader.toml` through host bindings. `SettingsHost`
(`compat/d2rcore/host/`, header `openloader/compat/settings_host.hpp`, library `ol_cr_combat_host`) serves them, so a host
supplies the active mod's file and paths. Without it every consumer runs on its built-in default.

## Wiring

```cpp
ModSettingsFile file(modSettingsPath);                    // empty path: no mod
SettingsHost host({&file, &log, utf8SettingsPath, utf8DataDir, utf8ModName});
host.Refresh();                                           // before registration: it fixes the save format
host.Install();                                           // one host at a time
for (const HostBinding& b : SettingsHost::Table()) ...    // or SettingsHost::Bind(bindings), before ol_cr_register_all
...
host.Refresh();                                           // on every data reload
host.Uninstall();                                         // at detach, once no export can run
```

The same `ModSettingsFile` also serves `CombatHost` (`combat-host.md`).

## Keys

| Key | Binding | Default |
|---|---|---|
| `d2rcore.save_format.mode` | `core.settings.save_format_extended` | `"retail"` |
| `d2rcore.stash.add_shared_tabs` | `core.settings.add_shared_tabs` | 0 |
| `d2rcore.stash.set_materials_limit` | `core.settings.stash_set_materials_limit` | 99 |
| `d2rcore.items.show_ground_sockets` | `svc.settings.items` | false |
| `d2rcore.items.display_item_levels` | `svc.settings.items` | false |
| `d2rcore.items.item_stat_ranges` | `svc.settings.items` | true |
| `d2rcore.items.maximum_sockets` | `svc.settings.items` | true |
| `d2rcore.items.floor_item_display_limit` | `core.config.floor_item_display_limit` | 32 |
| `d2rcore.player.enable_respec` | `core.settings.player_enable_respec` | false |
| `d2rcore.player.always_enable_rotw_legacy_graphics_keybind` | `core.settings.player_always_enable_rotw_legacy_graphics_keybind` | false |
| `d2rcore.automap.show_area_name` | `core.settings.automap` | true |
| `d2rcore.automap.show_game_version` | `core.settings.automap` | false |
| `d2rcore.automap.show_game_difficulty` | `core.settings.automap` | true |
| `d2rcore.automap.show_game_ip_address` | `core.settings.automap` | true |
| `d2rcore.automap.show_game_type_expansion` | `core.settings.automap` | false |
| `d2rcore.automap.show_game_id` | `core.settings.automap` | true |
| `d2rcore.automap.show_current_mod` | `core.settings.automap` | true |
| `d2rloader.always_generate_new_maps` (alias `rl.always_generate_new_maps`) | `core.settings.always_generate_new_maps` | false |
| `d2rloader.text_locale` (aliases `d2rcore.locale.text_locale`, `rl.text_locale`) | `core.settings.text_locale`, `core.config.text_locale` | `""` |
| `d2rloader.audio_locale` (aliases `d2rcore.locale.audio_locale`, `rl.audio_locale`) | `core.settings.audio_locale`, `core.config.audio_locale` | `""` |

`core.paths.mod_settings_file`, `core.paths.mod_data_dir`, and `core.mod.name` expose the active mod's settings path,
data root, and `SettingsHostSources::modName` (`""` without a mod); the UI group reads `[d2rcore.fonts]` through the
path bindings and the automap reads `core.mod.name`. When both an alias and a canonical key are set, the canonical key
wins (`rl.*` < `d2rcore.locale.*` < `d2rloader.*`).

A file that does not parse, or holds a value of the wrong type or range, is rejected whole: the previous good settings
stay, or the defaults before any good load. The save format never changes after the first `Refresh`.
`core.settings.text_locale` and `core.settings.audio_locale` are race-free `OL_CR_BIND_FN` getters returning a by-value
`LocaleCode` snapshot under the host's mutex. The legacy `core.config.text_locale` and `core.config.audio_locale`
bindings remain exposed as unlocked `OL_CR_BIND_VAR` NUL-terminated buffers, so `Refresh` must not run concurrently
with legacy readers (they are read during startup before reloads).

## Non-compat keys

`d2rloader.advanced.suppress_global_extensions` is not a compat setting: it belongs to the host's plugin load order.
