# The `core.combat` host provider

The combat export group reads one host table, the variable `core.combat` (`CrCombatCore`). `CombatHost`
(`compat/d2rcore/host/`, header `openloader/compat/combat_host.hpp`) builds that table, so a host binds one variable
instead of nine functions. Without it every entry takes its vanilla answer and registration logs one ERROR.

## Wiring

```cpp
CombatHost host({settings, files, strings, log, encounters, monpet, faults});  // every source is optional
host.Install();                                           // one host at a time
bindings.set_var("core.combat", CombatHost::Table());     // before ol_cr_register_all
host.Refresh();                                           // when a mod's data loads, and on every data reload
...
host.Uninstall();                                         // at detach, once no export can run
```

`Table()` holds process-wide functions that answer the installed host, and the vanilla values while none is installed.
`core.debug.mod_disabled_debug` and `core.var.debug_disabled_by_mod` belong to the same switch: a host answers them from
`ModDisabledDebug()`.

## Sources

| Source | Entries it backs | Without it |
|---|---|---|
| `ModSettingsSource`: the active mod's `d2rloader.toml` as a `ConfigDocument`; no value when no mod is active | `aura_rules_32`, `bind_rules_32` | both false |
| `ModFileProbe`: files of the active mod; answers false when no mod is active | `mod_disabled_debug` | false |
| `StringSource` (`BindingStringSource` reads the game's own key lookup through the compat bindings) | `strings_lookup` | no string |
| `LogSink` | `log_info`, and the lines the provider writes | no line |
| `EncounterSource` | `applied_policy`, `consume_pending_herald` | no policy, no herald |
| `MonPetSource`: the MonPet table of a bank and the evaluator of its compiled formulas | `monpet_table`, `monpet_evaluate` | no table, evaluation fails |
| `FaultHandler` | the fault rules below | every fault counts as outside gameplay |

## Mod settings

`Refresh` reads two keys of `[d2rcore.game_rules]` in the active mod's `d2rloader.toml`. The shipped built-in defaults set both
to `"3.2"` and a mod only overrides them, so with a mod active a rule is on unless the key is exactly `"3.1"`: a missing key
is `"3.2"`. With no mod active (the source gives no document) both rules are the vanilla rules (off).

The file is valid or rejected as a whole. If it does not parse, or either key holds a value other than `"3.1"` or `"3.2"`, the
shipped loader rejects the file: nothing in it applies, so the two keys are not read separately (aura `"3.3"` with bind
`"3.1"` leaves bind on). `Refresh` then logs one WARN, `d2rloader.toml is incorrect, invalid, or badly formatted (...)`, and
keeps the previous good rules, or the defaults (both on) when no good file was loaded before.

| Key | Entry |
|---|---|
| `aura_enchanted_selection` | `aura_rules_32` |
| `bind_demon_curse_selection` | `bind_rules_32` |

`mod_disabled_debug` is true while the active mod holds `data/global/.DISABLE_DEBUG`. `Refresh` logs
`Active mod disabled D2RLoader debug functionality.` when the marker appears and `Active mod debug-disable marker cleared.`
when it goes away or the mod is unloaded. The probe runs on every `Refresh` whenever a `ModFileProbe` is wired, with or without a
settings source.

## Faults

A source that throws, or raises a structured exception, is handled by the plugin-fault rule:

- **During gameplay** (`FaultHandler::in_gameplay`): `FaultHandler::end_process` is called inside the fault, with the
  structured exception when there is one, so the host ends the process with a local crash dump. Nothing is sent anywhere.
- **Outside gameplay**: one ERROR line, and the source stays stopped (its entries answer the vanilla values and the source
  is not called again) until the next `Refresh`.

A fault in the log sink writes no log line.

## The fault bindings

`FaultCore` (`openloader/compat/fault_core.hpp`) provides the `core.fault.in_gameplay` and `core.fault.end_process`
bindings that every export group requires. It takes the same `FaultHandler` as `CombatHost`. `Install` makes it the
handler that the two functions answer, `Bind(bindings)` sets both in the registry, and `Uninstall` (or the destructor)
removes it again.

- `core.fault.in_gameplay` answers the handler. With no handler installed, or when the handler throws, it answers false, so a
  fault then counts as outside gameplay and the faulting behaviour is switched off.
- `core.fault.end_process` calls `FaultHandler::end_process`, which writes the local crash dump and ends the process. It sends
  nothing. With no handler installed, or when the handler returns, it aborts.
