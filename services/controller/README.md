# services/controller

Client v1.1 controller and extended mouse and keyboard input:
`ol_controller_api` (`OL_SERVICE_CONTROLLER`, 1500) from
`<openloader/client/controller.h>`, driven through the host's
`ol_controller_backend` (`<openloader/host/backend/controller.h>`). Gap IDs
IN-01..IN-10 and UI-05.

`ControllerService` keeps plugin ownership, rule handles, the decision chains
(world action, key with text focus, navigation, interact, aim) and the merged
rule tables. The host gets the effective tables (`setChords`, `setRemaps`,
`setHints`), the active-hook mask, host ids and `(type, id)` unit pairs, and
calls `ol_controller_core_hooks` at its decision points.

## Rules

- **Chains** (decisions): lower priority first, ties in registration order.
  `HANDLED` stops the chain and keeps the rewrite; `CONSUME` drops a world
  action or a key and rules out an interact candidate. Navigation and aim
  cannot consume: `CONSUME`, an unknown code, or a rewrite with an invalid kind
  or a stale handle counts as `PASS` and logs one line. A rule removed during a
  dispatch never runs after `removeRule` returns.
- **Remaps and hints** are override records: per button and per context, the
  highest priority wins (ties: the newest). Removing a record restores what
  lies below. A remap to 0 suppresses the button; a hint label `""` hides the
  stock hint.
- **Chords** have unique names across plugins (`OL_ERR_CONFLICT`). The user may
  rebind a chord by name (`SetUserChordBinding`, from the loader settings).
- **Key hooks with `OL_KEY_HOOK_IN_TEXT`** join the presentation.h key-hook
  chain through a `KeyHookBridge` (one priority order, removed with
  `ol_input_api.removeHook`); the service also runs them from `keyInText`.
- **Test input** [IN-09] answers `OL_ERR_DENIED` unless the loader setting
  `[testing] allow_test_input = true` was passed to `SetAllowTestInput`.

## Degradation and threading

With no backend, a `NULL` backend slot, or slots past the host's `structSize`,
the matching call answers `OL_ERR_UNSUPPORTED`. Decision-hook registrations
need `bindCore` to have succeeded. Rules survive an unbind and reach the next
backend.

Calls are UI-thread calls (`BindUiThread`; others get `OL_ERR_WRONG_THREAD`).
The service mutex is never held while a plugin callback, a backend function,
a bridge, the event sink or the log sink runs, so every callback may call back
into the service. Table pushes are re-entrant: a change made during a push
sends the newer generation right after.

## Tests

`tests/contract/controller/` (configure it on its own with
`cmake -S tests/contract/controller -B <build>`) runs every gap ID against the
fakegame controller site (`tests/fakegame/sites/controller/`), whose host half
plays the game's input loop: remaps, chord matching, input-mode switching and
the decision points. `check_manifest.py` validates
`manifests/fakegame/controller.toml` against the schema-v2 rules and the
site list.
