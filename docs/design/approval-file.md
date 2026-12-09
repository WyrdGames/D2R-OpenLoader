# Approval file [SP-02]

The approval file lets a user control which plugins and plugin archives may
load. When the file exists, only entries whose SHA-256 hash appears in it are
loaded; all others are skipped with a WARN log line. When the file does not
exist, all discovered plugins load (the default open-by-default policy).

## File location

The approval file is `approved.toml` in the same directory as `OpenLoader.toml`
(the config path the host supplied in `ol_host_attach_info.configPath`). When
`configPath` is null or empty, there is no approval file and the open-by-default
policy applies.

## Format

```toml
# Each entry is keyed by the SHA-256 hash of the plugin DLL or archive file.
# The value is a human-readable label (not checked by the core).

[approved]
"a1b2c3d4e5f6...64 hex digits..." = "My trusted plugin v1.2"
"f6e5d4c3b2a1...64 hex digits..." = "Another plugin archive"
```

Rules:
- The `[approved]` table is required when the file exists. An empty table
  means nothing is approved (all plugins are skipped).
- Keys are exactly 64 lowercase hex digits (a SHA-256 hash).
- Values are UTF-8 strings, used for logging only.
- Unknown tables and keys are ignored (forward compatibility).
- A parse error in the file skips all plugins and logs `OL-HOST
  [APPROVAL-PARSE-ERROR]` at ERROR. The user must fix the file.

## What is hashed

| Source | Hashed bytes |
|--------|-------------|
| Plugin directory | The plugin DLL file (the file whose name matches `ol_plugin_query`) |
| Plugin archive | The entire `.zip` archive file |

The core computes the SHA-256 at discovery time, before it opens the plugin.

## Workflow

1. The user runs their plugins once without an approval file (or with an empty
   `[approved]` table that they populate).
2. The core logs the hash of every discovered plugin at INFO:
   `OL-HOST [PLUGIN-HASH] plugin=<id> sha256=<hash>`.
3. The user copies the hashes of the plugins they trust into `approved.toml`.
4. On the next session, only approved plugins load.

## Interaction with archives

An archive's hash covers the entire `.zip` file. If the user re-packs the
same plugin with different compression or metadata, the hash changes and the
entry must be updated. The hash of individual files inside the archive is not
checked separately; the archive hash covers everything.

## No remote verification

The approval file is local only. The core never contacts a server, key
authority or update service to verify an approval. The user is the sole
authority.
