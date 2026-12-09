# Core log lines

Every line the core writes about its own lifecycle is one record with a fixed grammar, so launchers and tests can match it.
Lines go to the host's `logSink` (subsystem `boot` or `attach`), or to stderr as `[OpenLoaderCore][LEVEL][sub] message`
when the host supplied none. Free-form debug text is not covered by this contract; the lines below are.

## Grammar

```
line   = TOKEN *( SP word | SP key "=" value )
TOKEN  = "OL-" 1*( UPPER / "-" )
value  = bare / quoted
bare   = 1*( ALPHA / DIGIT / "_" / "." / ":" / "/" / "\" / "+" / "-" )
quoted = DQUOTE *( char / escape ) DQUOTE                   ; any other value, and the empty value ""
escape = "\\" / "\"" / "\n" / "\r" / "\t" / "\x" 2LOWERHEX  ; \xHH for other bytes below 0x20 and 0x7F
```

A value that is entirely bare characters is written bare, so a Windows path such as `C:\mods\OpenLoader.toml` stays
unquoted. `none` is a bare word meaning "absent" (no config file, no manifest).

Keys are lower-case with `_`. Numbers are decimal. Booleans are `yes` / `no`. A key never changes meaning once released;
new keys are only appended to a line. The minimum log level (`[core] log_level`, default `info`) filters by level; `error`
always passes.

## Catalogue

| Line | Level | Keys |
| --- | --- | --- |
| `OL-BOOT` | info | `stage=1 core iface image info_size services_size log post vfs` |
| `OL-CONFIG` | info / error (`status=error`) | `status=loaded\|missing\|error\|none path log_level` (`path=none` without a file) |
| `OL-CONFIG-PROBLEM` | error | `detail` (one per rejected key; the default is kept) |
| `OL-NO-DIALOGS` | info | `state=on source=config\|env sites` |
| `OL-DIALOG-SUPPRESSED` | warn | `site count` |
| `OL-HOOKS-DISABLED` | warn | `source=config` |
| `OL-MANIFEST` | info / error | `state=verified\|refused\|none sites` (+ `hooks=0` when refused) |
| `OL-MANIFEST-ENTRY` | error | `name section reason [detail]` (one per failed entry; subsystem `manifest`; reasons below) |
| `OL-MANIFEST-VERIFIED` | info | `sites sections` (subsystem `manifest`) |
| `OL-MANIFEST-REFUSED` | error | `errors hooks=0` (subsystem `manifest`) |
| `OL-ATTACH-HOOK` | info | `site kind=counter\|dialog link` |
| `OL-ATTACH-HOOK-FAILED` | error | `site kind status` |
| `OL-READY` | info | `core iface image manifest=verified\|refused\|none hooks plugins no_dialogs dialog_hooks` (once per session) |
| `OL-READY-FILE` | info / warn | `status=written\|failed path` |
| `OL-SHUTDOWN` | info | (none; once per session) |
| `OL-DETACHED` | info | `hooks_removed` |
| `OL-THREAD-VIOLATION` | error | role word `game` or `ui` (once per role per session) |
| `OL-ATTACH-FAILED` | error | `status step lane` |

`OL-MANIFEST-ENTRY` reasons: `toml-parse`, `section-invalid`, `entry-invalid`, `section-file`, `sections-disagree`,
`image-key-mismatch`, `image-hash-missing`, `image-hash-mismatch`, `duplicate-name`, `out-of-bounds`, `unreadable`,
`hash-mismatch` (`detail="expected X actual Y"`), `internal` and `out-of-memory`.

## Example session

```
OL-BOOT stage=1 core=0.1.0 iface=1 image=my-host-image-x64 info_size=64 services_size=40 log=yes post=yes vfs=yes
OL-CONFIG status=loaded path=OpenLoader.toml log_level=info
OL-MANIFEST state=verified sites=4
OL-ATTACH-HOOK site=site_frame kind=counter link=1
OL-READY core=0.1.0 iface=1 image=my-host-image-x64 manifest=verified hooks=1 plugins=0 no_dialogs=no dialog_hooks=0
OL-SHUTDOWN
OL-DETACHED hooks_removed=1
```

The golden test `golden_attach_sequence` in `tests/contract/boot` pins this sequence.
