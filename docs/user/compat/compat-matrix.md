# Plugin compatibility matrix (ABI 4 and ABI 5)

OpenLoader loads plugins written for the PluginSDK ABI 4 and ABI 5. This page lists which of the
SDK's services a plugin can use in the current release (the MVP) and what a plugin gets back for
the others. Plugins do not need to be rebuilt.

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

A plugin asks for a service by number with the SDK's `QueryService`. The answer depends only on the
number and on the plugin's ABI.

| ServiceId | Service | ABI 4 | ABI 5 |
|---|---|---|---|
| 1 | Lifecycle | supported | supported |
| 2 | Resource | supported | supported |
| 3 | CustomTable | unsupported | unsupported |
| 4 | Panel | unsupported | unsupported |
| 5 | Inventory | unsupported | unsupported |
| 6 | Network | unsupported | unsupported |
| 7 | Input | unsupported | unsupported |
| 8 | DataTable | unsupported | unsupported |
| 9 | SharedEvent | supported | supported |
| 10 | Diagnostics | supported | supported |
| 11 | GameRule | unsupported | unsupported |
| 12 | Widget | unsupported | unsupported |
| 13 | Thread | supported | supported |
| 14 | Localization | unsupported | unsupported |
| 15 | Item | unsupported | unsupported |
| 16 | Http | unsupported | unsupported |
| 17 | ItemInteraction | unsupported | unsupported |
| 18 | Encounter | unsupported | unsupported |
| 19 | Mutation | supported | supported |
| 20 | Overlay | unsupported | unsupported |
| 21 | PluginCommunication | supported | supported |
| 22 | ChatCommand | not defined | unsupported |
| 23 | Combat | not defined | unsupported |
| 24 | Stat | not defined | unsupported |

The supported set is **1, 2, 9, 10, 13, 19 and 21**. A supported service answers with its table
when the plugin asks for the table version the core offers (version 1 for all seven). Any other
version gets `UnsupportedVersion`.

## What an unsupported service answers

For an unsupported ServiceId the plugin gets, every time it asks:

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
| `Success` | 0 | A supported service and version. |
| `InvalidArgument` | 1 | The output pointer or the context is null. |
| `UnknownService` | 2 | An id the plugin's ABI does not define. |
| `UnsupportedVersion` | 3 | A supported service, a version the core does not offer. |
| `Unavailable` | 4 | An unsupported service, or no provider for a supported one right now. |
| `OwnerInactive` | 5 | The plugin is not loaded any more (or never was), so its query is refused. |

The output pointer is written on every path: after any call it is either the table or `nullptr`.

## Later releases

The unsupported services move to the supported set as the core grows them; this page changes with
each release. Nothing in the numbering changes: the ServiceIds are part of the SDK's ABI.
