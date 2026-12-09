# Plugin compatibility matrix (ABI 4 and ABI 5)

OpenLoader loads plugins written for the PluginSDK ABI 4 and ABI 5. This page lists which of the
SDK's services a plugin can use, what a plugin gets back when a service is not available, and the
named core-export twins that replace the ordinal-based host core surface.

## Which plugins load

| Plugin ABI | Loads | Notes |
|---|---|---|
| 4 | yes | SDK v0.3.0 and later. ServiceIds 1 to 21 exist. |
| 5 | yes | SDK v0.4.0 and later. Adds ServiceIds 22 to 24. |
| anything else | not by this layer | An ABI number outside 4 and 5 is refused before the plugin runs. |

A plugin is accepted only when its embedded manifest (the ABI number in the DLL's resources) and
its plugin info agree on the ABI, and that ABI is 4 or 5. A plugin whose manifest says ABI 5 but
whose info says ABI 4 (or the other way round) is refused.

## Services

A plugin asks for a service by number with the SDK's `QueryService`. Every defined ServiceId is
routed to the host's service provider. The answer depends on whether the host supplied a backend
for that area.

| ServiceId | Service | ABI 4 | ABI 5 | Backend area |
|---|---|---|---|---|
| 1 | Lifecycle | routed | routed | runtime |
| 2 | Resource | routed | routed | runtime |
| 3 | CustomTable | routed | routed | gamedata |
| 4 | Panel | routed | routed | frontend |
| 5 | Inventory | routed | routed | gamedata |
| 6 | Network | routed | routed | net |
| 7 | Input | routed | routed | frontend |
| 8 | DataTable | routed | routed | gamedata |
| 9 | SharedEvent | routed | routed | runtime |
| 10 | Diagnostics | routed | routed | runtime |
| 11 | GameRule | routed | routed | gamedata |
| 12 | Widget | routed | routed | frontend |
| 13 | Thread | routed | routed | runtime |
| 14 | Localization | routed | routed | localization |
| 15 | Item | routed | routed | gamedata |
| 16 | Http | routed | routed | net |
| 17 | ItemInteraction | routed | routed | gamedata |
| 18 | Encounter | routed | routed | gamedata |
| 19 | Mutation | routed | routed | runtime |
| 20 | Overlay | routed | routed | frontend |
| 21 | PluginCommunication | routed | routed | runtime |
| 22 | ChatCommand | not defined | routed | net |
| 23 | Combat | not defined | routed | combat |
| 24 | Stat | not defined | routed | combat |

**Routed** means the query reaches the host's service provider. When the host supplied a backend
for that area, the plugin gets the service table. When the host did not supply a backend, the
plugin gets the documented **unsupported** answer (see below).

**Not defined** means the plugin's ABI does not define the service: the query returns
`UnknownService`, no table and no log line.

## What an unsupported service answers

When the host has not supplied a backend for a service, the plugin gets:

- no table: the output pointer is set to `nullptr`;
- the SDK's `Unavailable` result (value 4);
- one log line per plugin and ServiceId for the whole session, however often the plugin asks:

  ```
  OL-UNSUPPORTED <id> plugin=<pluginId>
  ```

  for example `OL-UNSUPPORTED 16 plugin=my.plugin`. It is logged at warning level under the
  subsystem `compat`.

A plugin that treats these services as optional should check the result of `QueryService` and carry
on without them. A plugin that cannot work without one will fail to load its feature and the line
above tells you which service it was.

## Ids a plugin's ABI does not define

An ABI 4 plugin asking for 22, 23 or 24, and any plugin asking for 0 or for a number above 24, gets
`UnknownService` (value 2), no table and no log line. Those numbers are not services of that ABI.

## Other answers

| Result | Value | When |
|---|---|---|
| `Success` | 0 | A service with a backend supplied, and the requested version. |
| `InvalidArgument` | 1 | The output pointer or the context is null. |
| `UnknownService` | 2 | An id the plugin's ABI does not define. |
| `UnsupportedVersion` | 3 | A service with a backend, a version the backend does not offer. |
| `Unavailable` | 4 | A service whose backend the host did not supply, or no provider right now. |
| `OwnerInactive` | 5 | The plugin is not loaded any more (or never was), so its query is refused. |

The output pointer is written on every path: after any call it is either the table or `nullptr`.

## Core-export twins (named `ol_*` exports) [LH-17]

OpenLoader provides named C-ABI `ol_*` functions that mirror every public export of the host core
DLL. A host or a clean-room compat layer maps the ordinal surface onto these named exports. The
twins route to the corresponding OpenLoader service or backend when supplied; otherwise they return
a safe default (empty string, false, 0, or no-op).

### Core exports (ordinals 1..15)

| Ordinal | Core name | Twin name | Default |
|---|---|---|---|
| 1 | `Version` | `ol_version` | `""` |
| 2 | `HasActiveMod` | `ol_has_active_mod` | `false` |
| 3 | `IsDebugModeEnabled` | `ol_is_debug_mode_enabled` | `false` |
| 4 | `RegisterCommand` | `ol_register_command` | `false` |
| 5 | `RegisterCVar` | `ol_register_cvar` | `false` |
| 6 | `WriteConsoleMessage` | `ol_write_console_message` | no-op |
| 7 | `GetModBuildVersion` | `ol_get_mod_build_version` | `0` |
| 8 | `InitModIntegration` | `ol_init_mod_integration` | `false` |
| 9 | `UpdateModIntegration` | `ol_update_mod_integration` | `false` |
| 11 | `CompileModBins` | `ol_compile_mod_bins` | `false` |
| 12 | `PackModMpq` | `ol_pack_mod_mpq` | `false` |
| 13 | `IsInGame` | `ol_is_in_game` | `false` |
| 14 | `ExecuteConsoleCommand` | `ol_execute_console_command` | `false` |
| 15 | `PrepareHostEnvironment` | `ol_prepare_host_environment` | `false` |

### Reimplementation exports (ordinals 2000..2007)

| Ordinal | Core name | Twin name | Default |
|---|---|---|---|
| 2000 | `GetLevelIdFromUnit` | `ol_get_level_id_from_unit` | `0` |
| 2001 | `GetLevelIdFromRoomContext` | `ol_get_level_id_from_room_context` | `0` |
| 2002 | `GetItemHandednessForUnit` | `ol_get_item_handedness_for_unit` | `0` |
| 2003 | `CanEquipItemPair` | `ol_can_equip_item_pair` | `false` |
| 2004 | `GenerateUnitCastId` | `ol_generate_unit_cast_id` | `0` |
| 2005 | `SetUnitCastId` | `ol_set_unit_cast_id` | no-op |
| 2006 | `TryGetMonumodConstant` | `ol_try_get_monumod_constant` | `false` |
| 2007 | `CastAmplifyDamage` | `ol_cast_amplify_damage` | no-op |

A host registers the bridge at compose/link time (`setCoreExportBridge`). The bridge is a table of
function pointers; each slot defaults to nullptr (safe default). No ordinal `.def` file is provided
here; ordinal mapping belongs to a host or to the clean-room compat layer.

## Later releases

Services move from unsupported to supported as the host grows backends for them; this page changes
with each release. Nothing in the numbering changes: the ServiceIds are part of the SDK's ABI.
