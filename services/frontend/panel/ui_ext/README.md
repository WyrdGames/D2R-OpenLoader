# services/frontend/panel/ui_ext

The UI-ext service of client v1.1: `ol_ui_ext_api` (`OL_SERVICE_UI_EXT`, 1000,
`<openloader/client/ui_ext.h>`) over the host's `ol_ui_ext_backend`
(`<openloader/host/backend/ui_ext.h>`). Gap IDs UI-01, UI-03, UI-04, UI-06..UI-11, UI-15
and TT-06.

The core keeps plugin ownership, handles, priority order, the merged patch list,
rollback and the settings values. The host only builds, shows and draws.

## Composition

`UiExtService` (`include/openloader/ui_ext/ui_ext_service.h`) is bound by the composer:

- `Bind(backend, userData)` reads the host's limits (the host may raise a documented
  minimum, never lower it), copies the table and hands over the core hooks.
- `SetObjects`: the v1 UI and overlay services' panels, widgets, overlays and images,
  as host ids, both ways. `adoptPanel` gives child layouts and stock panels a v1
  `ol_panel` handle, so `ol_ui_api.destroyPanel` and `findWidget` work on them.
- `SetConfig`: the plugins' own config tables (typed values), where settings live.
- `SetEvents`: delivers `OL_EVENT_SETTINGS_APPLIED` (to the page owner),
  `OL_EVENT_LAYOUT_PATCHED` and `OL_EVENT_OVERLAY_VISIBILITY`.
- `SetOverlayUserVisible` is the host's settings-side switch for the overlay list.

## Rules

- Unbound: every call answers `OL_ERR_UNAVAILABLE`, except `getLimits`, which reports the
  core's limits. Bound with a `NULL` slot: `OL_ERR_UNSUPPORTED`. Handle calls without an
  object map: `OL_ERR_UNAVAILABLE`.
- Output structs and struct arrays honour the caller's `structSize` (element 0 gives the
  stride); input arrays (`ops`, `settings`) are read with the caller's stride.
- Layout patches [UI-03]: every plugin's ops for a layout are merged by priority (lower
  first, ties in registration order) and handed to the host as one list. A patch without
  `OL_PATCH_FLAG_OPTIONAL` is all or nothing: its ops are first built alone against the
  stock layout, and if any of them misses, the previous list is rebuilt and the call
  answers `OL_ERR_NOT_FOUND`. Misses in the merged list (another plugin's ops) never
  decide it. Removing a patch rebuilds without it. A patch registered for a
  layout from inside that layout's rebuild answers `OL_ERR_BUSY`.
- Hover text [TT-06]: providers run in priority order; `HANDLED` keeps the text and
  stops, `CONSUME` hides the hover text, anything else passes on.
- Widget listeners [UI-15] observe only. The host is asked only for the event kinds some
  listener wants, and for hover text only while a provider exists. A listener removed by
  an earlier callback of the same event is not called.
- Settings pages [UI-09]: the host calls `settingsAction(APPLY, key, value)` once per
  edited setting, then `settingsAction(APPLY, NULL, NULL)` to end the apply; that last
  call raises `OL_EVENT_SETTINGS_APPLIED` with the number of values that changed.
  `RESET` with a key writes that setting's default, with `NULL` every default, and raises
  the event at once. Values are TOML value text (`true`, `3`, `0x7F`, `0.5`, `"text"`);
  INT and FLOAT are range-checked, CHOICE must be one of the choices, read-only settings
  answer `OL_ERR_DENIED`. A key already in the plugin's table with another type answers
  `OL_ERR_TYPE_MISMATCH`.
- Threads: UI-thread calls (and the remove calls) answer `OL_ERR_WRONG_THREAD` from
  another thread once `SetUiThread` names one. `registerLayoutPatch` and
  `removeLayoutPatch` may come from any thread while `SetPhase(OL_PHASE_ATTACH)` holds.
- The service never calls the host, a plugin callback, the object map, the config store
  or the event sink while it holds its lock.

Contract suite: `tests/contract/ui_ext/`. The fakegame site and its host backend are in
`tests/fakegame/sites/stash_ui/ui_ext_site.cpp`.
