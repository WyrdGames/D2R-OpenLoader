# D2R-OpenLoader (`OpenLoader`)

Repository: `https://github.com/WyrdGames/D2R-OpenLoader`

`D2R-OpenLoader` is an open-source, clean-room, client-first mod loader for Diablo II: Resurrected (`D2R.exe`). It targets offline single-player (`-mod`), local LAN, and TCP/IP Direct Join to `d2rgs` (`arcane-protocol`).

## Legal & Clean-Room Boundaries

- **Legitimate copy required:** You must own a legitimate copy of Diablo II: Resurrected.
- **Zero Blizzard bytes:** This repository and its releases contain no Blizzard Entertainment game assets, binaries, memory dumps, or proprietary bytes.
- **Offline / `d2rgs` only:** No login, licence, DRM, auth-token, or Battle.net code is included or supported. All binaries are plain, unpacked, unobfuscated builds from public source.
- **No affiliation:** This project is not affiliated with, endorsed by, or associated with Blizzard Entertainment.

## Licensing

- **Loader core, launcher, proxy, and `openloader-lua`:** GNU Lesser General Public License v3.0 ([LICENSE](LICENSE)).
- **Public SDK headers (`sdk/include/openloader/`):** MIT License ([sdk/include/openloader/LICENSE](sdk/include/openloader/LICENSE)).
- **Third-party notices:** See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Building

Configure and build using the included CMake presets:

```bash
# Host-neutral (Linux X6 / SDK / conformance tests)
cmake --preset linux-x6
cmake --build --preset linux-x6
ctest --preset linux-x6

# Windows native (MSVC)
cmake --preset windows-msvc
cmake --build --preset windows-msvc
ctest --preset windows-msvc

# Linux cross-compile (msvc-wine toolchain; set OPENLOADER_MSVC_WINE_ROOT)
cmake --preset msvc-wine
cmake --build --preset msvc-wine
```
