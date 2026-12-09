# plugins/openloader-lua

Lua 5.4 scripting for OpenLoader (W2-L7). The plugin adds **no hooks**: it talks to
the client only through the Open API v1/v1.1 tables (core, net, overlay) and their
events. The byte-level contract is `docs/design/lua-ui-push.md`.

| Part | File | What it does |
|---|---|---|
| VM host | `src/lua_vm.*` | One `lua_State` with a heap cap (counting `lua_Alloc`) and an instruction budget per call (count hook armed by the host and shared by every coroutine; once hit, every instruction fails, so `pcall` cannot swallow it). Work done in C is charged to the same budget: every C function a script can reach is a charging wrapper (by the bytes of its string arguments and results, or by the count it is about to process), and the patched Lua core charges operand-sized work such as pattern matching, long-string comparison and concatenation, varargs and table rehashing (`third_party/lua/README.md`). Text chunks only. |
| UI sandbox | `src/ui_sandbox.*` | One state per join for server-pushed modules: base without `load`/`dofile`/`loadfile`/`require` (its own `require` returns held modules), `collectgarbage("count")` only, `rawset`/`setmetatable` refused on protected tables, no `__gc`; `string` without `dump` and with bounded pattern functions; `table`, `math`, `utf8`. Every shared table is a locked read-only proxy. Bindings read and draw only (`world.get`, `ui.overlay`, `automap.marker`, `events.on`); `server.constants[group][key]` is read-only. A module that exceeds a limit is disabled until its next update, with one log line. |
| Push manager | `src/push_manager.*` | Applies `OL_EVENT_UI_PUSH`. Before code or data enters the sandbox it re-checks: `OL_UI_PUSH_SIGNED`, state `TRUSTED`, its **own Ed25519 verification** of the policy body (`getServerPolicyBody`) with the key `getLuaPolicy` reports, listed or unlocked, sizes. A new policy re-runs rules 3 and 4 for every held entry (section 3.7). |
| Script host | `src/script_host.*` | The user's local scripts. `checkLuaScript` before every (re)load (one structured log line per refusal); hot reload compiles and runs the new version in a fresh environment and swaps only on success, otherwise the old version keeps running (atomic rollback). A new policy rolls a now-denied script back to its last allowed version, or unloads it. |
| Plugin | `src/plugin.cpp` | The entry (`OL_DEFINE_PLUGIN`), `NetPolicyGate` over `ol_net_api`, the `ol` bindings over `openloader::Core`/`openloader::Net` (`sdk/include/openloader/oop/net.hpp`), retained overlays over `ol_overlay_api`. |

The client core part (policy extension parsing, trust from `[server_policy]
trusted_keys`, type 18 reassembly, replay protection and admission) lives in
`services/net/src/olw_policy_ext.*` and `olw_ui_push.*`.

Plugin configuration (its own table in `OpenLoader.toml`):

```toml
scripts = "hud,map"   # <data dir>/scripts/<name>.lua, optional <name>.lua.sig
hot_reload = true     # dev/offline: re-read changed files about once a second
```

Pushed UI stays off unless the user sets `[server_policy] allow_ui_push = true` and
pins the server's key fingerprint in `trusted_keys`. No key server is ever contacted.
