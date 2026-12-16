# OpenLoader Windows x64 host (`host/`)

Windows x64 host runtime, compat DLL, and launcher for OpenLoader. Builds link against the core OpenLoader static libraries built from the repository root (`..`).

## Binaries (`build/host-msvc-wine/bin/`)

| Binary | What it is |
|---|---|
| `OpenLoaderCompatCore.dll` | Shared build of the static `ol_compat_core`. All 763 D2RCore names and ordinals are real PE exports: 494 thunks (`mov eax, slot; jmp [olp_slots+8*slot]`), 269 KERNEL32 PE forwarders, 151 of them NONAME. The `.def`, thunk table and slot table are generated at build time from `ol_cr_register_all()` by `olp_gen_exports.exe` under Wine. Before `olp_set_bindings` every thunk slot points at a trap that names the ordinal and fails fast. After the registry fills the slots, `olp_set_bindings` installs the startup overrides when the table carries them: the 21 startup-stage ordinals tail-jump to their game originals (`host.stage.*`), and `UpdateWidget` (1002) updates children as shipped does. Each set is installed whole or refused (compat ABI 4). No work runs in DllMain. The profile redirect serves the image's `D2RCore.dll` import with this DLL. |
| `ol_private_host.dll` | Host adapter, loaded with `LoadLibrary`, API `olp_host_get_api(1)`. It owns the image profiles (`d2r-91923-clean`, `fakegame-smoke`) and implements `ol_host_services` (log sink, MPSC `postToGameThread`, `vfsRead` over the table's `game.fn.file_open/size/read/close` once the first driver event has run, and `resolveGameSymbol` over the table plus the `compat.fn.*` names served from `OpenLoaderCompatCore.dll` exports). It loads the manifest index and the binding table, with a same-name manifest anchor check (rva at open, masked hash after mapping). It also holds the frame/UI/create/destroy drivers. For `d2r-91923-clean` they are driven by `core.*` host callbacks that the compat core calls (`hostdll/core_callbacks.cpp`): UI frame from the `UpdateWidget` root, frame from the server tick (1110), create and destroy from 1156 and 1157. No inline sites are installed there, and the profile refuses to bind without the stage and widget overrides. For `fakegame-smoke` the drivers are register-preserving MASM stubs on manifest-named sites, installed through `InstallHostInlineHook` and chained over core hooks. The DC-4 import guard covers WS2_32 `bind`/`sendto`/`WSASendTo`: loopback only, no UDP 8086. It also refuses every process-launch import (`CreateProcessA/W`, `WinExec`, `ShellExecute[Ex]A/W`, matched by name in any descriptor and by bound address for ordinal imports and for descriptors without an import lookup table, which also match the WS2_32 exports by address), so the crash reporter and external URLs never start (`OLP-GUARD dc4 ... crash_reporter=iat-blocked proc_slots=N`). When built with pinned owner manifests, `d2r-91923-clean` reads them only through the pinned-integrity check below. Teardown is explicit and stays off the loader lock. |
| `ol_private_launch.exe` | The `ol_mapper_core` flow plus the host DLL. When pinned owner manifests are compiled in, it first checks the pinned integrity of the owner manifests and binding table, then parses the manifest from those verified bytes and requires its `[image] sha256` (checked against the image in `--dry-run` too). It registers the host's profiles, loads the local runtime binary patch table (`*.olpatch`, auto-discovered or passed via `--patch-table <path>`), forwards game arguments (`--game-args "..."`, or everything after `--`, and `--mod X` becomes `-mod X`) through `game.var.launch_command_line_w/_a` into the compat `GetCommandLineW/A`, and requires the DC-3 marker for `d2r-91923-clean`. It requires OL-READY `manifest=verified` and runs the compat handoff (`PrepareGame`, then `run_binders` must be CONFIRMED, then `InitializeGame`). `--stop-before-entry` and `--dry-run` are supported. Its preferred base is `0x200000000`, so `0x140000000` stays free for the image. |

The compat ABI is `include/olp/compat_api.h` and the host ABI is `include/olp/host_api.h`.

## Build and check

Set `OPENLOADER_MSVC_WINE_ROOT` to your MSVC-via-Wine toolchain root (and optionally `CMAKE`, `OUT`, `OLP_OWNER_MANIFESTS`, or `OLP_IMAGE`):

```sh
OPENLOADER_MSVC_WINE_ROOT=<msvc-wine-root> ./host/build.sh
OPENLOADER_MSVC_WINE_ROOT=<msvc-wine-root> OLP_OWNER_MANIFESTS=<owner-manifests-dir> ./host/build.sh
OPENLOADER_MSVC_WINE_ROOT=<msvc-wine-root> OLP_IMAGE=<file-layout-image> ./host/build.sh
```

`olp_compat_override_test.exe` (`tests/compat_override_test.cpp`) checks the stage, archive-mode and `UpdateWidget` overrides under Wine. `olp_task_container_test.exe` (`tests/task_container_test.cpp`) drives the compat core's ordinal 1361 over the host's `core.fn.task_*` (`hostdll/task_container.cpp`) on a built container, with stand-ins for the game's `host.task.*` helpers; with `OLP_IMAGE` set it repeats the run on the real helpers of that image. The smoke test (`smoke/run_smoke.py`) runs against the synthetic fakegame: a full attach and frame run, a dry run, a refusal of any image that lacks the fakegame marker, and (when owner manifests are pinned) the pinned `d2r-91923-clean` integrity refusals (exit 51/52) through the launcher. `olp_image_guard_test.exe` checks the DC-4 socket matrix and process-launch refusal on synthetic import tables.

## Optional pinned integrity (`integrity/`)

`OLP_OWNER_MANIFESTS` is optional and defaults to empty (`""`, unpinned open-source build), in which case CMake generates an unpinned 0-entry pin table (`generated/olp_pins.gen.cpp`) so the host builds and passes synthetic tests cleanly. If `OLP_OWNER_MANIFESTS` is explicitly set to a non-empty path, CMake fails closed when `d2r-91923-clean/*.toml` or `bindings/d2r-91923-clean.toml` is missing or incomplete.

When `OLP_OWNER_MANIFESTS` points to a local directory containing `d2r-91923-clean/*.toml` alongside `bindings/d2r-91923-clean.toml`, CMake pins their SHA-256 digests (with `CMAKE_CONFIGURE_DEPENDS`, so any change re-pins on the next build) into `generated/olp_pins.gen.cpp`. For pinned image keys, the launcher and the host open each read the files once and use only bytes that match. The launcher hands the core the verified manifest bytes (`ol_host_attach_info.manifestBuffers`, no `manifestPath`, so a core without buffer support refuses), and the host hands the compat `olp_set_bindings` the table bytes it read with its profile key. The compat core never reopens the table, and a pinned profile key needs the pinned bytes whatever key the table declares. A 1-byte change anywhere, or a missing or extra `*.toml` (any case), fails closed with `[OL-INTEGRITY]`/`[OLP-INTEGRITY]` before anything is mapped; the launcher writes its refusal to stderr and to `--log`. Other image keys (the fakegame) are not pinned.

## Local runtime patch tables (`*.olpatch`)

Runtime binary patch tables (`*.olpatch`, e.g. `clean91923.olpatch`) are strictly local alongside `d2r-91923-clean.exe` and `owner-manifests/` and are never shipped in git or public `OpenLoader.zip`. At launch they are either auto-discovered next to the local installation or passed explicitly via `--patch-table <path>`.

## Exit codes (in addition to the mapper codes)

40 host DLL, 41 host open (manifest, table, profile), 42 DC-3 marker, 43 not the fakegame, 44 compat DLL,
45 bind (anchors, compat registry), 46 no OL-READY `manifest=verified` or driver install failed, 47 detach, close or sites
not restored, 48 compat handoff, 49 entry export missing, 50 game allocator, 51 pinned owner manifests differ
(bytes, missing or extra file, no `[image] sha256`), 52 pinned binding table differs or is not given.
