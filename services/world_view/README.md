# services/world_view and services/automap

Client v1.1 `OL_SERVICE_WORLD_VIEW` (1600) and `OL_SERVICE_AUTOMAP` (1601), from
`<openloader/client/world_view.h>`, driven through the host's `ol_world_view_backend`
(`<openloader/host/backend/world_view.h>`). Gap IDs: WU-10, WU-11, LG-03..LG-07, UI-16,
TT-07, IT-11.

- `ol_world_view` (`WorldViewService`) owns the backend binding (`bindCore`,
  `setActiveHooks`), the four decision chains (unit display, ground label, automap
  header, terror label), the show-items votes and the core-to-plugin events
  (`OL_EVENT_AUTOMAP_STATE`, `OL_EVENT_TERROR_ZONES`, `OL_EVENT_SHOW_ITEMS`).
- `ol_automap` (`AutomapService`) keeps plugin markers and layers and serves the automap
  table on top of the world view's binding.

The core composition constructs one `WorldViewService` and one `AutomapService`, hands
`SetBackend` the host's backend, wires `SetEventSink`/`SetLogSink` (and `SetUiThread`
once the UI thread is known), publishes `Table()` of each, and calls both
`OnPluginUnload` when a plugin unloads.

## Rules

- **Locking.** One non-recursive mutex per service, never held while the backend, a
  plugin callback, a bind listener, the event sink or the log sink runs. Plugins and the
  host may re-enter either table from any callback.
- **Degradation.** No backend bound: queries answer `OL_ERR_UNAVAILABLE`; hooks, votes,
  markers and layers are kept and replayed on bind (hook mask and votes; layers, then
  markers, then layer visibility). Backend bound but a slot is NULL or past its
  `structSize`: `OL_ERR_UNSUPPORTED`. A backend with `reserved != 0`, a `structSize`
  short of `bindCore`, or a failing `bindCore` is refused and leaves the service unbound.
- **structSize.** Output structs are written up to the caller's `structSize` (which is
  set to the bytes written); struct arrays use element 0's `structSize` as the stride;
  input descs below their `*_V1_SIZE` fail with `OL_ERR_BAD_STRUCT_SIZE` and fields past
  their `structSize` are ignored. A host `ol_ground_label` is written only up to its own
  `structSize`.
- **Decisions.** Lower priority first, ties in registration order; a link removed by an
  earlier link is skipped, a link added during a dispatch runs from the next one.
  Unit display and terror labels: `HANDLED` keeps the colour/lines or label and stops;
  `PASS` output is discarded; `CONSUME` counts as `PASS` (one log line per hook).
  Ground labels: the label and text start as the stock ones; `CONSUME` hides the label.
  Header providers append: `PASS` and `HANDLED` both keep their lines, `HANDLED` stops,
  `CONSUME` counts as `PASS`.
- **Projections.** `OL_SPACE_AUTOMAP` answers `OL_ERR_UNAVAILABLE` while the automap is
  closed (checked by the core before the host projects); same-space projection is the
  identity.
- **Units and images.** `ol_unit` handles resolve through the units service's handle
  registry unless `SetUnitResolver` installs another; `ol_image` handles pass through as
  host image ids unless `SetImageResolver` installs a mapping. Marker labels are copied
  and passed to the host as given (text, or a key the host resolves).
- **Layers [LG-06].** The host has no way to drop a layer, so unloading a plugin hides
  its layers and keeps them (with their explored-map memory); `registerLayer` of the same
  name later adopts the hidden layer under a new handle. Names are unique per session.
- **Limits.** 64 hooks per plugin and decision point; markers per plugin up to the
  host's `markerCapacity` (512 when the host reports none).
- **Threads.** UI-thread calls answer `OL_ERR_WRONG_THREAD` from another thread once
  `SetUiThread` was called. ANY: `enumExits`, `enumPresets`, `getMapSeed`, `getLimits`,
  `enumTerrorZones`.

## Tests

`tests/contract/world_view` and `tests/contract/automap`, one CTest test per case
(`contract.world_view.*`, `contract.automap.*`), driven through the fakegame site
`tests/fakegame/sites/automap` (manifest section `manifests/fakegame/automap.toml`).
