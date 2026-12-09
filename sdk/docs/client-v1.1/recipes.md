# Client v1.1 recipes: the reference HUD

`samples/client/client_hud.c` is a complete client overhaul HUD in about 400
lines of C11. This page takes it one feature at a time. Each recipe names the
tables it uses and the calls that matter. [README.md](README.md) explains the
conventions they rely on.

| Recipe | Tables | Required? |
|---|---|---|
| [Replicated buff timers](#replicated-buff-timers) | `net.h` facts, `client_world.h` | no (it falls back to what the client sees) |
| [The overlay](#the-overlay) | `presentation.h` overlay, `ui_ext.h` | the overlay: yes (`OL_CAP_OVERLAY`) |
| [Tooltips](#tooltips) | `strings_ui.h`, `ui_ext.h` | no |
| [A stash tab](#a-stash-tab) | `stash_ui.h` | no |
| [Automap markers](#automap-markers) | `world_view.h` automap | no |
| [A chat filter and a command](#a-chat-filter-and-a-command) | `chat.h` | no |
| [A controller chord](#a-controller-chord) | `controller.h` | no |
| [Server-pushed UI](#server-pushed-ui) | `net.h` type 18 | no |

All the state lives on the UI thread. The sample subscribes to every event
with `OL_THREAD_UI`, and overlays draw on that thread, so it needs no locks.

## Replicated buff timers

A server that sends declared facts (envelope type 17) tells the client
exactly when each state and cooldown ends. The core applies every record to
its world view before it raises `OL_EVENT_FACT` once per record. The
`client_world.h` timers then carry `OL_TIMER_DECLARED`.

```c
static void OL_CALL onFact(const ol_event* event, void* userData) OL_NOEXCEPT {
    const ol_fact* f;
    if (event->structSize < sizeof(ol_event_fact)) return;   /* never trust a short event */
    f = &((const ol_event_fact*)event)->fact;
    if (f->kind != OL_FACT_STATE_END && f->kind != OL_FACT_COOLDOWN_END) return;
    if (f->unitType != OL_UNIT_PLAYER || f->unitId != localPlayerId) return;
    /* value 0: cleared / ready.  Otherwise value is the end frame. */
}
```

- **Remaining time.** It is `endFrame − serverFrame`, in game frames
  (`OL_GAME_FRAMES_PER_SECOND` = 25). The sample tracks the newest `frame`
  any fact described.
- **A better source.** When `OL_SERVICE_WORLD` is served, the sample prefers
  `getStateTimer`. That timer is the declared value, advanced by the
  client's own frame count between facts.
- **Who the local player is.** Use `getLocalPlayer`, then `getUnitInfo().id`,
  and compare it with the fact's `unitId`.
- **One join only.** Timers belong to one join. Clear them on
  `OL_EVENT_JOIN_STATE` (`IN_GAME`, `CLOSED`).
- **No facts.** On a server that sends none, the same `client_world.h` events
  (`OL_EVENT_STATE`, `OL_EVENT_COOLDOWN`) still fire, from what the client
  sees.

## The overlay

```c
ol_overlay_desc desc = {0};
desc.structSize = OL_OVERLAY_DESC_V1_SIZE;
desc.layer = OL_LAYER_HUD;
desc.name = "sample.client_hud.timers";
desc.draw = drawHud;
overlay->addOverlay(self, &desc, &hudOverlay);
```

`drawHud` draws one frame and one fill bar per timer with `dc->api->fillRect`
and `drawText`. It lays them out from `dc->viewportHeight`, so they follow
the window size.

With `ui_ext.h`, the overlay also appears in the settings' overlay list, so
the user can hide it:

```c
ol_uix_overlay_ext ext = {0};
ext.structSize = sizeof(ext);
ext.flags = OL_UIX_OVERLAY_USER_TOGGLE;
ext.settingsLabel = "Buff timers";
uix->setOverlayExt(self, hudOverlay, &ext);
```

`ui_ext.h` also adds three layers beyond `presentation.h`:

- `OL_LAYER_UNDER_UI`: under every UI element;
- `OL_LAYER_AUTOMAP`: clipped to the automap;
- `OL_LAYER_PANEL`: drawn with a panel.

## Tooltips

**Skill tooltips** (`strings_ui.h`). A listener gets an editor over the
lines of the tooltip being built. The sample appends the declared cooldown,
then returns `PASS` so that other plugins can add lines too:

```c
static uint32_t OL_CALL onSkillTooltip(const ol_skill_tooltip_query* q,
                                       const ol_tooltip_editor* lines, void* ud) OL_NOEXCEPT {
    lines->insertLine(lines->context, lines->count(lines->context), "Cooldown: 1.2s (server)", NULL);
    return OL_DECIDE_PASS;
}
strings->addSkillTooltipListener(self, 0, onSkillTooltip, NULL, &hook);
```

**Hover text** (`ui_ext.h`). A provider gets a sink that holds the stock
text, if there is any. It writes its own text and returns `HANDLED`:

```c
uix->addHoverTextProvider(self, "sample.client_hud.timers", NULL, 0, onHoverText, NULL, &provider);
```

`strings_ui.h` covers the rest of the tooltip work:

- stat formatters with new description ids;
- roll ranges (the loader adds at most one range line per stat);
- the game's own wording for plugin panels;
- `getTooltipBounds`, to place a panel next to the open tooltip.

## A stash tab

```c
ol_stash_tab_desc desc = {0};
desc.structSize = sizeof(desc);
desc.flags = OL_STASH_TAB_FLAG_ACCEPT_DEPOSIT;      /* ctrl-click deposits land here */
desc.name = "sample.client_hud.loot";               /* unique: start with your plugin id */
desc.label = "Loot";
desc.pageId = 1;                                     /* the OL_ITEM_LOC_CUSTOM page it shows */
desc.depositHighlight = OL_COLOR_ARGB(200, 60, 200, 90);
stash->registerTab(self, &desc, &tab);
```

The tab only shows a page. Whatever moves items onto page 1 is an item
action or a server rule. Use `enumTabs`, `selectTab` and `flashTab` to
navigate, and `bindGrid` to show a page inside a grid of your own.

## Automap markers

The sample puts a ring on every ranked monster the client learns of, and
removes it when the unit leaves the client's view:

```c
/* OL_EVENT_ENCOUNTER */
desc.flags = OL_MARKER_FLAG_FOLLOW_UNIT | OL_MARKER_FLAG_FIXED_SIZE;
desc.shape = OL_MARKER_RING;
desc.areaId = e->areaId;
desc.unit = e->unit;
automap->addMarker(self, &desc, &marker);
/* OL_EVENT_UNIT_REMOVED: automap->removeMarker(self, marker); */
```

- **A bounded table.** The sample keeps at most 32 markers. The real
  per-plugin cap comes from `getLimits().markerCapacity`.
- **Other markers.** A marker can stay at a world point instead of following
  a unit (leave out `FOLLOW_UNIT`), point somewhere (`OL_MARKER_ARROW`), or
  show an image or text.
- **Layers.** `registerLayer` groups markers into a layer the user can
  toggle.

## A chat filter and a command

An incoming filter that drops trade spam in normal chat:

```c
static uint32_t OL_CALL filterSpam(const ol_chat_message* m, const ol_uix_text_sink* rewrite,
                                   void* ud) OL_NOEXCEPT {
    if (m->channel == OL_CHAT_CH_SAY && m->text && strncmp(m->text, "WTS ", 4) == 0)
        return OL_DECIDE_CONSUME;
    return OL_DECIDE_PASS;
}
chat->addFilter(self, OL_CHAT_DIR_INCOMING, 0, filterSpam, NULL, &hook);
```

A filter has three outcomes:

- **Rewrite.** Write the new text to `rewrite` and return `HANDLED`. An empty
  rewrite counts as `CONSUME`.
- **Drop.** Return `CONSUME`. On an outgoing line, `CONSUME` means the line
  is never sent.
- **Leave it.** Return `PASS`.

A slash command replies through a sink:

```c
cmd.name = "hud";                         /* typed as /hud */
cmd.help = "Show or hide the buff timers.";
cmd.handler = onHudCommand;               /* appends "HUD shown." / "HUD hidden." to reply */
chat->registerCommand(self, &cmd, &hook);
```

If the name belongs to a stock command, `registerCommand` returns
`OL_ERR_CONFLICT`, unless you set `OL_CHAT_CMD_OVERRIDE_STOCK`.

## A controller chord

Holding LB and RB together for half a second toggles the HUD:

```c
chord.buttons = OL_PAD_LB | OL_PAD_RB;
chord.holdMs = 500;
chord.contexts = OL_PAD_CTX_WORLD;
chord.name = "sample.client_hud.toggle";  /* stable: the user can rebind it */
chord.label = "Toggle buff timers";
chord.callback = onChord;
pad->registerChord(self, &chord, &rule);
```

Chords, remaps and hints go through the game's own input path.
`getStockUiState` and `OL_EVENT_INPUT_MODE` tell a HUD when to switch
between mouse and pad layouts.

## Server-pushed UI

When the server pushes a UI module or constants (type 18), the core first
checks the user's opt-in, the signature, the trusted policy and the script
list. Only then does it raise `OL_EVENT_UI_PUSH`. `openloader-lua` runs the
module in its read-only sandbox, and other plugins may watch the event. The
sample logs it:

```c
snprintf(line, sizeof(line), "server UI update %u for '%.64s' (%u bytes%s)",
         e->updateId, e->name, e->size, (e->flags & OL_UI_PUSH_SIGNED) ? ", signed" : "");
```

The payload is valid only during the callback. Copy anything you keep.

## Unloading

The sample's `ol_plugin_unload` does nothing beyond forgetting its table
pointers. The core removes everything the plugin registered, in reverse
order: overlays, tabs, filters, commands, chords, markers, hooks and
subscriptions. Free only what you allocated yourself.
