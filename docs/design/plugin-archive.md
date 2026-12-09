# Plugin archives [SP-05]

A plugin may be distributed as a directory (the traditional layout) or as a
single archive file. This document specifies the archive format, verification
and mount order.

## Archive format

A plugin archive is a standard ZIP file (`.zip`) with the following
constraints:

- No encryption and no password.
- Compression: store (0) or deflate (8) only.
- No self-extracting prefix.
- Maximum uncompressed size per entry: 64 MiB.
- Maximum total uncompressed size: 256 MiB.
- The plugin DLL is at the archive root (not in a subdirectory).

The archive file name (without `.zip`) is the plugin id for discovery
purposes when the archive sits directly in the plugin directory.

## Verification

When the core discovers an archive in the plugin directory, it:

1. Computes the SHA-256 of the entire archive file.
2. Checks the hash against the approval file
   ([approval-file.md](approval-file.md)) when one exists. An archive whose
   hash is not approved is skipped with an `OL-HOST [ARCHIVE-NOT-APPROVED]`
   log line at WARN.
3. Opens the archive, validates the ZIP structure and finds the plugin DLL
   at the root.
4. Extracts entries into a temporary mount directory (per-archive, inside the
   core's session directory). Extracted files are read-only to the plugin.

The SHA-256 hash of the archive is available to plugins and tools through
`ol_core_api` (the archive-identity query, W1-L3).

## Mount order

Archives and directories in the plugin directory are discovered in the same
pass. The discovery order is:

1. All directories, in file-system enumeration order.
2. All `.zip` archives, in file-system enumeration order.

Within each category, the file-system order depends on the host's platform
(typically byte order of the file name on NTFS, locale-dependent on others).
The load order among all discovered plugins is then determined by the manifest
dependency rules (`REQUIRES`, `AFTER`, `BEFORE`, `priority`), regardless of
whether the plugin came from a directory or an archive.

## Lifetime

The mount directory for an archive is created before the plugin loads and
removed after the plugin unloads. The core does not cache extracted files
across sessions; each attach starts fresh.

## Security

- The core never executes extracted files directly (no `LoadLibrary` on an
  extracted path); it maps the plugin DLL from the mount directory the same
  way it would from a regular plugin directory.
- Path traversal entries (`../` or absolute paths in the ZIP) are rejected and
  the archive is skipped.
- Symbolic links in the ZIP are rejected.
