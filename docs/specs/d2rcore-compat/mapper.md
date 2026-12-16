# Open PE64 Mapper & Host Launcher — Specification

**Spec ID:** M-mapper
**Scope:** Generic PE64 user-mode image mapper (`openloader_launch.exe` / `OpenLoaderMapper`) and core-handoff profile
**Target directories:** `mapper/`, `launcher/`, `compat/d2rcore/handoff_profile/`, `tests/mapper/`
**Licence:** LGPL v3 (mapper, launcher, handoff profile); MIT (SDK headers referenced)

---

## 1. Overview

This specification defines a **100% open-source, clean-room, generic Windows x64 PE64 user-mode image mapper and host launcher**. The mapper:

- Accepts an **already-decoded PE64 image file** on disk (supplied by the user).
- Maps it into the current process's virtual address space using standard Windows PE/COFF operations.
- Validates the image against a user-configured schema-v2 manifest (SHA-256 + build identity).
- Loads `OpenLoaderCore.dll` through the host-attach interface (`ol_attach_v1` = `ol_host_attach` from `<openloader/host/attach.h>`).
- Transfers control to the mapped image's entry point.

The mapper is **generic**: it contains no game-specific code, no game-specific addresses or RVAs, no authentication or licence logic, no decode or unpack logic, and no dependency on any specific core DLL beyond the open `OpenLoaderCore.dll` host-attach interface. The core-handoff is a pluggable **profile** (`compat/d2rcore/handoff_profile/`) that configures which DLL name to redirect in the import table and what `ol_host_attach_info` fields to populate; the mapper itself is profile-agnostic.

---

## 2. Terminology

| Term | Definition |
|---|---|
| **Host image** | The PE64 executable file on disk that the mapper loads. |
| **Mapped image** | The host image after it has been mapped into virtual memory. |
| **Mapper** | The PE64 mapping engine (`mapper/`). |
| **Launcher** | The command-line entry point (`launcher/`, produces `openloader_launch.exe`). |
| **Handoff profile** | A configuration module (`compat/d2rcore/handoff_profile/`) that tells the mapper which DLL import to redirect and how to call `ol_host_attach`. |
| **Manifest** | A schema-v2 TOML file (or directory of section files) that identifies the image and its hook sites by hash. |
| **Image guard** | The pre-launch validation step: SHA-256 and build-identity checks of the host image against the manifest. |

---

## 3. Inputs

### 3.1 Command-line interface (`openloader_launch.exe`)

```
openloader_launch.exe --image <path> [options]
```

| Argument | Required | Description |
|---|---|---|
| `--image <path>` | Yes | Absolute or relative path to the PE64 host image on disk. |
| `--manifest <path>` | No | Path to a schema-v2 manifest file or directory. Default: `manifest/` relative to the image directory. |
| `--config <path>` | No | Path to `OpenLoader.toml`. Default: `OpenLoader.toml` in the working directory. A missing file is not an error. |
| `--plugin-dir <path>` | No | Plugin directory. Default: `plugins/` relative to the working directory. |
| `--mod <name>`, `-mod <name>` | No | Mod name string, passed through to the core. |
| `-no_debug_mode`, `--no-debug-mode` | No | Boot with debug mode off and disable the debug-mode feature completely so the runtime `debug_mode` command is refused (case-insensitive whole token on ASCII letters; overrides `[core] debug_mode`; last flag wins when combined with `-debug_mode`/`--debug-mode`; mod `.DISABLE_DEBUG` and host/server policy always win). |
| `-debug_mode`, `--debug-mode` | No | Enable the debug-mode feature (overriding `[core] debug_mode = false`) and start debug mode active immediately at boot (default without CLI flags allows the feature but starts OFF at boot; case-insensitive whole token on ASCII letters; last flag wins when combined with `-no_debug_mode`/`--no-debug-mode`; mod `.DISABLE_DEBUG` and host/server policy always win). |
| `--log <path>` | No | Log file path. Default: stderr. |
| `--profile <name>` | No | Handoff profile name. Default: the only registered profile, or error if more than one is registered and none is named. |
| `--no-dialogs` | No | Sets `OPENLOADER_NO_DIALOGS=1` before the image runs. |
| `--dry-run` | No | Validate the image and manifest, report the result, and exit without mapping or launching. Exits 0 on success, non-zero on failure. |
| `--game-dir <path>` | No | Install root holding `.build.info` and `Data/`. Enables the game-data check (section 5.5) before the image is read, and becomes the working directory and `OPENLOADER_GAME_DIR` before the image runs. |
| `--data-policy <path>` | No | Owner data-build policy (TOML, section 5.5). Needs `--game-dir`. |
| `--strict-data-build` | No | Refuse a data build the policy does not list instead of warning. Needs `--game-dir`. |

The launcher MUST reject unrecognised arguments with a non-zero exit code and a usage message on stderr.

### 3.2 Host image requirements

The host image MUST be:
- A valid PE64 file (see section 4 for validation rules).
- Already decoded: the mapper performs no decryption, decompression, unpacking or de-protection.
- Locally present on disk at the path given by `--image`.

### 3.3 Handoff profile

A handoff profile is a statically linked module that implements the `ol_handoff_profile` interface (section 9). It provides:
- The DLL name to redirect in the import table (e.g. `OpenLoaderCompatCore.dll`).
- The image key string for `ol_host_attach_info.imageKey`.
- Optionally, additional DLL redirections.
- A function to populate profile-specific fields of `ol_host_attach_info` beyond the mapper's generic fields.

Multiple profiles MAY be compiled in; the `--profile` flag selects one by name.

---

## 4. PE64 Validation

Before any mapping, the mapper validates the host image file. Validation is fail-closed: any check failure aborts the entire operation with a diagnostic message and a non-zero exit code.

### 4.1 DOS header

1. Read the first 64 bytes of the file.
2. `e_magic` (bytes 0..1) MUST equal `0x5A4D` ("MZ").
3. `e_lfanew` (bytes 60..63, little-endian uint32) MUST be in the range `[0x40, file_size - 4]`. Values below `0x40` or beyond the file are rejected.

### 4.2 NT headers (PE signature + file header + optional header)

1. At file offset `e_lfanew`, read the PE signature: 4 bytes MUST equal `"PE\0\0"` (`IMAGE_NT_SIGNATURE`).
2. Immediately after the signature, read the COFF file header (20 bytes):
   - `Machine` MUST equal `0x8664` (`IMAGE_FILE_MACHINE_AMD64`).
   - `NumberOfSections` MUST be in `[1, 96]`. Zero sections is rejected; more than 96 is rejected as unreasonable.
   - `SizeOfOptionalHeader` MUST be `>= 112` (the minimum for `IMAGE_OPTIONAL_HEADER64` through `NumberOfRvaAndSizes`).
3. Read the optional header (up to `SizeOfOptionalHeader` bytes):
   - `Magic` (2 bytes) MUST equal `0x020B` (`IMAGE_OPTIONAL_HEADER_PE32_PLUS` / PE64).
   - `SectionAlignment` MUST be a power of two in `[0x1000, 0x10000]`. The standard value is `0x1000` (4 KiB).
   - `FileAlignment` MUST be a power of two in `[0x200, 0x10000]` and MUST be `<= SectionAlignment`.
   - `SizeOfImage` MUST be a multiple of `SectionAlignment` and MUST be in `[SectionAlignment, 0x80000000]` (up to 2 GiB).
   - `SizeOfHeaders` MUST be a multiple of `FileAlignment` and MUST be `<= SizeOfImage`.
   - `ImageBase` MUST be aligned to `0x10000` (64 KiB).
   - `AddressOfEntryPoint` MUST be non-zero and MUST fall within one of the image's sections (checked after section parsing).
   - `NumberOfRvaAndSizes` MUST be `>= 1` and `<= 16`.

### 4.3 Section headers

After the optional header, read `NumberOfSections` section headers (40 bytes each):

For each section:
1. `VirtualAddress` MUST be aligned to `SectionAlignment`.
2. `VirtualSize` MUST be `> 0`.
3. `VirtualAddress + max(VirtualSize, SizeOfRawData)` MUST NOT overflow and MUST NOT exceed `SizeOfImage`.
4. If `SizeOfRawData > 0`, then `PointerToRawData` MUST be aligned to `FileAlignment` and `PointerToRawData + SizeOfRawData` MUST NOT exceed the file size.
5. Sections MUST NOT overlap in virtual address space.
6. Sections MUST be sorted by ascending `VirtualAddress`.

### 4.4 Additional structural checks

1. The `AddressOfEntryPoint` from the optional header MUST fall within the virtual range of one of the parsed sections.
2. If `NumberOfRvaAndSizes >= 2` and the import directory RVA is non-zero, it MUST fall within a section's virtual range.
3. The file size MUST be `>= SizeOfHeaders`.

---

## 5. Image Guard (DC-4 Pre-Launch Validation)

Before mapping, the launcher performs image-guard validation. This is mandatory and cannot be bypassed.

### 5.1 SHA-256 computation

1. Read the entire host image file into memory (or stream it).
2. Compute the SHA-256 hash of the entire file contents.
3. Encode the hash as 64 lowercase hexadecimal characters.

### 5.2 Build identity extraction

From the parsed PE headers, extract:
- `TimeDateStamp`: the COFF file header's `TimeDateStamp` field (uint32).
- `SizeOfImage`: the optional header's `SizeOfImage` field (uint32).

### 5.3 Manifest validation

1. Load the manifest file, or every `*.toml` section file directly inside the manifest directory, in byte order of file name. A directory with no section file, or a `*.toml` name that is not a regular file, is refused.
2. Parse each section as schema-v2 TOML. An unknown top-level or `[image]` key, a `schema_version` other than 2, a missing `[image] key`, a malformed `sha256` or `[build]`, or an entry name used twice refuses the whole manifest with exit code 12. Every section that states `[image] key`, `[image] sha256` or `[build]` MUST state the same value; a disagreement also exits 12. Entry contents are verified by the core at attach.
3. The manifest's `[image] key` MUST match the handoff profile's `imageKey`.
4. If the manifest contains `[image] sha256`:
   - It MUST be exactly 64 lowercase hexadecimal characters.
   - It MUST equal the computed SHA-256 of the host image file.
   - If it does not match, the launcher MUST abort with exit code 10 and a diagnostic: `"image hash mismatch: manifest expects <expected>, got <actual>"`.
5. If the manifest contains `[build] time_date_stamp`:
   - It MUST equal the PE header's `TimeDateStamp`.
   - Mismatch aborts with exit code 11 and a diagnostic.
6. If the manifest contains `[build] size_of_image`:
   - It MUST equal the PE header's `SizeOfImage`.
   - Mismatch aborts with exit code 11 and a diagnostic.

### 5.4 Failure behaviour

Any validation failure:
- Logs the reason at ERROR level.
- Exits with a non-zero exit code (see section 12 for the exit code table).
- Never partially maps or hands off to the core. Fail-closed, no silent fallthrough.

### 5.5 Game-data check

With `--game-dir`, before the image file is read:

1. The active row of `<game-dir>/.build.info` (the first row with `Active` = 1, or the only row) MUST have a `Version` whose last dot-separated component is a decimal build number, and a 32-digit hex `Build Key`. Otherwise exit 14.
2. `Data/data`, `Data/indices` and `Data/config` MUST exist (a lower-case `data/` is accepted). Otherwise exit 14.
3. `Data/config/<key[0..2]>/<key[2..4]>/<key>` MUST exist. Otherwise exit 15: `.build.info` and `Data/` describe different builds. If that file has a `build-name` and it differs from the build number, exit 15.
4. With `--data-policy`, the data build is classified against the policy's `image_build`: `native` (equal), `compatible` or `incompatible` (listed), `untested` (not listed). `incompatible` exits 16; `untested` warns, or exits 16 with `--strict-data-build` or when the policy sets `untested = "refuse"`. A policy that fails to parse exits 16.

The launcher logs `OL-GAME-DATA status=ok|refused version data_build config_build pairing image_build [exit]`. The policy format and the `tools/datacompat` checker are described in `docs/user/guide/retail-data.md`.

---

## 6. PE64 Mapping

After validation passes, the mapper maps the image into the current process's virtual address space.

The image is mapped as a real image section: the view is `MEM_IMAGE`, backed by the file on disk, and has a loader data-table entry. The mapper never copies file bytes into private memory, and there is no `MEM_PRIVATE` fallback.

### 6.1 Opening the image file (`openImageFile`)

1. `openImageFile(utf8Path)` converts the UTF-8 path to UTF-16 and opens the file for reading with share mode `FILE_SHARE_READ` only. While the handle is open, nobody can open the file for writing or delete it.
2. The whole file is read through that handle. These bytes are what sections 4 and 5 validate and hash, and what section 6.3 compares the view against.
3. A failed open or read is exit code 1, with a diagnostic that carries the system error (for example `ERROR_SHARING_VIOLATION` when a writer already holds the file).
4. The result is a move-only `ImageFile`. A successful `mapImageFile` takes over the handle, which stays open until the image is freed; the bytes stay with the caller.

### 6.2 Loading the image section (`mapImageFile`)

1. Call `LoadLibraryExW(path, NULL, DONT_RESOLVE_DLL_REFERENCES)`. The system loader creates the `SEC_IMAGE` view, lays out headers, sections and zero-filled tails, and adds an `LDR_DATA_TABLE_ENTRY`. It does not resolve imports, call the entry point or run the image's TLS callbacks, so sections 6.5, 6.6 and 6.8 remain the mapper's work.
2. If the call fails, abort with exit code 20 and the system error (or exit code 22 when `ERROR_INVALID_ADDRESS` occurs on an image with no relocation directory).
3. `VirtualQuery(actualBase)` MUST report `Type == MEM_IMAGE` and `AllocationBase == actualBase`. Otherwise abort with exit code 27.
4. The loader chooses `actualBase`. It is normally the preferred `ImageBase` but need not be (section 6.4).

### 6.3 View verification and section protections

**Verification.** Before writing to the view, the mapper proves that it holds the hashed file.

1. Let `kernelDelta` be the `ImageBase` in the view's header minus the `ImageBase` in the file. It is non-zero when the kernel has already relocated the image's pages (address space layout randomisation) and rewritten the header field.
2. Build the expected image from the file bytes: the headers, then `min(SizeOfRawData, VirtualSize)` bytes of each section at its RVA, the rest zero.
3. If `kernelDelta` is non-zero, apply the base relocations to the expected image with `kernelDelta` and set its header `ImageBase` to the view's value.
4. Compare the headers, each section's file-backed range and each zero-filled tail byte for byte.
5. The one exemption is the 8-byte `/GS` stack guard slot referenced by the Load Config directory: the loader initializes its value on load.
6. Any other difference aborts with exit code 27 and a diagnostic naming the first differing RVA.

**Protections.** The view's pages are copy-on-write. The mapper changes them only with `VirtualProtect`, and they stay `MEM_IMAGE` after a write.

1. For the fixups of sections 6.4–6.8, set each section (and the header page, if it is rewritten) to `PAGE_WRITECOPY`.
2. Afterwards, apply each section's final protection from its `Characteristics`:
   - `IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE` → `PAGE_EXECUTE_WRITECOPY`
   - `IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ` → `PAGE_EXECUTE_READ`
   - `IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_WRITE` → `PAGE_EXECUTE_WRITECOPY`
   - `IMAGE_SCN_MEM_EXECUTE` → `PAGE_EXECUTE`
   - `IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE` → `PAGE_WRITECOPY`
   - `IMAGE_SCN_MEM_READ` → `PAGE_READONLY`
   - `IMAGE_SCN_MEM_WRITE` → `PAGE_WRITECOPY`
   - No memory flags → `PAGE_NOACCESS`
   - `IMAGE_SCN_MEM_NOT_CACHED` is ignored: no `PAGE_NOCACHE`, matching the native loader.
3. Restore the header page to `PAGE_READONLY` and call `FlushInstructionCache`.
4. If `VirtualProtect` fails, abort with exit code 21.

### 6.4 Base relocation processing

Let `appliedDelta` be `actualBase` minus the `ImageBase` in the view's header (as a signed 64-bit value). The loader need not relocate an executable image that it loads away from its preferred base. If `appliedDelta` is non-zero, the mapper relocates it:

1. Locate the base relocation directory: data directory entry index 5 (`IMAGE_DIRECTORY_ENTRY_BASERELOC`).
2. If the directory RVA is zero or the directory size is zero, abort with exit code 22 ("image requires relocation but has no relocation directory").
3. Use `delta = appliedDelta`, and after the last fixup set the header `ImageBase` to `actualBase`.
4. Walk the relocation blocks. Each block starts with:
   - `VirtualAddress` (uint32): the page RVA.
   - `SizeOfBlock` (uint32): total size of this block including the header (minimum 8).
5. The number of entries in a block is `(SizeOfBlock - 8) / 2`.
6. For each entry (uint16):
   - `type = entry >> 12` (high 4 bits).
   - `offset = entry & 0x0FFF` (low 12 bits).
   - `fixupAddress = actualBase + block.VirtualAddress + offset`.
7. Apply the fixup by type:
   - `IMAGE_REL_BASED_ABSOLUTE` (0): No-op; padding entry.
   - `IMAGE_REL_BASED_HIGH` (1): Add `HIWORD(delta)` to the 16-bit value at `fixupAddress`.
   - `IMAGE_REL_BASED_LOW` (2): Add `LOWORD(delta)` to the 16-bit value at `fixupAddress`.
   - `IMAGE_REL_BASED_HIGHLOW` (3): Add the low 32 bits of `delta` to the 32-bit value at `fixupAddress`.
   - `IMAGE_REL_BASED_DIR64` (10): Add `delta` to the 64-bit value at `fixupAddress`.
   - Any other type: log a warning and skip (do not abort; unknown relocation types are non-fatal for forward compatibility).
8. If the relocation directory is malformed (block size < 8, or extends past the directory bounds), abort with exit code 22.

### 6.5 Import table resolution

1. Locate the import directory: data directory entry index 1 (`IMAGE_DIRECTORY_ENTRY_IMPORT`).
2. If the directory RVA is zero, skip import processing (the image has no imports).
3. Walk the array of `IMAGE_IMPORT_DESCRIPTOR` structures (terminated by an all-zero entry):
   - `dllName = actualBase + descriptor.Name` (a NUL-terminated ASCII string).
   - Determine the DLL to load:
     - **If `dllName` matches a redirect name from the handoff profile** (case-insensitive comparison): load the redirect target DLL instead (e.g. if the profile says `OpenLoaderCompatCore.dll` redirects to `OpenLoaderCompatCore.dll` in the launcher's directory, use that path). The redirect table is profile-defined (section 9).
     - **Otherwise:** call `LoadLibraryA(dllName)` to load the standard system DLL.
   - If the DLL cannot be loaded, abort with exit code 23 ("failed to load dependency: <dllName>").
4. For each import descriptor, walk the Import Lookup Table (ILT) and the Import Address Table (IAT) in parallel:
   - The ILT is at `actualBase + descriptor.OriginalFirstThunk` (or `descriptor.Characteristics`).
   - The IAT is at `actualBase + descriptor.FirstThunk`.
   - Each entry is a 64-bit value (PE64):
     - If bit 63 is set: **ordinal import**. The ordinal is the low 16 bits. Resolve via `GetProcAddress(hModule, MAKEINTRESOURCE(ordinal))`.
     - If bit 63 is clear: **name import**. The value is an RVA to an `IMAGE_IMPORT_BY_NAME` structure: a 2-byte `Hint` followed by a NUL-terminated ASCII name. Resolve via `GetProcAddress(hModule, name)`.
   - Write the resolved function address into the corresponding IAT slot.
   - If `GetProcAddress` returns NULL, abort with exit code 24 ("unresolved import: <dllName>::<name|ordinal>").
5. The IAT pages MUST be writable during import resolution; restore their original protection afterwards.

### 6.6 Delay-load import resolution

1. Locate the delay-load directory: data directory entry index 13 (`IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT`).
2. If the directory RVA is zero or its size is zero, skip delay-load processing.
3. Walk the array of `IMAGE_DELAYLOAD_DESCRIPTOR` structures (terminated by an all-zero entry):
   - `Attributes.AllAttributes`: if bit 0 is set, the descriptor uses RVAs (modern format); otherwise it uses virtual addresses (legacy format, also supported).
   - `DllNameRVA`: RVA (or VA) of the DLL name string.
   - `ModuleHandleRVA`: RVA (or VA) of the module handle storage slot.
   - `ImportAddressTableRVA`: the delay-load IAT.
   - `ImportNameTableRVA`: the delay-load INT (names/ordinals).
4. For each delay-load descriptor:
   - Load the DLL (applying import redirections from the handoff profile as in 6.5).
   - Resolve each import (name or ordinal) exactly as in 6.5 step 4.
   - Write the resolved address into the delay-load IAT slot.
   - Store the loaded module handle into the `ModuleHandleRVA` slot.
5. If a delay-load DLL or import cannot be resolved:
   - Log a warning but do NOT abort. Delay-load failures are deferred: the image may never call the unresolved import.
   - Leave the IAT slot with its original (unresolved) value. If the image calls it, it will fault at that point.

### 6.7 Exception directory registration

1. Locate the exception directory: data directory entry index 3 (`IMAGE_DIRECTORY_ENTRY_EXCEPTION`).
2. If the directory RVA is zero or its size is zero, skip.
3. The directory contains an array of `RUNTIME_FUNCTION` structures (12 bytes each: `BeginAddress`, `EndAddress`, `UnwindInfoAddress`, all as uint32 RVAs).
4. Compute the number of entries: `directory.Size / sizeof(RUNTIME_FUNCTION)`.
5. Call `RtlAddFunctionTable(functionTable, entryCount, actualBase)` where `functionTable` points to the `RUNTIME_FUNCTION` array in the mapped image.
6. If `RtlAddFunctionTable` returns FALSE, abort with exit code 21. An image without its unwind data is not launched.
7. At teardown, call `RtlDeleteFunctionTable` to unregister.

### 6.8 TLS directory handling

1. Locate the TLS directory: data directory entry index 9 (`IMAGE_DIRECTORY_ENTRY_TLS`).
2. If the directory RVA is zero or its size is zero, skip.
3. TLS handling runs after base relocation (section 6.4). The linker emits a DIR64 fixup for every VA field of the TLS directory and for every callback pointer, so once relocations are applied these VAs are already relative to `actualBase`. Each VA is converted to an RVA by subtracting `actualBase`; the relocation delta is never added a second time. A directory, template, index slot or callback array that falls outside `SizeOfImage`, or a callback array with no null terminator inside the image, aborts with exit code 25.
4. The TLS directory (PE64) has the following layout:
   - `StartAddressOfRawData` (uint64): VA of the start of TLS template data.
   - `EndAddressOfRawData` (uint64): VA of the end of TLS template data.
   - `AddressOfIndex` (uint64): VA of the TLS index slot (uint32).
   - `AddressOfCallBacks` (uint64): VA of the array of TLS callback function pointers (null-terminated).
   - `SizeOfZeroFill` (uint32).
   - `Characteristics` (uint32).
5. **Static TLS host:** game images are built by MSVC and reach their TLS through the static TLS array, `gs:[0x58][_tls_index]`, so a `TlsAlloc` slot is never visible to them. The mapper instead lends the image the static TLS block of `ol_tls_host.dll`, a no-CRT DLL shipped next to the launcher whose own TLS template is a 64 KiB, 16-byte-aligned reservation and whose TLS directory has no callbacks.
   - Load `ol_tls_host.dll` from the launcher's directory and pin it (`GET_MODULE_HANDLE_EX_FLAG_PIN`); it is never unloaded. Its exports `ol_tls_host_query` and `ol_tls_host_bind` follow `ol_mapper/tls_host_abi.h`.
   - Refuse the image with exit code 26 when `EndAddressOfRawData - StartAddressOfRawData + SizeOfZeroFill` exceeds the host capacity, when the alignment in `Characteristics` (`IMAGE_SCN_ALIGN_*` bits) exceeds 16 bytes, when the host cannot be loaded, or when it already serves another mapped image. An alignment code above 14 is malformed and fails with exit code 25.
   - Overwrite the host's TLS template with the image template followed by zeros up to the host capacity. The loader copies that template into every thread created afterwards.
   - Copy the new template into the mapping thread's block, `TEB->ThreadLocalStoragePointer[hostIndex]`. Then, for every other thread of the process: open it for suspend/resume and limited query, suspend it, confirm it is still running (`STILL_ACTIVE`), read its TEB and copy the template into its block under SEH, then resume it and close the handle. A thread without a block yet receives it from the rewritten template. A fault while copying refuses the image with exit code 26.
   - Write the host's TLS index into the `AddressOfIndex` slot.
   All of this happens before any image code runs.
   The mapper's own path to `ol_tls_host.dll` comes from `GetModuleHandleExW(FROM_ADDRESS | UNCHANGED_REFCOUNT)` on one of its own functions, then `GetModuleFileNameW` of that module, never from `GetModuleFileNameW(NULL)`, so it does not depend on process image identity (section 6.9).
6. **Protection:** apply the final section protections (section 6.3) and call `FlushInstructionCache` before any image code runs, so TLS callbacks execute from their executable pages.
7. **TLS callback invocation:**
   - Take the loader lock (`LdrLockLoaderLock`, resolved from ntdll at run time) and hold it while binding and running the process-attach callbacks. Bind the image to the host with its base and its null-terminated callback array. The host then forwards `DLL_THREAD_ATTACH` (2) and `DLL_THREAD_DETACH` (3) for every thread to each image callback, in array order, each call guarded by SEH (`__C_specific_handler` from ntdll, since the host has no CRT). Thread notifications also run under the loader lock, so none reaches the image before its process attach has finished.
   - Each callback has the signature: `void NTAPI callback(PVOID DllHandle, DWORD Reason, PVOID Reserved)`.
   - Call each callback with `DllHandle = actualBase`, `Reason = DLL_PROCESS_ATTACH` (1), `Reserved = NULL`, in array order.
   - A callback that raises an exception during `DLL_PROCESS_ATTACH` is caught (via SEH `__try`/`__except`) and logged as a warning; the mapper continues to the next callback. A failing TLS callback does NOT abort the launch.
8. At teardown, under the loader lock, unbind the image from the host and then call each TLS callback with `Reason = DLL_PROCESS_DETACH` (0) in reverse order, so no thread notification follows process detach. The host's TLS index is not freed and no TLS storage is released: the loader owns every thread's block.

### 6.9 Process image identity

Code in the process expects `GetModuleHandleW(NULL)` to return the base of the program that is running. The launcher makes it return the mapped image's base (`exeBase`).

**API** (`ol_mapper/process_identity.h`):

- `alignProcessIdentity(mapped)`: requires a `MEM_IMAGE` view with a loader module record and is idempotent. Under `LdrLockLoaderLock` it replaces `PEB->ImageBaseAddress` with `exeBase` and remembers the previous value. It then checks that `GetModuleHandleW(NULL) == exeBase`; if not, it puts the previous value back and fails with exit code 28.
- `restoreProcessIdentity(mapped)`: compare-and-swaps the previous value back. If the field no longer holds `exeBase`, it logs an error and leaves it.
- `snapshotProcessIdentity(exeBase)`: reports what documented APIs return, for log lines.

No loader data-table entry is written. The entry that `LoadLibraryExW` created (section 6.2) is what lets module APIs that start from `PEB->ImageBaseAddress` find the image. `ProcessParameters` (image path and command line) is unchanged, so the DLL search path is unaffected.

**Ordering.** The launcher aligns right after mapping and before loading the core, so plugins see the aligned identity during attach. On failure it frees the image and exits with code 28. `freeMappedImage` restores before unmapping (section 8.3). The parity worker maps images but does not align identity.

**Behaviour while aligned:**

| Call or event | Windows | Wine / Proton |
|---|---|---|
| `GetModuleHandleW(NULL)` | `exeBase` | `exeBase` |
| `GetModuleHandleExW(0, NULL)` | `exeBase` (does not increment refcount) | `exeBase` (increments refcount) |
| `GetModuleHandleExW(UNCHANGED_REFCOUNT, NULL)` | `exeBase` | `exeBase` |
| `GetModuleFileNameW(NULL)` | non-empty valid path: the launcher's file | non-empty valid path: the mapped image's file |
| `GetModuleFileNameW(exeBase)` | the image's file | the image's file |
| Creating and exiting threads | safe | safe |

`GetModuleFileNameW(NULL)` is therefore platform-defined. Threads may be created before or during alignment and may exit during it or after restore.

**Launcher invariant.** A thread that exits while the identity is aligned may skip the launcher executable's `thread_local` destructors (observed under Wine and Proton). Every `thread_local` in the launcher executable, including code linked statically into it, MUST therefore have a trivial destructor. DLLs are not affected.

**Plugin-author contract.** Use `ctx->exeBase` for the game base. Do not rely on `GetModuleFileNameW(NULL)` pointing to a specific directory across platforms.

---

## 7. Core Handoff via `ol_host_attach` (host-attach interface v1)

After the image is mapped and all fixups are applied, the mapper hands off to the OpenLoader core.

### 7.1 Load the core

1. Determine the core DLL path: `OpenLoaderCore.dll` in the launcher's directory, or as specified by the handoff profile.
2. Call `LoadLibraryW(coreDllPath)`.
3. If it fails, abort with exit code 30 ("failed to load OpenLoaderCore.dll").
4. Resolve the three exports via `GetProcAddress`:
   - `ol_host_get_interface_version`
   - `ol_host_attach`
   - `ol_host_detach`
5. If any export is missing, abort with exit code 31.

### 7.2 Populate `ol_host_attach_info`

```c
ol_host_attach_info info = {0};
info.structSize      = sizeof(ol_host_attach_info);  // >= OL_HOST_ATTACH_INFO_V1_SIZE (64)
info.interfaceVersion = min(OL_HOST_ATTACH_INTERFACE_VERSION, ol_host_get_interface_version());
info.moduleBase      = actualBase;                    // mapped image base address
info.moduleSize      = SizeOfImage;                   // from the PE optional header
info.imageKey        = profile->imageKey();           // from the handoff profile
info.manifestPath    = manifestPath;                  // from --manifest or default
info.configPath      = configPath;                    // from --config or default; NULL if none
info.pluginDir       = pluginDir;                     // from --plugin-dir or default; NULL if none
info.imageHash       = computedSHA256;                // the 64-char hex string from section 5.1
```

All string fields are NUL-terminated UTF-8. Paths use the OS path separator but the core accepts both `/` and `\` on Windows.

The handoff profile MAY override or supplement these fields via its `populateAttachInfo` callback (section 9).

### 7.3 Populate `ol_host_services`

```c
ol_host_services services = {0};
services.structSize = sizeof(ol_host_services);  // >= OL_HOST_SERVICES_V1_SIZE (40)
services.reserved   = 0;
services.userData    = launcherContext;
services.logSink    = mapper_log_sink;           // routes core logs to the mapper's log
services.postToGameThread = NULL;                // the launcher has no game-thread pump
services.vfsRead    = NULL;                      // plain files only
```

The launcher provides a `logSink` that formats log lines to stderr or the `--log` file. `postToGameThread` and `vfsRead` are NULL (unavailable); the core handles these gracefully per the host-attach contract.

### 7.4 Attach

1. Prepare `ol_core_callbacks`:
   ```c
   ol_core_callbacks callbacks = {0};
   callbacks.structSize = sizeof(ol_core_callbacks);  // >= OL_CORE_CALLBACKS_V1_SIZE (48)
   ```
2. Call `ol_host_attach(&info, &services, &callbacks)`.
3. Check the return value:
   - `OL_OK` (0): attach succeeded. Continue to entry-point transfer.
   - Any error (`OL_ERR_INVALID_ARG`, `OL_ERR_BAD_STRUCT_SIZE`, `OL_ERR_UNSUPPORTED_VERSION`, `OL_ERR_ALREADY_ATTACHED`, `OL_ERR_INTERNAL`): log the error code, call `FreeLibrary` on the core, and abort with exit code 32.

### 7.5 Quiescence contract

No thread may execute code inside the mapped image while `ol_host_attach` runs. The mapper ensures this trivially: the image's entry point has not been called yet, and no thread has been started in the image.

---

## 8. Entry-Point Transfer

After `ol_host_attach` returns `OL_OK`:

### 8.1 Compute the entry address

```c
void* entryPoint = actualBase + AddressOfEntryPoint;
```

Where `AddressOfEntryPoint` is from the PE optional header.

### 8.2 Transfer control

Cast the entry address to the standard PE entry-point signature and call it:

```c
typedef int (__stdcall *PeEntryPoint)(void);
int result = ((PeEntryPoint)entryPoint)();
```

For an EXE image, this is typically `mainCRTStartup` or `WinMainCRTStartup`, which initialises the C runtime and calls `main`/`WinMain`.

### 8.3 Post-execution teardown

After the entry point returns (or the process is otherwise terminating):

1. Call `callbacks.onShutdown()` if it is non-NULL (and has not already been called).
2. Call `ol_host_detach()`. This restores all hooks and page protections inside the mapped image.
3. Call `freeMappedImage`, which runs in this order:
   1. Unbind the image from the static TLS host and invoke TLS callbacks with `DLL_PROCESS_DETACH` in reverse order (section 6.8), while their unwind data is still registered and the identity is still aligned.
   2. `restoreProcessIdentity` (section 6.9), so the PEB never points at an unloaded image.
   3. `RtlDeleteFunctionTable` for the exception directory (section 6.7).
   4. `FreeLibrary` on the mapped image.
   5. `CloseHandle` on the image file (section 6.1).
4. Call `FreeLibrary` on the core DLL.
5. Exit with the entry point's return value, or the appropriate error code.

When the image ends the process itself through `ExitProcess`, nothing is freed: the view and the aligned identity remain until the process ends.

---

## 9. Handoff Profile Interface

The handoff profile is a statically linked module that implements the following interface. The mapper calls it, never the reverse.

### 9.1 Interface definition

```c
typedef struct ol_handoff_profile {
    // Profile name, for --profile selection. 1..64 of [A-Za-z0-9_.-].
    const char* name;

    // The image key for ol_host_attach_info.imageKey.
    const char* imageKey;

    // Import redirect table: an array of {originalDll, redirectDll} pairs,
    // terminated by {NULL, NULL}. Case-insensitive DLL name matching.
    // The mapper replaces imports of `originalDll` with `redirectDll`.
    const ol_import_redirect* importRedirects;

    // Optional callback to modify ol_host_attach_info after the mapper
    // fills the generic fields. May set additional fields introduced in
    // future interface versions. Returns 0 on success, non-zero on error.
    int (*populateAttachInfo)(ol_host_attach_info* info, void* profileContext);

    // Optional callback for profile-specific teardown.
    void (*teardown)(void* profileContext);

    // Profile-private context, passed to callbacks.
    void* context;
} ol_handoff_profile;

typedef struct ol_import_redirect {
    const char* originalDll;   // DLL name as it appears in the import table
    const char* redirectDll;   // DLL to load instead (path or just name)
} ol_import_redirect;
```

### 9.2 Registration

Profiles register at static-init time via a macro:

```c
OL_REGISTER_HANDOFF_PROFILE(profile_instance)
```

This places a pointer to the `ol_handoff_profile` in a linker section that the mapper collects at startup.

### 9.3 Profile selection

- If exactly one profile is registered, it is selected by default.
- If multiple profiles are registered and `--profile` is not given, the launcher aborts with exit code 2 ("multiple profiles registered; use --profile to select one").
- If `--profile` names a profile that is not registered, the launcher aborts with exit code 2.

---

## 10. Logging

### 10.1 Log levels

The mapper uses the same log levels as the OpenLoader core:

| Level | Name | Use |
|---|---|---|
| 0 | TRACE | Detailed diagnostic (PE header fields, section details) |
| 1 | DEBUG | Mapping steps, relocation counts, import resolution |
| 2 | INFO | Startup, image path, manifest validation result, attach result, entry transfer |
| 3 | WARN | Non-fatal issues (missing delay-load DLL, unknown relocation type, TLS callback exception) |
| 4 | ERROR | Fatal failures (validation, mapping, attach) |

### 10.2 Log sink for the core

The mapper provides a `logSink` host service (section 7.3) that formats each core log line as:

```
[<timestamp>] [<level>] [<subsystem>] <message>
```

and writes it to stderr or the `--log` file.

### 10.3 Mapper's own logging

The mapper logs its own operations in the same format, with subsystem `OL-MAPPER`.

---

## 11. Error Handling

### 11.1 Principles

- **Fail-closed:** every error path aborts with a non-zero exit code. No partial state is left; no silent fallthrough.
- **Diagnostic messages:** every error logs a human-readable message at ERROR level before exiting.
- **No crash loops:** the mapper catches structured exceptions during TLS callback invocation (section 6.8) and during the core attach call. Any other unhandled exception terminates the process with exit code 99.

### 11.2 SEH top-level handler

The mapper installs a vectored exception handler as a last resort. If an unhandled exception occurs after mapping but before entry-point transfer, the handler:
1. Logs the exception code and address at ERROR.
2. Calls `ol_host_detach()` if the core is attached.
3. Frees the mapped image.
4. Exits with code 99.

---

## 12. Exit Codes

| Code | Meaning |
|---|---|
| 0 | Success (the entry point returned 0, or `--dry-run` passed) |
| 1 | General usage error (missing `--image`, unknown argument) |
| 2 | Profile selection error |
| 10 | Image hash mismatch (SHA-256) |
| 11 | Build identity mismatch (TimeDateStamp or SizeOfImage) |
| 12 | Manifest parse error or missing manifest |
| 13 | Image key mismatch (manifest key vs profile key) |
| 14 | Game data unusable: `--game-dir` has no usable `.build.info` or CASC `Data/` |
| 15 | `.build.info` and `Data/` describe different builds |
| 16 | Data build refused by the data policy, or the policy failed to parse |
| 20 | The image could not be loaded as an image section (section 6.2) |
| 21 | Page protection or exception-table registration failed |
| 22 | Base relocation error (missing directory or malformed) |
| 23 | Import DLL load failed |
| 24 | Unresolved import |
| 25 | PE validation failed (any check in section 4) |
| 26 | Static TLS host refused the image's TLS (section 6.8) |
| 27 | The view is not `MEM_IMAGE` or differs from the hashed file (sections 6.2, 6.3) |
| 28 | Process image identity alignment failed (section 6.9) |
| 30 | Failed to load OpenLoaderCore.dll |
| 31 | Missing export in OpenLoaderCore.dll |
| 32 | ol_host_attach failed |
| 99 | Unhandled exception |
| Other | The mapped image's own exit code (passed through) |

---

## 13. Test Vectors

All tests use `ol_fakegame.exe` or synthetic PE64 test fixtures. No real game image is ever used in an open test.

### TV-01: Minimal valid PE64 mapping

**Input:** A synthetic PE64 with one `.text` section containing a `ret` instruction, no imports, no relocations.
**Steps:** Map and transfer to entry.
**Expected:** Entry point executes, returns 0. Exit code 0.

### TV-02: Base relocation (DIR64)

**Input:** A synthetic PE64 with the standard default `ImageBase` and a `.reloc` section containing one `IMAGE_REL_BASED_DIR64` entry pointing to a 64-bit absolute address in `.text`.
**Steps:** Map at a different base (force by pre-reserving the preferred base). The relocation adjusts the pointer.
**Expected:** The relocated pointer equals `actualBase + originalRVA`. Entry point executes correctly. Exit code 0.

### TV-03: Base relocation (HIGHLOW)

**Input:** A synthetic PE64 with a `.reloc` section containing one `IMAGE_REL_BASED_HIGHLOW` entry.
**Steps:** As TV-02, but with a 32-bit fixup target.
**Expected:** The 32-bit value is adjusted by the low 32 bits of delta. Exit code 0.

### TV-04: Base relocation (ABSOLUTE / no-op)

**Input:** A synthetic PE64 with a `.reloc` block containing `IMAGE_REL_BASED_ABSOLUTE` entries (padding).
**Steps:** Map at a different base.
**Expected:** No fixup applied for type 0. No abort. Exit code 0.

### TV-05: Import resolution (standard Win32 DLL)

**Input:** A synthetic PE64 that imports `kernel32.dll!GetCurrentProcessId` by name.
**Steps:** Map and resolve imports.
**Expected:** The IAT slot is filled with the address of `GetCurrentProcessId`. Calling it from the entry point returns a valid PID. Exit code 0.

### TV-06: Import resolution (ordinal import)

**Input:** A synthetic PE64 that imports a function from `kernel32.dll` by ordinal.
**Steps:** Map and resolve imports.
**Expected:** The IAT slot is correctly resolved. Exit code 0.

### TV-07: Import redirect (handoff profile)

**Input:** A synthetic PE64 that imports `TestRedirect.dll!TestFunc`. A test handoff profile redirects `TestRedirect.dll` to a mock DLL.
**Steps:** Map with the test profile active.
**Expected:** The import resolves to the mock DLL's `TestFunc`, not to a system `TestRedirect.dll`. Exit code 0.

### TV-08: Exception directory registration

**Input:** A synthetic PE64 with a `.pdata` section containing valid `RUNTIME_FUNCTION` entries covering a function that raises and catches a C++ exception via SEH.
**Steps:** Map, register exception table, transfer to entry.
**Expected:** The exception is caught and handled. `RtlLookupFunctionEntry` returns a valid entry for addresses inside the mapped image. Exit code 0.

### TV-09: TLS callback invocation

**Input:** A synthetic PE64 with a `.tls` directory pointing to two TLS callbacks in its executable section. Each callback counts its reason.
**Steps:** Map, then create and join a thread, then free the image and create and join another thread.
**Expected:** Both callbacks see `DLL_PROCESS_ATTACH` during mapping, from a page that is `PAGE_EXECUTE_READ`. The first thread reaches both callbacks with `DLL_THREAD_ATTACH` and `DLL_THREAD_DETACH`; the thread after teardown reaches neither.

### TV-10: TLS callback exception resilience

**Input:** A synthetic PE64 with a TLS callback that raises `STATUS_ACCESS_VIOLATION` on `DLL_PROCESS_ATTACH`, followed by a counting callback.
**Steps:** Map and invoke TLS callbacks.
**Expected:** The exception is caught and the warning is logged. The mapper continues and the second callback runs. Mapping succeeds.

### TV-11: Corrupted PE rejection (bad magic)

**Input:** A file whose first two bytes are not "MZ".
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25. Diagnostic mentions "invalid DOS signature".

### TV-12: Corrupted PE rejection (bad machine type)

**Input:** A PE file with `Machine = 0x014C` (i386, not AMD64).
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25. Diagnostic mentions "unsupported machine type".

### TV-13: Corrupted PE rejection (bad optional header magic)

**Input:** A PE file with optional header `Magic = 0x010B` (PE32, not PE32+).
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25. Diagnostic mentions "not a PE64 image".

### TV-14: Corrupted PE rejection (zero sections)

**Input:** A PE file with `NumberOfSections = 0`.
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25.

### TV-15: Corrupted PE rejection (overlapping sections)

**Input:** A PE file where two sections overlap in virtual address space.
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25. Diagnostic mentions "overlapping sections".

### TV-16: Corrupted PE rejection (entry point outside sections)

**Input:** A PE file with `AddressOfEntryPoint` pointing outside any section.
**Steps:** Attempt to validate.
**Expected:** Validation fails. Exit code 25.

### TV-17: Manifest SHA-256 mismatch rejection

**Input:** A valid synthetic PE64 and a manifest whose `[image] sha256` is a different hash.
**Steps:** Attempt image-guard validation.
**Expected:** Validation fails. Exit code 10. Diagnostic includes both expected and actual hashes.

### TV-18: Manifest build identity mismatch

**Input:** A valid synthetic PE64 and a manifest whose `[build] time_date_stamp` does not match the PE header.
**Steps:** Attempt image-guard validation.
**Expected:** Validation fails. Exit code 11.

### TV-19: Manifest image key mismatch

**Input:** A valid synthetic PE64, a valid manifest, but the manifest's `[image] key` differs from the handoff profile's `imageKey`.
**Steps:** Attempt image-guard validation.
**Expected:** Validation fails. Exit code 13.

### TV-20: Missing relocation directory on rebase

**Input:** A PE64 with no `.reloc` directory and an `ImageBase` that is pre-occupied.
**Steps:** Attempt to map (preferred base unavailable).
**Expected:** Mapping fails. Exit code 22. Diagnostic mentions "no relocation directory".

### TV-21: Delay-load import resolution

**Input:** A synthetic PE64 with a delay-load import for a mock DLL.
**Steps:** Map and process delay-load imports.
**Expected:** The delay-load IAT is filled. The function is callable. Exit code 0.

### TV-22: Delay-load import failure (graceful)

**Input:** A synthetic PE64 with a delay-load import for a non-existent DLL.
**Steps:** Map and process delay-load imports.
**Expected:** A warning is logged. The mapper does NOT abort. If the entry point does not call the unresolved import, exit code 0.

### TV-23: Multiple sections with varied protections

**Input:** A synthetic PE64 with `.text` (execute+read), `.rdata` (read-only), `.data` (read+write), and `.rsrc` (read-only).
**Steps:** Map and verify each section's final protection.
**Expected:** Each section has the correct page protection. The `.text` section is executable. Writing to `.rdata` faults. Exit code 0.

### TV-24: dry-run mode

**Input:** A valid synthetic PE64 with a matching manifest.
**Steps:** Run with `--dry-run`.
**Expected:** Validation passes. The image is NOT mapped. Exit code 0.

### TV-25: dry-run with invalid image

**Input:** A corrupted PE file and `--dry-run`.
**Steps:** Run with `--dry-run`.
**Expected:** Validation fails. Exit code 25.

### TV-26: ol_host_attach failure

**Input:** A valid synthetic PE64, but `OpenLoaderCore.dll` is replaced with a stub that returns `OL_ERR_INTERNAL` from `ol_host_attach`.
**Steps:** Map, attempt attach.
**Expected:** Attach fails. Exit code 32. The mapped image is freed. No entry-point transfer.

### TV-27: Image with no imports

**Input:** A synthetic PE64 with no import directory.
**Steps:** Map and transfer to entry.
**Expected:** Import processing is skipped. The entry point runs (it must not call any external function). Exit code 0.

### TV-28: Large SizeOfImage boundary

**Input:** A synthetic PE64 with `SizeOfImage` at the upper bound (e.g. `0x10000000` = 256 MiB, within the 2 GiB limit).
**Steps:** Validate and map.
**Expected:** Validation passes. Mapping succeeds if memory is available. Exit code 0.

### TV-29: TLS directory at a non-preferred base

**Input:** A synthetic PE64 with a TLS directory, a TLS template, an index slot, a one-entry callback array, and DIR64 relocations covering every TLS directory VA and the callback entry.
**Steps:** Map at a base other than `ImageBase`, apply base relocations, resolve the TLS layout, write an index through it and invoke the callback.
**Expected:** The resolved index, template and callback RVAs match the fixture; the index is readable through the relocated `AddressOfIndex`; the callback runs once with `DllHandle = actualBase` and `Reason = DLL_PROCESS_ATTACH`. The delta is applied exactly once.

### TV-30: TLS directory at the preferred base

**Input:** The TV-29 image without relocation.
**Steps:** Resolve the TLS layout with `actualBase = ImageBase`.
**Expected:** The same RVAs as TV-29; the callback address is the unrelocated VA.

### TV-31: TLS index slot outside the image

**Input:** The TV-29 image with `AddressOfIndex` beyond `SizeOfImage`.
**Steps:** Resolve the TLS layout.
**Expected:** Resolution fails with a diagnostic naming the index slot (exit code 25 from the mapper).

### TV-32: Image without a TLS directory

**Input:** A minimal synthetic PE64 with no TLS directory.
**Steps:** Resolve the TLS layout.
**Expected:** Resolution succeeds and reports no TLS directory.

### TV-33: Static TLS on pre-existing and new threads

**Input:** A synthetic PE64 whose TLS template is 0x40 non-zero bytes with 0x30 bytes of zero fill and 16-byte alignment.
**Steps:** Start a thread that waits, map the image, then read the block behind the image's index slot on the mapping thread, on the waiting thread, and on a thread created after mapping.
**Expected:** All three blocks are distinct (the waiting thread stays alive until the third has been read), 16-byte aligned, start with the template bytes and continue with zeros.

### TV-34: Static TLS refusals

**Input:** A synthetic PE64 whose template plus zero fill exceeds 64 KiB, and one whose TLS alignment is 32 bytes.
**Steps:** Map each.
**Expected:** Both fail with exit code 26 and a diagnostic naming the capacity or the alignment. Mapping a second TLS image while the first is still bound fails with exit code 26, and so does a copy of the test executable started from a directory without `ol_tls_host.dll`.

### TV-35: TLS alignment and capacity check

**Input:** The TV-29 image with TLS `Characteristics` set to 32-byte alignment, then to the malformed alignment code 15.
**Steps:** Resolve the TLS layout and check it against a static TLS capacity and alignment.
**Expected:** Alignment 32 and the callback array RVA are reported; the check fails on alignment above the limit and on a capacity one byte short, and passes otherwise. Code 15 fails resolution.

### Image view vectors

Each maps a synthetic fixture written to a temporary file.

| ID | Case | Expected |
|---|---|---|
| `iv01_sec_image_type` | Minimal fixture | `Type == MEM_IMAGE`, `AllocationBase == base`, base is the preferred base, entry returns 0 |
| `iv02_section_protections` | Multi-section fixture | `.text` is `PAGE_EXECUTE_READ`, `.rdata` and the headers `PAGE_READONLY`, `.data` `PAGE_WRITECOPY` or `PAGE_READWRITE` |
| `iv03_relocated_dynamic_base` | Dynamic-base fixture with a DIR64 fixup, preferred base blocked | Maps elsewhere; the slot moves by `base - ImageBase`; the header `ImageBase` equals the base |
| `iv04_verify_rejects_mismatch` | The in-memory file bytes are altered before mapping | Exit code 27 |
| `iv05_writer_excluded` | Open for writing while the `ImageFile` is held | `ERROR_SHARING_VIOLATION` |
| `iv06_patch_stays_image` | Patch a `.rdata` slot and a `.text` byte after `VirtualProtect` | The pages stay `MEM_IMAGE` |
| `iv07_free_unmaps` | Free the image | The range is `MEM_FREE` and the file can be deleted |
| `iv08_seh_through_view` | Fixture code with unwind data faults inside `__try` | The exception is caught |

### Process identity vectors

| ID | Case | Expected |
|---|---|---|
| `id01_align_restore` | Align, then free | `GetModuleHandleW(NULL)` is the image base while aligned and the original value afterwards |
| `id02_requires_image` | Align a `MappedImage` that points at private memory, then at an image-section view with no loader record | Exit code 28; the PEB is unchanged |
| `id03_launcher_paths_stable` | Self-path lookups by address while aligned | The static TLS host path and the module of the caller's own code are unchanged |
| `id04_characterize_gmfn_null` | `GetModuleFileNameW(NULL)` and `GetModuleHandleExW(0, NULL)` while aligned | Results are printed; no crash, and any returned path is non-empty and valid |

---

## 14. Security Considerations

### 14.1 No embedded image bytes

The mapper, launcher, handoff profile and all test fixtures contain zero bytes from any real game image. Test fixtures are fully synthetic.

### 14.2 No authentication, licence or DRM logic

The mapper performs no licence checks, no online authentication, no login flow, no stored-credential reading or writing, and no volume-serial checking. These are explicitly out of scope and MUST NOT be added.

### 14.3 No decode or unpack

The mapper accepts only already-decoded PE64 images. It performs no decryption, decompression, unpacking, de-protection or self-extraction.

### 14.4 No game-browser or update check

The mapper and launcher contain no game-browser registration, no lobby listing, and no update check (DC-1, DC-2). Any such feature, if ever added, MUST be opt-in and disclosed per the design constraints.

### 14.5 No network activity

The mapper and launcher make zero network connections during normal operation. All file access is local.

### 14.6 W^X awareness

Section protection mapping (section 6.3) respects the principle that pages should not be both writable and executable simultaneously during normal operation; only a section whose own characteristics ask for both gets both. During fixups (relocations, imports, TLS index) sections are temporarily `PAGE_WRITECOPY`, and the final (potentially executable) protection is applied afterwards.

---

## 15. Build & Integration

### 15.1 Source layout

```
mapper/
    mapper.h              // Public API: MapPe64Image(), FreeMappedImage()
    mapper.cpp            // PE64 mapping engine
    pe_validate.h         // PE64 validation
    pe_validate.cpp
    relocations.h         // Base relocation processing
    relocations.cpp
    imports.h             // Import table resolution
    imports.cpp
    exceptions.h          // Exception directory registration
    exceptions.cpp
    tls.h                 // TLS handling
    tls.cpp
    image_guard.h         // SHA-256 and manifest validation
    image_guard.cpp
    CMakeLists.txt

launcher/
    main.cpp              // CLI entry point, argument parsing
    log.h                 // Logging utilities
    log.cpp
    core_loader.h         // OpenLoaderCore.dll loading and attach
    core_loader.cpp
    CMakeLists.txt

compat/d2rcore/handoff_profile/
    profile.h             // ol_handoff_profile struct and registration macro
    default_profile.cpp   // Default handoff profile
    CMakeLists.txt

tests/mapper/
    test_pe_validate.cpp
    test_mapping.cpp
    test_relocations.cpp
    test_imports.cpp
    test_exceptions.cpp
    test_tls.cpp
    test_image_guard.cpp
    test_integration.cpp
    fixtures/              // Synthetic PE64 test images
        minimal.exe
        reloc_dir64.exe
        reloc_highlow.exe
        import_kernel32.exe
        import_ordinal.exe
        import_redirect.exe
        exception_pdata.exe
        tls_callbacks.exe
        tls_exception.exe
        corrupt_bad_magic.bin
        corrupt_bad_machine.exe
        corrupt_pe32.exe
        corrupt_no_sections.exe
        corrupt_overlap.exe
        corrupt_entry_outside.exe
        no_reloc.exe
        delayload.exe
        delayload_missing.exe
        multi_section.exe
        large_image.exe
        no_imports.exe
    mock_core/             // Stub OpenLoaderCore.dll for testing
        mock_core.cpp
        mock_core_fail.cpp // Returns OL_ERR_INTERNAL from attach
    mock_redirect/         // Mock DLL for import redirect tests
        test_redirect.dll
    CMakeLists.txt
```

### 15.2 Dependencies

- **Windows SDK:** `CreateFileW`, `VirtualQuery`, `VirtualProtect`, `LoadLibraryExW`, `LoadLibraryA`, `LoadLibraryW`, `GetProcAddress`, `FreeLibrary`, `RtlAddFunctionTable`, `RtlDeleteFunctionTable`, `TlsAlloc`, `TlsSetValue`, `TlsFree`.
- **OpenLoader SDK:** `<openloader/host/attach.h>` (MIT, frozen v1).
- **SHA-256:** A minimal, vendored SHA-256 implementation (e.g. from a public-domain or MIT-licensed source), or the Windows `BCryptHashData` API.
- **TOML parser:** `toml++` (already a project dependency) for manifest parsing.
- **No other external dependencies.**

### 15.3 Build targets

| Target | Type | Output |
|---|---|---|
| `openloader_mapper` | Static library | The PE64 mapping engine |
| `openloader_launch` | Executable | `openloader_launch.exe` |
| `openloader_handoff_profile` | Static library | Default handoff profile |
| `mapper_tests` | Test executable | All test vectors |
| `mock_core` | Shared library | Stub `OpenLoaderCore.dll` |
| `mock_core_fail` | Shared library | Failing stub |
| `mock_redirect` | Shared library | Mock redirect DLL |

---

## 16. Constraints and Non-Goals

### 16.1 Explicitly out of scope

The following are NEVER part of this specification and MUST NOT be implemented:

- Any form of image decryption, decompression, unpacking or de-protection.
- Any self-packer or protector handling.
- Any runtime-info authentication or signature verification.
- Any login, online authentication, licence checking, DRM, or stored-credential handling.
- Any game-browser registration or lobby listing.
- Any update check or auto-download.
- Any network communication.
- Any game-specific addresses, RVAs or struct offsets.
- Any Blizzard struct layouts or field offsets.
- Any module-lookup hooking, or module-identity redirection beyond the single image-base field of section 6.9.
- PE32 (32-bit) support. Only PE64 (x64) is supported.
- ELF, Mach-O or any non-PE format.
- Kernel-mode mapping or driver loading.

### 16.2 Core-DLL independence

The mapper has no compile-time or runtime dependency on any specific core DLL implementation. It depends only on the `ol_host_attach` / `ol_host_detach` / `ol_host_get_interface_version` interface from `<openloader/host/attach.h>`. The handoff profile configures what DLL name to redirect in imports; the mapper does not know or care what that DLL does internally.

### 16.3 Image is an owner input

The host image is a file the user supplies. The mapper never downloads, generates, extracts or derives it. The mapper validates it (section 4, section 5) and maps it.

---

## Appendix A: PE/COFF Constants Referenced

| Constant | Value | Used in |
|---|---|---|
| `IMAGE_DOS_SIGNATURE` | `0x5A4D` | Section 4.1 |
| `IMAGE_NT_SIGNATURE` | `"PE\0\0"` | Section 4.2 |
| `IMAGE_FILE_MACHINE_AMD64` | `0x8664` | Section 4.2 |
| `IMAGE_OPTIONAL_HDR64_MAGIC` | `0x020B` | Section 4.2 |
| `IMAGE_DIRECTORY_ENTRY_IMPORT` | 1 | Section 6.5 |
| `IMAGE_DIRECTORY_ENTRY_EXCEPTION` | 3 | Section 6.7 |
| `IMAGE_DIRECTORY_ENTRY_BASERELOC` | 5 | Section 6.4 |
| `IMAGE_DIRECTORY_ENTRY_TLS` | 9 | Section 6.8 |
| `IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT` | 13 | Section 6.6 |
| `IMAGE_REL_BASED_ABSOLUTE` | 0 | Section 6.4 |
| `IMAGE_REL_BASED_HIGH` | 1 | Section 6.4 |
| `IMAGE_REL_BASED_LOW` | 2 | Section 6.4 |
| `IMAGE_REL_BASED_HIGHLOW` | 3 | Section 6.4 |
| `IMAGE_REL_BASED_DIR64` | 10 | Section 6.4 |
| `IMAGE_SCN_MEM_EXECUTE` | `0x20000000` | Section 6.3 |
| `IMAGE_SCN_MEM_READ` | `0x40000000` | Section 6.3 |
| `IMAGE_SCN_MEM_WRITE` | `0x80000000` | Section 6.3 |
| `IMAGE_SCN_MEM_NOT_CACHED` | `0x04000000` | Section 6.3 (ignored) |
| `DONT_RESOLVE_DLL_REFERENCES` | `0x01` | Section 6.2 |
| `MEM_IMAGE` | `0x1000000` | Sections 6.2, 6.9 |
| `PAGE_NOACCESS` | `0x01` | Section 6.3 |
| `PAGE_READONLY` | `0x02` | Section 6.3 |
| `PAGE_WRITECOPY` | `0x08` | Section 6.3 |
| `PAGE_EXECUTE` | `0x10` | Section 6.3 |
| `PAGE_EXECUTE_READ` | `0x20` | Section 6.3 |
| `PAGE_EXECUTE_WRITECOPY` | `0x80` | Section 6.3 |
| `DLL_PROCESS_ATTACH` | 1 | Section 6.8 |
| `DLL_PROCESS_DETACH` | 0 | Section 6.8 |

---

## Appendix B: Mapping to `ol_host_attach` v1 Fields

This table shows how the mapper's internal state maps to the `ol_host_attach_info` struct defined in `<openloader/host/attach.h>`:

| `ol_host_attach_info` field | Source |
|---|---|
| `structSize` | `sizeof(ol_host_attach_info)` (compile-time) |
| `interfaceVersion` | `min(OL_HOST_ATTACH_INTERFACE_VERSION, ol_host_get_interface_version())` |
| `moduleBase` | `actualBase` from section 6.2 |
| `moduleSize` | `SizeOfImage` from PE optional header |
| `imageKey` | Handoff profile's `imageKey` |
| `manifestPath` | `--manifest` argument or default |
| `configPath` | `--config` argument or NULL |
| `pluginDir` | `--plugin-dir` argument or NULL |
| `imageHash` | SHA-256 hex string computed in section 5.1 |
