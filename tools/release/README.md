# OpenLoader: first run

OpenLoader runs your own Diablo II: Resurrected install, offline, without patching or replacing any game
file. It installs into one folder inside the game folder, `<D2R>\OpenLoader\`, and can sit next to
D2RLoader.

In this guide `<D2R>` is the folder that holds `D2R.exe`.

## Before you start

- A complete game install: `<D2R>\D2R.exe`, `<D2R>\.build.info` and `<D2R>\Data\`.
- **A build manifest that matches your `D2R.exe`.** The release does not include one. A manifest is a
  TOML file, or a folder of them, that identifies the game executable and names the places OpenLoader may
  hook. It must pin the executable with `[image] key` and `[image] sha256`. Put it at `<D2R>\manifest`,
  or anywhere else and pass `--manifest <path>` when you start the game.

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
launch_openloader.bat -mod MyMod
```

- `--dry-run` checks the game folder, the executable and the manifest, then exits without starting.
- `-mod <name>` (or `--mod <name>`) runs the mod in `<D2R>\mods\<name>\`. The name is one folder name,
  not a path.
- `--help` lists every option. The launcher accepts only the options listed there.
- Relative paths in an option are read from the folder you start the script in.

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

Add `--log openloader.log` to keep the launcher's messages in a file.

| What you see | What to do |
|---|---|
| Installer: `D2R.exe` or `Data` was not found | Pass the game folder itself, the one that holds `D2R.exe`. |
| Installer: the package is incomplete | Extract the whole ZIP before running the installer. |
| Installer: could not copy every file | Close the game. Run as administrator if the folder needs it. |
| Exit code 14: no `.build.info` or no CASC storage | The install is incomplete; repair or update it. Use the install's own `.build.info`. |
| Exit code 15: `.build.info` and `Data\` differ | Repair or update the install so both describe one build. |
| Exit code 16: data build refused | Your data policy does not allow this build. |
| Exit code 12: manifest missing or unreadable | Provide a manifest, or check the `--manifest` path. |
| Exit code 10, 11 or 13: image does not match | `D2R.exe` is not the executable the manifest was made for, often after a game update. Get a matching manifest. |
| Exit code 1, naming a mod | Pass only the folder name, and check that `<D2R>\mods\<name>\` exists and is spelled that way. |
| Exit code 1, naming a `--config` file | Correct the path, or leave `--config` out to use `<D2R>\OpenLoader\OpenLoader.toml`. |
| Exit code 1, `unrecognised argument` | Remove the option, or check its spelling with `--help`. |
| Folder names with spaces, brackets or non-English letters | These are supported. Keep the path in double quotes. |

More on the game data checks: `docs\user\guide\retail-data.md`.
