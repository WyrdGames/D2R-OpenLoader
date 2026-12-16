# OpenLoader: first run

OpenLoader runs your own Diablo II: Resurrected install, offline, without patching or replacing any game
file. It installs into one folder inside the game folder, `<D2R>\OpenLoader\`, and can sit next to
D2RLoader.

In this guide `<D2R>` is the folder that holds `D2R.exe`.

## Before you start

- A complete game install: `<D2R>\D2R.exe`, `<D2R>\.build.info` and `<D2R>\Data\`.
- **Back up your saves first.** Before your first launch or switching from D2RLoader, copy your
  `Saved Games\Diablo II Resurrected` folder (including any mod saves or stash sidecar files) to a safe place.
- **No pre-built manifest required.** The release ships zero offsets, zero entry tables and no game binary
  data. On first run without `--manifest` (and with no `<D2R>\manifest`), OpenLoader automatically
  generates a local identity-only manifest from your own `D2R.exe`. See [Build manifests](#build-manifests)
  for custom or pinned manifests.

## Clean install

1. Extract the whole `OpenLoader.zip` into its own new folder, such as `Downloads\OpenLoader-release`.
   Do not extract it into the game folder: the package has a `data\` folder, which would be merged into
   the game's `Data\`.
2. Drag your game folder onto `install_openloader.bat`, or run:

   ```bat
   install_openloader.bat "C:\Program Files (x86)\Diablo II Resurrected"
   ```

The installer writes only inside `<D2R>\OpenLoader\`. It does not touch `D2R.exe`, `Data\`,
`.build.info`, `D2RLoader.exe` or `d2rloader\`. It creates `OpenLoader.toml` from
`OpenLoader.toml.example`. If the game folder is under `Program Files`, Windows may require you to run it
as administrator.

## Start the game

Run `<D2R>\OpenLoader\launch_openloader.bat`, or make a shortcut to it. It finds the game folder by
itself and passes every argument on to the launcher.

```bat
launch_openloader.bat --dry-run
launch_openloader.bat --manifest "D:\manifests\my-build"
launch_openloader.bat -mod SampleMod
launch_openloader.bat -txt
launch_openloader.bat -- -mod SampleMod -txt
```

- `--dry-run` checks the game folder, the executable and the manifest, then exits without starting.
- `-mod <name>` (or `--mod <name>`) runs the mod in `<D2R>\mods\<name>\`. The name is one folder name,
  not a path.
- `-txt` and `-- <game args...>` forward those game switches directly to the mapped game process while
  stripping OpenLoader launcher flags.
- `-debug_mode` (`--debug-mode`) enables the debug-mode feature (overriding `[core] debug_mode = false`)
  and starts debug mode active immediately at boot; `-no_debug_mode` (`--no-debug-mode`) starts with debug
  mode off and disables the feature completely so runtime `debug_mode` toggling is refused (case-insensitive;
  if both are given, the last flag wins; also accepted after `--`).
- `--log <path>` writes launcher messages to a file. When `--log` is passed before `--`, CLI usage errors
  are written to that log file as well as `stderr`.
- `--help` lists every launcher option. Options before `--` must be listed there; arguments after `--`
  are passed through to the game.
- Relative paths in an option are read from the folder you start the script in.

## Build manifests

OpenLoader identifies `D2R.exe` with a schema-v2 manifest (`image.toml`) before launching:

- **Automatic first-run identity manifest:** When `--manifest` is not passed, OpenLoader checks
  `<D2R>\manifest` first (honoring any user-placed manifest). If none is present, it automatically
  generates a local schema-v2 identity-only manifest (`image.toml`) derived strictly from your own local
  `D2R.exe` PE64 headers (`TimeDateStamp`, `SizeOfImage`) and SHA-256 digest, containing zero offsets, zero
  entry tables, and no shipped binary data.
- **Storage location:** The auto-generated identity manifest is stored at
  `<D2R>\OpenLoader\cache\manifest\<bucket>\image.toml` (falling back to
  `%LOCALAPPDATA%\OpenLoader\manifest\<bucket>\image.toml` if `<D2R>\OpenLoader\` is read-only), keeping
  retail `<D2R>\` files untouched.
- **Automatic refresh after updates:** If your local `D2R.exe` changes (for example after a game update),
  OpenLoader automatically re-scans the executable and atomically refreshes its auto-generated identity
  manifest, logging the `old->new` SHA-256 transition.
- **Fail-closed overrides:** Explicit `--manifest <path>` overrides and pinned or hand-authored manifests
  (including any manifest containing `[[entry]]` sites) remain strictly fail-closed and are never
  overwritten.

## Debug mode

By default (`[core] debug_mode = true` with no debug CLI flags), the debug-mode **feature is enabled
(allowed)**, but debug mode **starts OFF at boot** (normal clean screen, cheats off, debug toggles zeroed).

- **In-game toggle:** open the developer console (`` Ctrl+` ``) and run `debug_mode` (or
  `debug_mode on` / `debug_mode off` / `debug_mode status`) to turn debug mode ON (reveals the debug
  menu bar and enables cheats) or back OFF (hides debug UI, clears debug toggles, disables cheats).
- **Boot active immediately (CLI):** pass `-debug_mode` (or `--debug-mode`) to `launch_openloader.bat`
  to enable the feature (overriding `[core] debug_mode = false`) and start debug mode active immediately
  at boot.
- **Disable the feature completely:** set `debug_mode = false` under `[core]` in
  `<D2R>\OpenLoader\OpenLoader.toml`, or pass `-no_debug_mode` (`--no-debug-mode`) on the command line.
  Debug mode starts OFF at boot and the runtime `debug_mode` command is refused.
- **Precedence (highest to lowest):**
  1. Mod opt-out (`data/global/.DISABLE_DEBUG`) and host policy always win — the feature is disabled,
     debug mode starts OFF, and runtime enabling is refused.
  2. CLI launch flags (`-no_debug_mode` / `--no-debug-mode` vs `-debug_mode` / `--debug-mode`,
     case-insensitive whole tokens; when multiple are passed, the last token wins).
  3. `OpenLoader.toml` `[core] debug_mode = true|false` (default `true`: feature enabled, starts OFF
     at boot).

## Switching from D2RLoader

You do not need to uninstall D2RLoader. `D2RLoader.exe` still starts D2RLoader, and
`launch_openloader.bat` starts OpenLoader.

Settings:

- `<D2R>\OpenLoader\OpenLoader.toml` is OpenLoader's own configuration.
- OpenLoader reads `<D2R>\d2rloader\config\d2rloader.toml` and never writes it. From it, it takes
  `allow_mod_extensions` and `entity_pool_mb` in `[d2rloader.advanced]`. A key that is set in
  `OpenLoader.toml` wins.
- For a mod, `<D2R>\mods\<name>\d2rloader\config\d2rloader.toml` also applies, and its plugin load order
  replaces the one in `OpenLoader.toml`. If you save the mod's settings from the in-game settings page,
  OpenLoader writes that mod's file.

Plugins:

- OpenLoader loads plugins from `<D2R>\d2rloader\plugins\` and
  `<D2R>\mods\<name>\d2rloader\plugins\`.
- While the game runs, plugins may write their logs and settings under those `d2rloader\` folders.
- The bundled Lua plugin is installed at `<D2R>\OpenLoader\plugins\openloader-lua.dll` and is **not loaded
  from there** by `launch_openloader.bat`. To use it, copy it into `<D2R>\d2rloader\plugins\`. D2RLoader
  scans that folder too, and this plugin needs OpenLoader.

## Upgrade

1. Close the game.
2. Extract the new `OpenLoader.zip` into a new folder.
3. Run its `install_openloader.bat` with the same game folder.

Your `OpenLoader.toml` is left exactly as it is, and files you added under `<D2R>\OpenLoader\` stay.
Files that come with OpenLoader, including those in `data\`, `docs\` and `plugins\`, are replaced.
Compare your settings with the new `OpenLoader.toml.example` to see what is new. If you copied the Lua
plugin into `d2rloader\plugins\`, copy the new one there too.

## Uninstall

Run `<D2R>\OpenLoader\uninstall_openloader.bat` and confirm, or from any copy of the script:

```bat
uninstall_openloader.bat "C:\Program Files (x86)\Diablo II Resurrected" --yes
```

This deletes the whole `<D2R>\OpenLoader\` folder, including `OpenLoader.toml`, logs and anything you
added there. Game files and D2RLoader are not touched. Things you or plugins put elsewhere stay, such as
a manifest folder, mods, saves, or files under `d2rloader\`.

## Unattended use

| Script or launcher | No prompts or dialogs |
|---|---|
| `install_openloader.bat` | `--no-pause` |
| `uninstall_openloader.bat` | `--yes --no-pause` |
| `launch_openloader.bat` | `--no-dialogs` |

Setting `OPENLOADER_NO_DIALOGS=1` does the same for the pauses and for the launcher's dialogs. It does not
confirm an uninstall; that still needs `--yes`.

## Troubleshooting

Add `--log openloader.log` (before `--`, if used) to keep the launcher's messages, including CLI usage
errors, in a file as well as `stderr`.

| What you see | What to do |
|---|---|
| Installer: `D2R.exe` or `Data` was not found | Pass the game folder itself, the one that holds `D2R.exe`. |
| Installer: the package is incomplete | Extract the whole ZIP before running the installer. |
| Installer: could not copy every file | Close the game. Run as administrator if the folder needs it. |
| Exit code 14: no `.build.info` or no CASC storage | The install is incomplete; repair or update it. Use the install's own `.build.info`. |
| Exit code 15: `.build.info` and `Data\` differ | Repair or update the install so both describe one build. |
| Exit code 16: data build refused | Your data policy does not allow this build. |
| Exit code 12: manifest missing or unreadable | Check the `--manifest` path or `<D2R>\manifest`, delete `<D2R>\OpenLoader\cache\manifest` if a cached file was interrupted, or verify `<D2R>\OpenLoader\` or `%LOCALAPPDATA%\OpenLoader\` is writable for auto-generation. |
| Exit code 10, 11 or 13: image does not match | `D2R.exe` does not match an explicit `--manifest` or pinned/hand-authored manifest (often after a game update). Update that manifest, or omit `--manifest` (and remove any pinned `<D2R>\manifest` folder) to use the auto-refreshed identity manifest. |
| Exit code 1, naming a mod | Pass only the folder name, and check that `<D2R>\mods\<name>\` exists and is spelled that way. |
| Exit code 1, naming a `--config` file | Correct the path, or leave `--config` out to use `<D2R>\OpenLoader\OpenLoader.toml`. |
| Exit code 1, `unrecognised argument` | Check the option's spelling with `--help`, or pass game-only switches after `--`. |
| Folder names with spaces, brackets or non-English letters | These are supported. Keep the path in double quotes. |

More on the game data checks: `docs\user\guide\retail-data.md`.
