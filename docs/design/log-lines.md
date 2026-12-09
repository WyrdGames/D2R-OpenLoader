# Log-line contract [SP-06]

The core writes structured log lines through the host's log sink (or stderr
when none). Every line the core or a lane emits follows this contract, so a
host can parse, filter and display log output reliably.

## Format

Each log line is a single UTF-8 string with no embedded newlines:

```
<subsystem> <message>
```

- **subsystem**: 1..32 characters of `[A-Za-z0-9_.-]`. Identifies the
  component that emitted the line. Well-known subsystems are listed below.
- **message**: free-form UTF-8 text. Never contains the host's image bytes,
  addresses, struct offsets, secrets, file-system paths outside the plugin
  directory, or the contents of configuration values marked sensitive.

## Log levels

Lines are emitted at one of the five `ol_log_level_t` levels. A host that
receives an unknown level value treats it as `OL_LOG_ERROR`.

| Level | Value | Use |
|-------|-------|-----|
| TRACE | 0 | Per-frame or per-call detail; off by default |
| DEBUG | 1 | Diagnostic detail useful during development |
| INFO | 2 | Normal operational milestones |
| WARN | 3 | Recoverable problems; a capability was degraded |
| ERROR | 4 | A failure that stopped an operation |

## Well-known subsystems

| Subsystem | Owner | Meaning |
|-----------|-------|---------|
| `OL-ATTACH` | M-L1 | Host attach and detach lifecycle |
| `OL-BOOT` | M-L1 | Stage-1 init, ready signal |
| `OL-MANIFEST` | M-L2 | Manifest loading and site verification |
| `OL-HOOKS` | M-L2 | Hook installation, removal, chain changes |
| `OL-THREAD` | M-L2 | Thread identity, queue events |
| `OL-HOST` | M-L3 | Plugin host, discovery, load order |
| `OL-CONFIG` | M-L3 | Configuration loading and change events |
| `OL-COMPAT` | M-L7 | ABI 4/5 compatibility routing |
| `OL-UNSUPPORTED` | M-L7 | Unsupported service query (once per plugin per id) |
| `OL-NET` | W1-L4 | Network, handshake, channel |
| `OL-FACTS` | W1-L4 | Declared-facts receiver |
| `OL-UI` | W1-L5 | Panels, widgets, overlays |
| `OL-DATA` | W1-L6 | Data tables, item queries |
| `OL-GAMEPLAY` | S1G | Gameplay events and dispatch |

Lanes may add subsystems that start with `OL-` followed by their area name.
Plugin-originated lines use the plugin id as the subsystem.

## Stable lines

The following lines are part of the stable contract and must not change format
across versions. A host or test harness may match on them.

| Line (at INFO) | When |
|----------------|------|
| `OL-ATTACH attached v<n> image=<imageKey>` | `ol_host_attach` returned `OL_OK` |
| `OL-ATTACH detached` | `ol_host_detach` returned `OL_OK` |
| `OL-BOOT ready` | `OL_EVENT_READY` fired (first frame after all plugins loaded) |
| `OL-HOST loaded <count> plugins` | `PluginHost::loadAll` finished |

**Clarification (S1A-R nit):** `OL_EVENT_READY` fires at the start of the
first host frame callback (`onFrame` or `onUiFrame`, whichever comes first)
after `OL_EVENT_ALL_LOADED`. The "ready" log line is emitted in the same
callback, before the frame is dispatched to plugin subscribers.

## Error lines

Error lines include a machine-readable tag in brackets after the subsystem:

```
OL-MANIFEST [SITE-HASH-MISMATCH] entry=<name> section=<section>
OL-HOST [FAULT-BUDGET] plugin=<id> faults=<n>
OL-HOST [LOAD-FAILED] plugin=<id> reason=<text>
```

A host parses the tag with a simple `[<TAG>]` match. The rest of the line is
human-readable context.

## Threading

The host's log sink is called from any thread, concurrently. The host must
synchronise if its sink is not thread-safe. The subsystem and message pointers
are valid only during the call.
