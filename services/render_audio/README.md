# Rendering, camera and audio service (client v1.1, W2-L4)

`ol_render_audio` implements the two tables of
[`<openloader/client/render_audio.h>`](../../sdk/include/openloader/client/render_audio.h):

| Table | Service id | Gap IDs |
|---|---|---|
| `ol_render_api` | `OL_SERVICE_RENDER` 1400 | RC-01..RC-08, RC-10..RC-12 |
| `ol_audio_api` | `OL_SERVICE_AUDIO` 1401 | AU-01..AU-05, AU-07 |

The host supplies an `ol_render_audio_backend`
([`host/backend/render_audio.h`](../../sdk/include/openloader/host/backend/render_audio.h)).
Entry points are in
[`render_audio_service.h`](include/openloader/render_audio/render_audio_service.h):
`register_render_audio_service`, `audio_api`, `unregister_render_audio_service`, and
`RenderAudioService` for a composition that owns its instance.

## What the core keeps and what the host gets

- **Overrides** (camera, visuals, aspect) are records owned by a plugin. For each field
  the record with the highest priority wins, and ties go to the newest record. The
  host only ever receives the merged effective value. When the last record of a kind
  goes away, the host receives `NULL`, which means "back to the user's settings". If
  the host refuses a value, the record is rolled back and the previous value is
  pushed again. The aspect override has no per-field mask, so the whole record with
  the highest priority wins.
- **Decision chains** (unit assets, item colours, sounds) run with lower priority
  first, and ties run in registration order. `HANDLED` stops the chain. `CONSUME` hides
  an effect (`OL_ASSET_DECIDE_EFFECT`) or mutes a sound. Anywhere else it counts as
  `PASS` and logs one line. Each asset callback writes into its own core-owned text
  sink, which holds 65 536 bytes. Only a `HANDLED` result is copied into the host's
  sink. `setActiveHooks` gets bit 0 for asset, 1 for item colour, 2 for sound and
  3 for render phase, and a bit is set only while something uses that point. Bit 3
  is set while the event bus reports subscribers to `OL_EVENT_RENDER_PHASE`
  (`setRenderPhaseSubscribers`).
- **Plugin sounds** are limited per plugin: `kSoundsPerWindow` (16) `play` calls per
  `kSoundWindowMillis` (1000 ms), and `kMaxActiveSounds` (64) live sounds. Past
  either limit, `play` returns `OL_ERR_LIMIT`. A play the host refuses does not count
  toward the limit. Only sounds whose end the service can learn count as live: every
  sound while the host has the core hooks (`soundEnded`), and looping sounds always.
  Without `bindCore`, a one-shot's end is never reported, so one-shots do not count
  then. Only the newest 64 of them stay stoppable, and an older handle answers
  `OL_ERR_STALE_HANDLE`. The rate limit still applies.
- **Output structs** follow `api.h` rule 1 by whole fields. The caller's `structSize`
  bytes are zero-filled, including bytes past `sizeof(T)` from a newer caller. Then
  the fields that fit completely are written (a field cut by `structSize` is not),
  and `structSize` reports the bytes written.
- **Unload** removes everything the plugin owns, newest first. It detaches effects,
  stops sounds, drops hooks and restores the overrides that lie below.

The core lends the service a few functions through `CoreBindings`: unit and image
handle mapping, the VFS path rule for sound files, the event bus, the log and detail
lines, the UI-thread test and a clock. Every member is optional, and the header says
what each `NULL` member turns off.

## Degradation

- With no backend bound, every plugin call returns `OL_ERR_UNSUPPORTED` and nothing is
  recorded. `getSettings` is the exception: it still answers when the core holds
  `[render]` values.
- A `NULL` backend slot makes only the calls that depend on it return
  `OL_ERR_UNSUPPORTED`. A failed or missing `bindCore` disables the three hook kinds.
- A backend with `structSize < OL_RENDER_AUDIO_BACKEND_V1_SIZE` or `reserved != 0` is
  refused, and the service stays unbound.

## Threads and locking

Calls run on the UI thread unless the header says ANY. ANY applies to `getStats`,
`getSettings`, `lookupSound`, `getVolumes` and `getSoundTableInfo`. A UI-only call
made from another thread returns `OL_ERR_WRONG_THREAD` and changes nothing.

One internal `std::mutex` guards the records. It is never held while a plugin
callback, a backend slot or a `CoreBindings` function runs, so callbacks and backend
slots may call back into either table. Decision chains are snapshotted when a
decision starts, and a hook removed during dispatch is skipped. When a backend slot
re-enters the service and changes the overrides, the service pushes the newest
effective value again.

## `[render]` loader settings [RC-04, RC-10, RC-11, RC-12]

These are per-mod keys in the `[render]` table of the mod's OpenLoader settings. The
core feeds each one through `RenderAudioService::applyRenderSetting(key, value)`.
Plugins can read them with `getSettings`, but cannot change them. A value of `0` means
the stock value. Integers may be decimal or `0x` hex and may use `_` separators.

| Key | Type | Range | `ol_render_settings` field | Gap |
|---|---|---|---|---|
| `classic_width` | integer | 0 or 640..7680 | `classicWidth` | RC-04 |
| `classic_height` | integer | 0 or 480..4320 | `classicHeight` | RC-04 |
| `model_cache_entries` | integer | 0..1048576 | `modelCacheEntries` | RC-10 |
| `pool_bytes` | integer | 0..2^36 | `poolBytes` | RC-10 |
| `pool_fallback_to_heap` | bool | true / false | `poolFallbackToHeap` | RC-10 |
| `classic_draw_list_size` | integer | 0..1048576 | `classicDrawListSize` | RC-10 |
| `skip_monster_preload` | bool | true / false | `skipMonsterPreload` | RC-11 |
| `skip_hd_ground_plane` | bool | true / false | `skipHdGroundPlane` | RC-11 |
| `classic_font_path` | string | a relative VFS path, < 256 bytes; `""` = stock | `classicFontPath` | RC-12 |

`applyRenderSetting` returns `OL_ERR_NOT_FOUND` for an unknown key. It returns
`OL_ERR_INVALID_ARG` for a value that is out of range or cannot be parsed, and the
previous value is kept. While the core holds no `[render]` values, `getSettings`
reports the host's values from the backend's `getSettings`.

## The sound table [AU-07]

On every bind, the service calls `getSoundTableInfo`. If the host reports
`OL_SOUND_TABLE_STOCK_COPY`, meaning a stock snapshot was found in a start path, the
service logs it at error level as a load error and `soundTableLoadError()` returns
true.

## Tests

The contract suite is in `tests/contract/render_audio/`. It has one CTest test per
case, labelled `CONTRACT`. The suite also drives the fakegame site in
`tests/fakegame/sites/render_audio/` (manifest section
`manifests/fakegame/render_audio.toml`). This directory also configures on its own,
so the suite can run on any platform:

```sh
cmake -S services/render_audio -B build/render_audio -G Ninja \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"
cmake --build build/render_audio && ctest --test-dir build/render_audio
```
