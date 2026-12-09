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
- **Scope:** Public plugin SDK headers, CMake helpers and contract tests, used for the plugin service and API struct layouts and the config embedding helper.
- **Location:** `third_party/d2rl_pluginsdk/` (vendored, license preserved at `third_party/d2rl_pluginsdk/LICENSE`)

## D2RLoader / PluginSDK v0.4.0 (ABI 5 headers)

- **License:** MIT License
- **Copyright:** 2026 D2RLoader contributors
- **Version:** `v0.4.0`, source commit `27491caea045acb3b1715ac13a95508c665163be` (no `v0.4.0` tag upstream)
- **Scope:** The unchanged `include/` tree, used only by the ABI 5 compatibility adapter (`compat/abi5/`) and its tests.
- **Location:** `third_party/d2rl_pluginsdk/abi5/` (vendored, license preserved at `third_party/d2rl_pluginsdk/abi5/LICENSE`)

## Zydis

- **License:** MIT License
- **Upstream:** https://github.com/zyantific/zydis.git
- **Version:** tag `v4.1.1`, pinned to commit `a2278f1d254e492f6a6b39f6cb5d1f5d515659dc`
- **Scope:** Fetched at test-configure time by `core/patching/CMakeLists.txt` for the decoder differential tests when `OPENLOADER_PATCHING_REFERENCE_TESTS` is `ON`. Not vendored and not linked into any shipped binary.

## Iblis-Resurrected

- **License:** MIT License
- **Scope:** Reference only (`Structs.h` and associated D2MOO structural notices). No `data/excel/` assets, no retail build addresses, and no reconstructed function bodies are included.
- **Status:** Reference notice placeholder
