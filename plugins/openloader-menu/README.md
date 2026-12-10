# plugins/openloader-menu

The OpenLoader offline title menu. It adds **no hooks** and only uses the public Open API tables:
`ol_core_api` (`<openloader/api.h>`), `ol_ui_api` and `ol_localization_api`
(`<openloader/presentation.h>`), `ol_ui_ext_api` (`<openloader/client/ui_ext.h>`) and
`ol_net_api` (`<openloader/net.h>`).

| Entry | What it does |
|---|---|
| **Offline Play** | Shows the host panel named by `offline_panel` through `ol_ui_api` and raises the named event `openloader-menu.offline_play`. |
| **Direct TCP/IP** | Opens the dialog panel (`dialog_layout`), validates the typed `host:port`, `a.b.c.d:port` or `[v6]:port`, and asks the host's net backend for a Direct Join (`requestDirectJoin`) to that d2rgs server. Join progress (`OL_EVENT_JOIN_STATE`) shows in the dialog; Cancel leaves a join in progress. |
| **Settings & Plugins** | Opens the plugin's settings page in the options menu (`openSettingsPage`). |
| **Exit** | Raises the named event `openloader-menu.exit` and runs `exit_command` through the console when set. |

There is no server list, no game browser and no registry: the address field is empty until the
user types an address, and the only address kept is the user's own last one (`last_endpoint`,
when `remember_endpoint` is on). Nothing is sent anywhere until the user presses Join (DC-1).

## Title state

The menu is installed while the session is `OL_PHASE_RUNNING` and the UI modes include
`OL_UI_MODE_FRONTEND` without `OL_UI_MODE_IN_GAME` or `OL_UI_MODE_LOADING`. It is checked on
`OL_EVENT_READY`, on every `OL_EVENT_UI_MODE` and, for a late load, on a posted UI-thread task.
Installing registers one layout patch on `title_layout` (a container and one button per entry
under `title_anchor`), a click listener for it, and the hidden dialog panel with its listener.
Leaving the title state, applying the settings page and unloading remove all of them.

## Degradation

- No `ol_ui_api` or no `ol_ui_ext_api`: one INFO line; the plugin loads and stays inert.
- No Direct Join in the session (`OL_CAP_DIRECT_JOIN` clear) or no dialog layout: one line; the
  menu has no Direct TCP/IP entry.
- A refused layout patch: one WARN line for the session; the next title entry tries again.
- No localization service: the English text of `src/menu_strings.hpp` is used.

## Configuration (the plugin's own table in `OpenLoader.toml`)

```toml
enabled = true                                 # show the menu
wire_profile = "vanilla"                       # or "aligned_vitals", offered in the d2rgs handshake
remember_endpoint = true                       # keep the last Direct TCP/IP address
title_layout = "MainMenu"                      # the host's title layout name
title_anchor = "Root"                          # widget path the menu is added under
offline_panel = "CharacterSelect"              # the host panel Offline Play shows
dialog_layout = "openloader-menu/direct_join.json"
exit_command = ""                              # console line Exit runs; empty = event only
```

The dialog layout ships as `data/direct_join.json` and is copied next to the built module as
`openloader-menu/direct_join.json`. Its widgets are `Address`, `Status`, `Join` and `Cancel`.

Strings are registered for every locale under `openloader-menu.*` keys
(`src/menu_strings.hpp`), so a translation plugin can override them.

The contract suite is `tests/contract/menu/` (a fake host over the same public tables).
