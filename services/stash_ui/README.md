# services/stash_ui

The stash UI service of client v1.1: `ol_stash_ui_api` (`OL_SERVICE_STASH_UI`, 1100,
`<openloader/client/stash_ui.h>`) over the host's `ol_stash_ui_backend`
(`<openloader/host/backend/stash_ui.h>`). Gap IDs SH-01, SH-05, SH-06, SH-12 and IT-20.

Presentation only: tabs show pages, bindings show a page in a grid, and nothing here
moves or writes an item. Moving items stays an `ITEM_ACTIONS` request or a
`gameplay/stash.h` rule. Removing a tab never touches the items on its page.

## Composition

`StashUiService` (`include/openloader/stash_ui/stash_ui_service.h`) is bound by the
composer:

- `Bind(backend, userData)` copies the host table (up to its `structSize`) and hands the
  host the core hooks through `bindCore`.
- `SetUnitMapper`: the units service's handle registry. Items are `ol_unit` handles of
  `client_world.h`; the host sees `(type, id)` pairs.
- `SetWidgetResolver`: maps a plugin `ol_widget` (v1 UI service) to the host widget id,
  for grid bindings on plugin widgets.
- `SetEventSink`: delivers `OL_EVENT_STASH_TAB_SELECTED`, `OL_EVENT_STASH_PAGE_CHANGED`
  and `OL_EVENT_BELT_CHANGED`.
- `Install()` makes the instance the one the plugin table reaches; `OnPluginUnload`
  drops a plugin's tabs and bindings, newest first.

## Rules

- Unbound: every call answers `OL_ERR_UNAVAILABLE`. Bound with a `NULL` slot (or a slot
  past the host's `structSize`): `OL_ERR_UNSUPPORTED`. Item calls without a unit mapper:
  `OL_ERR_UNAVAILABLE`.
- Output structs honour the caller's `structSize` (at most that many bytes are written;
  `structSize` below 4 is `OL_ERR_BAD_STRUCT_SIZE`). Arrays of structs use element 0's
  `structSize` as the stride. Array copy-out follows api.h convention 5.
- Tab names and page ids are unique per session (`OL_ERR_CONFLICT`). Only the owner may
  relabel, hide or remove a tab, or unbind a binding (`OL_ERR_DENIED`).
- The service never calls the host, the mapper or the event sink while it holds its
  lock, so a host may call the core hooks inline and an event handler may call the table.
- UI-thread rule: once `SetUiThread` names a thread, UI calls from another thread answer
  `OL_ERR_WRONG_THREAD` and change nothing.

Contract suite: `tests/contract/stash_ui/` (defined in this directory's CMakeLists, like
units). The fakegame site and its host backend are in `tests/fakegame/sites/stash_ui/`.
