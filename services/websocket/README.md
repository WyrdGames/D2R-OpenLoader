# services/websocket

`OL_SERVICE_WEBSOCKET` (1301) from `<openloader/client/chat.h>`, gap ID NW-04. It provides managed WebSocket
client connections under the **DC-1** endpoint rule.

## DC-1 (`endpoint_policy.cpp`)

The core applies this rule before any transport is asked to connect. There is no default endpoint, no browser
and no registry. Nothing is ever looked up on the network.

| Source | The URL comes from | Scheme |
|---|---|---|
| `USER_CONFIG` | The string at `configKey` in the plugin's **own** config table | `wss://` only |
| `SERVER` | The joined server's `ENDPOINTS` entry named `endpointName`. The connection closes (1001) when the join ends. | `wss://` only |
| `LOOPBACK` | `url`, which must name `127.0.0.0/8` as a strict dotted quad, or `::1` | `wss://`, or `ws://` with `OL_WS_FLAG_ALLOW_PLAINTEXT` |

These are refused with `OL_ERR_DENIED`, and each refusal writes exactly one log line:

- a free `url` on `USER_CONFIG` or `SERVER`;
- `configKey` or `endpointName` on `LOOPBACK`;
- an unknown or zero `endpointSource`;
- `ALLOW_PLAINTEXT` on a remote source;
- `ws://` to a remote host;
- a non-loopback host on `LOOPBACK`. Host names count as non-loopback, `localhost` included, because a name can
  resolve anywhere;
- octal, short or mapped IPv4 spellings, zone ids, and a trailing dot on a host (`127.0.0.1.` is a name to a
  resolver);
- userinfo, fragments, and control bytes or whitespace in the URL.

An absent config key or an endpoint the server did not announce returns `OL_ERR_NOT_FOUND`.

The DC-1 rule is checked first. A denied endpoint returns `DENIED` even when other fields are also wrong.

The transport never sees the caller's spelling of a URL. It gets one canonical URL rebuilt from the parsed
parts: lower-case scheme and host, IPv6 in RFC 5952 form inside brackets, the port as a plain number only when it
is not the scheme's default, then the path and query.

TLS is always verified. When a `wss://` connection opens, the service asks the transport for
`wsGetTlsVerified`. If that slot is missing or does not report a verified chain, the connection is closed (1008
on the wire). The plugin then gets `onClose(1006, ..., OL_ERR_DENIED)` and the state `FAILED`. No flag turns
verification off, and unknown flag bits are refused.

Headers use an allowlist. A plugin may set only these:

- `X-*` headers, except `X-Forwarded-*`;
- `Authorization`, for example a token for an endpoint the user configured;
- `Accept-Language`.

Every other name returns `OL_ERR_DENIED`. That covers the handshake headers, the framing headers, the forwarding
headers and every session-state header: the core sets them or nobody does.

## Service (`websocket_service.cpp`)

- **Transport.** The host's `ol_chat_backend` `ws*` slots carry the bytes. When the host has no transport,
  `connect` returns `OL_ERR_UNSUPPORTED`, after DC-1 has passed. `ws_codec.h` (RFC 6455 framing, the fragment
  join, the 1009, 1007 and 1002 checks and the handshake accept key) is the building block for the core's own
  client. The socket and system-TLS layer of that client is not part of this lane.
- **Threads.** Every table function is ANY. Callbacks run on `deliverOn`:
  - `ANY` runs them inline on the transport's thread.
  - `GAME` and `UI` queue them until `Pump(thread)`.

  Transport callbacks that arrive inside `wsConnect` are deferred until the connection id is known. No lock is
  held across a plugin callback or a transport slot.
- **Limits.**
  - `maxMessageBytes` is 1 MiB when the field is 0, and at most 16 MiB.
  - A larger send returns `OL_ERR_LIMIT`.
  - A larger incoming message closes the connection with 1009.
  - Invalid UTF-8 text closes it with 1007.
  - A plugin may hold 32 live sockets.
  - Close codes must be sendable codes from 1000 to 4999. The reason may be at most 123 bytes of UTF-8.
- **Unload.** `OnPluginUnload` closes the plugin's sockets with 1001 and drops its queued deliveries. Late
  transport callbacks never reach the plugin. If the plugin unloads while `wsConnect` is still running, the
  connection the transport opened is closed with 1001 as soon as `wsConnect` returns, and `connect` returns
  `OL_ERR_STALE_HANDLE`.

Tests: `tests/contract/websocket/`. The transport is the fakegame chat site's loopback transport.
