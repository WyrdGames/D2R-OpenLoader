# Joining a d2rgs Server

## Overview

`d2rgs` is the game-server protocol that OpenLoader's network layer supports. Plugins
that use `net.h` can participate in Direct Join connections to servers running the `d2rgs`
wire format.

## Wire format

The connection uses the `0xd0` envelope type table. Each message carries a type byte
(1..255) and a payload. The type table is frozen and additive only after D1-EXIT.

Key types:
- **1..5**: Plugin channel messages.
- **7**: `D2EM` v3 manifest fragment (the join handshake).
- **8**: Handshake accepted.
- **9**: Handshake refused (with a reason code and group).
- **16**: ServerPolicy.
- **17**: Declared-facts frames.

## Handshake

A client sends a `D2EM` manifest in type 7 fragments, including its `CONTRACT` group
(which carries the wire profile). The server accepts with type 8 or refuses with type 9.

## ServerPolicy

A server sends its policy in type 16 after the handshake. Trust is local: signing keys
(Ed25519) are trusted only when their fingerprint is pinned in `OpenLoader.toml`.

## Must-match settings

Plugins declare configuration keys as must-match during load. These values feed the
`SETTING` digest group in the manifest. Use `buildManifest` and `getGroupDigest` from
`net.h` to inspect the local manifest.

## Direct Join

Direct Join requests go through the host's net backend. The core opens no socket of its
own. Progress arrives as `OL_EVENT_JOIN_STATE`.
