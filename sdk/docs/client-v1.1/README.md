# Client API v1.1

Client v1.1 adds new client-side tables to Open API v1. Plugins use them to
build interface and quality-of-life mods:

- extended UI;
- stash tabs;
- tooltips and strings;
- chat and WebSockets;
- rendering and audio;
- controller input;
- the automap and world view.

It is purely additive, so a v1 plugin keeps working unchanged.

This page is for plugin authors. [recipes.md](recipes.md) walks through the
reference HUD sample (`samples/client/client_hud.c`) feature by feature. The
full design, with gap ids and lanes, is in
[docs/design/client-v1.1.md](../../../docs/design/client-v1.1.md).

## Headers and services

Include `<openloader/client/client.h>` to get all of them, or include
individual headers.

| Header | Service | Capability | What it is for |
|---|---|---|---|
| `client/ui_ext.h` | `OL_SERVICE_UI_EXT` 1000 | `OL_CAP_UI_EXT` | child layouts on stock panels, layout patches, widget opacity/scale/frames, settings pages, hover text, overlay order and settings toggles |
| `client/stash_ui.h` | `OL_SERVICE_STASH_UI` 1100 | `OL_CAP_STASH_UI` | plugin stash tabs, tab navigation, grid binding, every stash page, the belt |
| `client/strings_ui.h` | `OL_SERVICE_STRINGS_UI` 1200 | `OL_CAP_STRINGS_UI` | stat formatters, skill tooltip lines, roll ranges, missing strings, the game's own wording, item display facts |
| `client/chat.h` | `OL_SERVICE_CHAT` 1300, `OL_SERVICE_WEBSOCKET` 1301 | `OL_CAP_CHAT`, `OL_CAP_WEBSOCKET` | chat filters, tabs, history, item links, slash commands; WebSocket connections |
| `client/render_audio.h` | `OL_SERVICE_RENDER` 1400, `OL_SERVICE_AUDIO` 1401 | `OL_CAP_RENDER`, `OL_CAP_AUDIO` | camera, visual and aspect overrides, unit effects, colour decisions; playing sounds, sound decisions, volumes |
| `client/controller.h` | `OL_SERVICE_CONTROLLER` 1500 | `OL_CAP_CONTROLLER` | pointer state, key hooks, world actions, skill bindings, chords, remaps, hints, navigation and aim |
| `client/world_view.h` | `OL_SERVICE_WORLD_VIEW` 1600, `OL_SERVICE_AUTOMAP` 1601 | `OL_CAP_WORLD_VIEW`, `OL_CAP_AUTOMAP` | coordinate conversion, line of sight, level facts, unit display, ground labels; automap markers, layers, headers, terror zones, waypoints |

v1.1 also extends `net.h` with two pieces:

- **The ServerPolicy extension.** The policy now carries the Lua policy,
  admin unlock and named endpoints.
- **Server-pushed UI.** A complete, admitted type 18 update arrives as
  `OL_EVENT_UI_PUSH`.

The server's **declared facts** (`OL_EVENT_FACT`, envelope type 17) are v1,
but most v1.1 plugins use them. They are what makes a HUD exact on a server
that sends them.

## Discovery and fallback

Ask for a v1.1 table with `OL_CLIENT_API_VERSION`:

```c
const ol_chat_api* chat = NULL;
if (api->queryService(self, OL_SERVICE_CHAT, OL_CLIENT_API_VERSION, (const void**)&chat) != OL_OK)
    chat = NULL; /* a v1.0 core, or a host without chat: do without */
```

A **v1.0 core** does not know ids 1000..1699 and answers `OL_ERR_NOT_FOUND`.
What you do next depends on how your plugin uses v1.1:

- **v1.1 is optional.** Keep `ol_plugin_manifest.apiVersion = OL_API_VERSION`
  (1.0), require only the v1 capabilities you need, and treat each v1.1
  table as optional. The reference HUD does this: it requires only
  `OL_CAP_OVERLAY`, and every v1.1 feature can be missing on its own.
- **v1.1 is required.** Set the capability bits in `requiredCaps`, for
  example `OL_CAP_CHAT | OL_CAP_AUTOMAP`. A core that lacks them, including
  every v1.0 core, skips the plugin cleanly and never calls `ol_plugin_load`.

A capability bit that is clear means the host has no backend for that area.
`queryService` then answers `OL_ERR_UNSUPPORTED` with a detail line.

For the `net.h` v1.1 functions, check the table size before calling them:
`OL_STRUCT_HAS_FIELD(net, ol_net_api, getLuaPolicy)`.

## Conventions

All v1 conventions still hold: `structSize` first, negative `ol_result`
codes with a detail line, handles that are never pointers and never reused,
copy-out for text and arrays, thread tags, and cleanup on unload. v1.1 adds
three rules, which every header follows.

### Text sinks

Wherever text can be long, the core hands you an `ol_uix_text_sink` instead
of a fixed buffer. This covers tooltips, hover text, chat rewrites, command
replies and labels. Use the sink's functions with its `context`:

```c
text->clear(text->context);
text->append(text->context, "Hello", OL_TEXT_NUL_TERMINATED);
```

A sink holds at least 65 536 bytes. Past its `maxBytes`, `append` returns
`OL_ERR_LIMIT` and keeps what fit. A sink is valid only during the call that
hands it to you, so never store it.

### Decisions

Filters, providers and hooks return one of three values:

- `OL_DECIDE_PASS`: leave the value to the next callback and the game;
- `OL_DECIDE_HANDLED`: keep what you wrote and stop the chain;
- `OL_DECIDE_CONSUME`: suppress the action, where that decision point allows
  it.

Lower priority runs first, and ties run in registration order. Where a
decision point cannot be consumed, `CONSUME` counts as `PASS`, and the core
logs one line. Callbacks run inline and must not block.

A provider that only adds something, such as a tooltip line, should return
`PASS`, so that other plugins can add theirs too.

### Overrides compose

Render camera, visuals and aspect are stored as one record per plugin. So
are the votes for ranges and "show items". For each field, the
highest-priority record wins, and on a tie the newest wins. Removing a record,
or unloading the plugin, restores what is below it, down to the user's own
settings. In a vote, `HIDE` or `OFF` beats `SHOW` or `ON`, and the user's key
still toggles.

## Threads

Everything is UI-thread only, unless the header says ANY. The exceptions
are:

- `chat.sendPlayerLine`, which runs on the game thread, in a process that
  runs the game;
- WebSocket calls, which are ANY, with callbacks on the thread you choose in
  `deliverOn`;
- reads marked ANY, such as limits, enumerations, settings and terror zones.

Subscribe to events on `OL_THREAD_UI` when the handler touches the same state
your overlay draws. Then no locking is needed.

## No engine pointers

Everything a plugin sees is a handle, a data-table id or a plain value. Units
and items are `client_world.h` `ol_unit` handles. The only `void*` values
are:

- your own `userData`;
- opaque sink and editor `context` values;
- the payload of `OL_EVENT_UI_PUSH`;
- v1's `imguiContext`.

## Rules to know

- **WebSockets follow DC-1.** There are no free remote URLs. An endpoint
  comes from one of three places:
  - the user's own config (`OL_WS_ENDPOINT_USER_CONFIG`);
  - the joined server's `ENDPOINTS` record (`OL_WS_ENDPOINT_SERVER`);
  - loopback.

  Remote endpoints always use `wss://`, with certificates verified. Anything
  else is `OL_ERR_DENIED`.
- **Chat leaves the machine only through the game's chat path.** Outgoing
  filters see each line first.
- **The stash UI is presentation only.** A tab shows an `OL_ITEM_LOC_CUSTOM`
  page. Moving items still goes through item actions or an authoritative
  gameplay rule. Removing a tab never moves or deletes items.
- **`revealArea` is presentation only.** It reveals what the client already
  knows.
- **Test input** (`injectTestInput`) is refused unless the user sets
  `[testing] allow_test_input = true`.
- **Pushed UI runs in the read-only Lua sandbox.** The client runs a pushed
  module only when the user allowed pushed UI and the policy is signed by a
  key the user pinned. See [docs/d2rgs/README.md](../../../docs/d2rgs/README.md)
  §4 for the server's side.

## Building a client plugin

Use the SDK's CMake package ([cmake-package.md](../cmake-package.md)). It
defines `OpenLoader::Headers` and the `openloader_add_plugin` helper:

```cmake
find_package(OpenLoader REQUIRED)
openloader_add_plugin(my_hud my_hud.c)
```

The plugin exports `ol_plugin_query`, `ol_plugin_load` and
`ol_plugin_unload`, exactly as in v1. The reference HUD is plain C11, and it
also compiles as C++20.

## Testing without a game

`tests/contract/runner_server_ref/client_hud_test.cpp` loads the HUD sample
into a stub client core. The stub serves the overlay and world tables and the
seven client v1.1 tables. The test then drives the sample through:

- declared facts, then a drawn overlay;
- a skill tooltip and hover text;
- chat filters and the `/hud` command;
- the controller chord;
- automap markers;
- a pushed UI event.

A second stub acts as a v1.0 core. Copy the pattern to unit-test your own
plugin's logic.
