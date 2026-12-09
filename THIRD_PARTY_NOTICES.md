# Third-Party Notices

This repository incorporates or references the following third-party components. Full upstream license texts are preserved alongside every vendored source tree.

## toml++

- **License:** MIT License
- **Upstream:** https://github.com/marzer/tomlplusplus
- **Version:** v3.4.0 (from `third_party/tomlplusplus/include/toml++/toml.hpp`)
- **Location:** `third_party/tomlplusplus/` (vendored, license at `third_party/tomlplusplus/LICENSE`)

## D2RLoader / PluginSDK

- **License:** MIT License
- **Copyright:** 2026 D2RLoader contributors
- **Version:** tag `v0.3.0`
- **Scope:** Public plugin SDK headers, CMake helpers and contract tests, used for the plugin service and API struct layouts and the config embedding helper. Later SDK releases (`v0.4.0`, `v0.5.0`) will be used strictly for ABI 4/5 compatibility adapters and tests and are not vendored.
- **Location:** `third_party/d2rl_pluginsdk/` (vendored, license preserved at `third_party/d2rl_pluginsdk/LICENSE`)

## Zydis

- **License:** MIT License
- **Upstream:** https://github.com/zyantific/zydis.git
- **Version:** tag `v4.1.1`, pinned to commit `a2278f1d254e492f6a6b39f6cb5d1f5d515659dc`
- **Scope:** Fetched at test-configure time by `core/patching/CMakeLists.txt` for the decoder differential tests when `OPENLOADER_PATCHING_REFERENCE_TESTS` is `ON`. Not vendored and not linked into any shipped binary.

## Iblis-Resurrected

- **License:** MIT License
- **Scope:** Reference only (`Structs.h` and associated D2MOO structural notices). No `data/excel/` assets, no retail build addresses, and no reconstructed function bodies are included.
- **Status:** Reference notice placeholder
