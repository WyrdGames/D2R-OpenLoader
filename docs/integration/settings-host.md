# The `[d2rcore.*]` settings host provider

The compat groups read a mod's `d2rloader.toml` through host bindings. `SettingsHost`
(`compat/d2rcore/host/`, header `openloader/compat/settings_host.hpp`, library `ol_cr_combat_host`) serves them, so a host
supplies the active mod's file and paths. Without it every consumer runs on its built-in default.

## Wiring

```cpp
ModSettingsFile file(modSettingsPath);                    // empty path: no mod
SettingsHost host({&file, &log, utf8SettingsPath, utf8DataDir});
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

`core.paths.mod_settings_file` and `core.paths.mod_data_dir` give the two paths; the UI group reads `[d2rcore.fonts]`
through them.

A file that does not parse, or holds a value of the wrong type or range, is rejected whole: the previous good settings
stay, or the defaults before any good load. The save format never changes after the first `Refresh`.

## Keys with no consumer yet

`d2rcore.player.always_enable_rotw_legacy_graphics_keybind`, `d2rcore.player.enable_respec` and every `d2rcore.automap.*`
key are not read. `display_item_levels` is served but the items group does not use it.
`d2rloader.advanced.suppress_global_extensions` is not a compat setting: it belongs to the host's plugin load order.
