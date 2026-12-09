# The `no_dialogs` setting [SP-04]

When a host runs in an unattended or headless environment (a game server, a CI
runner, a Wine session without a display), modal dialog boxes are fatal: they
block the process forever. The `no_dialogs` setting tells the core to suppress
every dialog the core or its plugins would otherwise show.

## Configuration

In `OpenLoader.toml`:

```toml
[loader]
no_dialogs = true
```

The setting defaults to `false` (dialogs are allowed). A host that sets
`no_dialogs = true` promises that no interactive UI is available; the core
takes the user at their word and never pops a dialog.

## What is suppressed

When `no_dialogs` is true:

| Source | Action |
|--------|--------|
| Core assert failures | Logged at ERROR, then the failing operation returns an error code or the plugin is faulted. Never a message box. |
| Plugin fault budget exhausted | Logged at ERROR, plugin disabled. No dialog. |
| Manifest verification failure | Logged at ERROR. The session continues without hooks. No dialog. |
| Configuration parse error | Logged at ERROR. The core uses defaults. No dialog. |
| Approval-file parse error | Logged at ERROR. All plugins are skipped. No dialog. |
| Unhandled SEH in a plugin callback | Counted against the fault budget, logged at ERROR. No dialog. |

In every case, the equivalent action when `no_dialogs` is false would be
either the same (most cases already use log + error return) or a modal dialog
asking the user to continue or abort. With `no_dialogs`, the dialog path is
replaced by the log + continue path.

## Interaction with the host

The core does not intercept dialogs from the hosted image or from Windows.
Only dialogs that the core itself or its plugin-hosting logic would create are
suppressed. If the host's image creates dialogs of its own (crash reporters,
assertion boxes), the host must suppress those separately (for example, by
calling `SetErrorMode` or the Wine equivalent before attaching).

## Ready signal

The `OL-BOOT ready` log line ([log-lines.md](log-lines.md)) is the
machine-readable signal that the core finished loading successfully. In a
`no_dialogs` run, a test harness waits for this line to confirm that no dialog
blocked the process. If the line never appears within a timeout, the test
fails.

## Detection

Plugins can query the `no_dialogs` setting through the loader-settings API
(`ol_core_api.getLoaderSettings`). A plugin that would show a configuration
dialog checks this flag and falls back to logging or a default value instead.
