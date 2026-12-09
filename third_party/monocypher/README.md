# third_party/monocypher

Monocypher 4.0.2 by Loup Vaillant and contributors, vendored with the local patches
listed below (two unused functions removed, four comments reworded).

- **License:** dual CC0-1.0 or BSD-2-Clause, at the user's choice (`LICENCE.md`,
  `AUTHORS.md`). SPDX: `CC0-1.0 OR BSD-2-Clause`.
- **Upstream:** https://monocypher.org/download/monocypher-4.0.2.tar.gz
- **Archive SHA-256:** `38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c`
- **What is here:** `src/monocypher.{c,h}` and `src/optional/monocypher-ed25519.{c,h}`,
  plus the licence and authors files. Tests, docs and build files are not vendored.

## Use

OpenLoader needs **pure Ed25519** (RFC 8032 §5.1, SHA-512). Monocypher's default
`crypto_eddsa_*` uses BLAKE2b and is *not* Ed25519, so callers use only
`crypto_ed25519_check` from `monocypher-ed25519.h` (docs/design/lua-ui-push.md). The
client only ever verifies: no secret key exists on the client and no key server is
contacted.

`CMakeLists.txt` builds the static library `ol_monocypher` (alias
`openloader::monocypher`). `services/net` (policy and push signatures) and the
`openloader-lua` plugin link it.

## Local patches (the only changes from upstream)

`crypto_x25519_dirty_small` and `crypto_x25519_inverse` are removed from
`src/monocypher.c`, with their declarations (and the comment of the latter) from
`src/monocypher.h`. They are X25519/Elligator helpers OpenLoader never calls, no other
Monocypher function calls them, and each carried a 32-byte curve constant written as a
hex byte array, which the repository's `IMG-HEX-BLOB` scrub rule forbids.

Four comments spell the curve "Curve 25519" instead of upstream's "curve25519"
(`src/monocypher.c` twice, `src/monocypher.h`, `src/optional/monocypher-ed25519.h`):
the scrub's offset-in-comment check reads the run "e25519" as a hex offset. Comments
only; no code changes.

Every other line is upstream's. Re-vendoring: unpack the archive above, copy the four
files, delete the same two functions and declarations, and reword the same comments.
