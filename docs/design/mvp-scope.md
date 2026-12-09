# MVP scope (Milestone 1)

Milestone 1 proves that any host can attach the open core through the host-attach interface
([host-attach.md](host-attach.md)), load PluginSDK ABI 4/5 plugins and drive them. On the open side
everything runs against `ol_fakehost.exe` and the fakegame only; no image is involved.

## The seam (Sm-MVP)

| Piece | Where |
|---|---|
| Host-attach v1 (MIT) | `sdk/include/openloader/host/attach.h`; diagnostics (not frozen) `diagnostics.h` |
| Internal lane contracts | `core/include/openloader_internal/`: `registry.h`, `attach_contract.h`, `thread_queue.h`, `hook_service.h`, `plugin_host.h`, `compat_adapter.h` |
| Composition order | `core/compose/compose.h` |
| Manifest schema v2 | `manifests/schema/`, [manifest-schema.md](manifest-schema.md) |
| Reference host | `tests/fakegame/core/`, `tests/fakegame/host/` |
| Contract tests | `core/compose/seam_tests/` (ctest `seam.contract`, label `SEAM`), `manifests/schema/test_validate_manifest.py` (`manifest.schema.v2`), `attach.refuse-foreign-pe` (`ATTACH`) |

Every lane builds against these headers alone (target `ol_seam_headers`) and touches no other lane's
private headers. Lanes publish their own interfaces into the session `Registry` in the compose order
Boot → Runtime → Host → Compat, then resolve each other's interfaces in a link phase in the same order,
and unlink/withdraw in reverse (`core/compose/compose.h`).

| Interface | Header | Published by | Used by |
|---|---|---|---|
| `HostServices`, `LifecycleHub` | `registry.h`, `plugin_host.h` | M-L1 | M-L2, M-L3 (sinks for Lifecycle 1, Thread 13, worker shutdown) |
| `ThreadQueues`, `ManifestStore`, `HookService` | `thread_queue.h`, `hook_service.h` | M-L2 | M-L1, M-L3 |
| `PluginHost`, `OwnerResolver`, `ServiceTableSource`, `ServiceTableRegistrar` | `plugin_host.h`, `compat_adapter.h` | M-L3 | M-L1 (`loadAll`/`unloadAll`), M-L2 (owners; registers tables 10 and 19), M-L7 |
| `CompatAdapter` (`bindPlugin`/`unbindPlugin`/`findBinding`) | `compat_adapter.h` | M-L7 | M-L3 (binds each loaded ABI 4/5 plugin) |

## MVP cut per lane

| Lane | In the MVP | Publishes / uses | Later |
|---|---|---|---|
| **M-L1** attach + boot | `ol_host_attach`/`ol_host_detach`/`ol_host_get_interface_version` on `attach_contract.h`; exception wall (`OL_ERR_INTERNAL` + rollback); compose/decompose driver; callback dispatch; attach-time hooks before return; ready signal [SP-01]; `no_dialogs` [SP-04]; log-line contract [SP-06]; integration guide; retire `core/attach/include/` | publishes `HostServices`; uses `ManifestStore`, `HookService`, `ThreadQueues` | guards [LH-09..11], table-load guard [SP-03] |
| **M-L2** runtime + hooks | schema-v2 `ManifestStore` (file or directory, all-or-nothing, hash-only) replacing the kit reader; image identity [LH-22]; thread identity + queues [LH-21]; `HookService` on `core/patching`: chains [LH-01], before/after/replace + exclusive [LH-02], owner + chain query [LH-03], in-flight waits [LH-13]; ABI 4 legacy exclusive mode; Diagnostics 10, Mutation 19; retire the kit `hook.cpp`/`manifest.cpp` | publishes `ThreadQueues`, `ManifestStore`, `HookService` | named `hooks.h` API, [LH-04], [LH-15], [LH-24] |
| **M-L3** plugin host | discovery, load order + cycles [LH-07], ABI probe, owners, fault policy [LH-12], workers [LH-14], typed config [CF-02], loader settings [CF-03], Resource 2 via host VFS [LH-16], SharedEvent 9, PluginCommunication 21, Lifecycle 1, Thread 13 | publishes `ServiceTableSource`; uses `HostServices`, `ThreadQueues`, `HookService::removeOwner` on unload | Open API vending [LH-20], [LH-23], [LH-05], [LH-06], [LH-08], console [LH-18], [CF-01], [CF-04], approval [SP-02], archives [SP-05] |
| **M-L7** ABI 4/5 compat | ABI 4 context + query, ABI 5 entry + manifest; routing via `routeServiceQuery`; vendored SDK; compat matrix | publishes `CompatAdapter`; uses `ServiceTableSource` | other ServiceIds, ABI 5 services 22–24, core-export twins [LH-17] |

## ServiceIds

| Set | IDs | Answer |
|---|---|---|
| MVP | 1 Lifecycle, 2 Resource, 9 SharedEvent, 10 Diagnostics, 13 Thread, 19 Mutation, 21 PluginCommunication | the provider's table (`ServiceTableSource`) |
| Unsupported, ABI 4 | 3–8, 11, 12, 14–18, 20 | no table, the SDK's `Unavailable` result, one `OL-UNSUPPORTED <id> plugin=<pluginId>` line per plugin and id per session |
| Unsupported, ABI 5 | 22, 23, 24 (and the ABI 4 list) | as above |
| Not defined for the plugin's ABI | e.g. 22 from an ABI 4 plugin, 0, 25+ | `UnknownService`, no table, no line |

`compat_adapter.h` holds these sets and the routing rule as code; the seam tests check every ID.

## Acceptance (open half, M-FAKE)

On both runners: `ol_fakehost.exe` attaches the merged core; ABI 4/5 examples load; every MVP ID
answers; every other ID gives the unsupported answer; detach unloads in reverse order and restores
every hook. The fakehost refuses any PE that is not the fakegame before mapping it.

## Transition notes

- Until M-L1 lands, `core/attach/include/openloader/host/attach.h` (draft) and the canonical header
  share an include name. No target may see both (the v1 header refuses to compile after the draft);
  `ol_fakehost` builds with the draft, `ol_fakehost_v1` with v1. Retargeting to `sdk/include`:
  M-L1 for `core/attach` and `core/boot` (it also deletes the draft), M-L2 for `core/runtime`. M-L1 removes the draft and switches `ol_fakehost` to v1, then registers the v1-only modes
  `grown-structs`, `pe-header-cleared` and `bad-image-hash`.
- The fakehost's expectations still describe the kit runtime (one attach-time counter hook on
  `site_frame`). When M-L1/M-L2 retire that runtime, the expectations in
  `tests/fakegame/host/fakehost.cpp` must move with it; that file belongs to the seam owner, so the
  change needs an ownership grant.

## Behaviour constraints (DC-1..DC-4)

These hold for everything built on this seam, stated at behaviour level only.

- **DC-1 Game browser or registry.** Off by default, disclosed before first use, every sent field
  documented. Hosting a game "unlisted" sends nothing to any registry or browser server. No MVP lane
  adds one.
- **DC-2 Update checks.** Opt-in or clearly disclosed, and never download-and-run.
- **DC-3 No hosting through a third-party game browser** in any test run; outbound registry traffic and
  automatic router port mapping stay blocked. If a port-mapping fallback is ever added, every mapping
  has a lease and is removed on exit.
- **DC-4 Listeners loopback-only; no off-host crash reports.** A runtime that hosts an image forces
  every network listener in that image to bind loopback (both loopback families where the listener is
  dual-stack), suppresses its LAN broadcast, and neutralises any off-host crash-report path, including
  for input arriving over loopback. The fix is made per call site. Nothing in this repository names the
  sites; the open core and fakegame open no listeners.
