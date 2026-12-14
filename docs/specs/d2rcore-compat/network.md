# D2RCore compatibility spec, group 10: Network, chat and game session

Scope: 34 exports. Implementation target: `compat/d2rcore/network/` inside `OpenLoaderCompatCore.dll`.

## 0. How to read this spec

- **Platform and calling convention.** x64 Windows only. Every export uses the Microsoft x64 calling convention. The game image calls these exports through its import table, so each export keeps the exact argument list given in §2, including arguments it only forwards.
- **Forwarding.** Most exports replace a game function and call the original (`game.fn.orig_<export>`). "Forward" means: call the original with exactly the export's own arguments, unchanged and in order, and return its result unchanged, unless stated otherwise.
- **Game-side names.** Game dependencies are named only through the binding registry: `game.fn.*` (a game function), `game.var.*` (a game global), `game.field.<object>.<field>` (a field of a game object or of a game wire packet), `game.const.*` (a game-defined constant, opcode, size or bit width). The host fills every binding from its own manifest. §5 lists them. Packet contents are read and written only through `game.field.*` and `game.const.*` bindings.
- **Core interfaces.** `core.*` names are interfaces that other parts of the compat core provide (§0.3). Tests replace them with the stand-ins described there.
- **Exceptions.** No C++ exception escapes an export.
- **Logging.** Diagnostic log lines are non-normative: an implementation may word them differently or omit them. Only the behaviour stated outside "log" sentences is normative.

### 0.1 Unsupported paths

- **Reauthentication, login, Battle.net, licence, credential-store and DRM paths are unsupported.** No export in this group authenticates, reads credentials, contacts an account service or checks a signature. Export 1001 is a fixed stub (§3.1).
- **Game-directory registration is unsupported.** No export in this group registers, lists, heartbeats or unregisters a game with any directory or browser service, and hosting an unlisted game reports nothing anywhere. The `core.hosting.*` calls below update local in-process state only and send nothing.
- **Update checks are unsupported.** No export in this group checks for updates.
- **No own network I/O.** No export in this group opens a socket, resolves a host name or performs HTTP. Every byte that leaves the process goes through a game send function named by a `game.fn.*` binding.

### 0.2 Module state (D2RLoader's own)

All of this state belongs to the compat core. It starts zeroed.

| Name | Kind | Meaning |
|---|---|---|
| `S.connecting` | bool | a TCP/IP client session is connecting; set outside this group |
| `S.active` | bool | a TCP/IP client session record is open and its end has not been recorded yet; set outside this group |
| `S.leave_requested` | bool | the local client asked the server to end the TCP/IP game and waits for the server's end-game reply |
| `S.leave_connection` | pointer | the `game.field.session.connection` value `S.leave_requested` was set for; see `LeavePending()` (§1.3) |
| `S.server_ending` | bool | a server end-game is being processed; it stays set from 1023 until the deferred shutdown (1022/1024) has run |
| `Listener` | atomic record | `{state, port, error, generation}` of the last listener notification (§3.19, §3.20); starts `{Idle, 0, 0, 0}` |
| `T.current_client` | thread-local int | id of the client whose end-game command the current thread is handling; 0 = none |
| `T.shutdown_depth` | thread-local int | nesting depth of `RunShutdown` (§1.2) on the current thread |
| `LastSent` | bytes + int | the last gameplay packet sent by 1134 and the frame counter value at that time; the frame starts as "none" |
| `ChatKeepVisible` | int | frames the chat overlay stays visible; read by the console overlay outside this group |
| `Registry` | map | socket-callback registry (§1.6), created on first use, guarded by one mutex |

### 0.3 Core interfaces (stubbable)

| Interface | Contract | Test stand-in |
|---|---|---|
| `core.session.record_end(reason)` | closes the open TCP/IP session record with a reason text | captured calls |
| `core.plugins.publish_network_state()` | snapshots the active game session (kind, ids) and notifies plugin network-state listeners | call counter |
| `core.plugins.forget_client(clientId)` | drops plugin network bookkeeping for one client | captured ids |
| `core.plugins.server_game_tick(game)` | runs the plugins' per-frame server-game callbacks for `game` | captured calls |
| `core.tcpenv.reset()` | clears all TCP/IP environment-handshake state (per-client records, queues) | call counter |
| `core.tcpenv.forget_client(clientId)` | removes one client's environment-handshake record and its plugin-channel peers | captured ids |
| `core.tcpenv.admit(client, game)` | the environment-admission check for a joining client; true = admitted | scripted bool |
| `core.tcpenv.is_admitted(client)` | true when the client has a current, admitted environment record | scripted bool |
| `core.tcpenv.deliver_client_manifest()` | sends the local client's environment manifest; false on transport failure | scripted bool |
| `core.tcpenv.classify_outgoing(packet)` | for an outgoing client packet during a TCP/IP session: `Forward`, `Queued`, `NoSession` or `Overflow` (the bounded pre-admission queue is full) | scripted value |
| `core.hosting.player_event(client, event)` | logs a `joined` or `left` player event for the local hosted game and updates the local roster | captured calls |
| `core.hosting.sync_players(game)` | refreshes the local hosted-game roster from `game` | captured calls |
| `core.hosting.listener_ready(port)` | records the bound game port in the local hosting state | captured ports |
| `core.hosting.stop()` | clears the local hosting state | call counter |
| `core.hostlaunch.stop_and_clear()` | clears the host-launch parameters used by the native game-creation hooks | call counter |
| `core.hostui.reset()` | clears the game-info panel state (game id, public endpoint display) | call counter |
| `core.portmap.listener_ready(port)` | tells the port-mapping worker the bound port | captured ports |
| `core.portmap.invalidate()` | marks the current port mapping as failed | call counter |
| `core.portmap.release()` | releases the current port mapping | call counter |
| `core.channel.send_large_gameplay_packet(bytes)` | sends a gameplay packet that is too large for one game packet over the D2RL plugin channel in fragments; true on success | scripted bool |
| `core.console.classify_remote(ctx, text, sender)` | classifies a remote chat line as a console command: `NotCommand`, `NeedsOperator`, `LocalOnly`, `HostOnly`, `OperatorOnly` | scripted value |
| `core.console.is_operator(client)` | true for the host client (id 0) and for client ids in the operator set | scripted bool |
| `core.console.append(text, level)` | appends one line to the D2RLoader console | captured lines |
| `core.debug.mod_disabled_debug()` | true while the active mod disables D2RLoader debug functionality | fixed bool |
| `core.saves.summary(client)` | the save summary of the client's uploaded character: `name`, `content_tier` (`game.const.content_tier_classic`, `_expansion`, `_third`, or none; a class that exists only in the third tier counts as that tier when the save states no tier), `level` (0 = none); "none" when the client has no valid save view | scripted record |
| `core.log.*` | log sinks | captured lines |

## 1. Shared definitions

### 1.1 `EndRecord(reason)`

If `S.active`: clear `S.connecting` and `S.active`, then `core.session.record_end(reason)`. Otherwise nothing.

### 1.2 `ClearTracker()` and `RunShutdown(f)`

`ClearTracker()` clears `S.connecting`, `S.active`, `S.leave_requested`, `S.leave_connection` and `S.server_ending`.

`RunShutdown(f)`:
1. `d = T.shutdown_depth`; increment `T.shutdown_depth`. If `d == 0`, call `core.plugins.publish_network_state()`.
2. `r = f()`.
3. `ClearTracker()`; decrement `T.shutdown_depth`. If it is now 0, call `core.plugins.publish_network_state()`, `core.tcpenv.reset()` and `core.hostui.reset()`, in that order.
4. Return `r`.

### 1.3 `TcpSessionLive()` and `LeavePending()`

`TcpSessionLive()` is true when all of these hold:

- The session object at `game.var.active_session` has `game.field.session.kind == game.const.session_kind_tcpip`. The
  variable is inline: its address is the session and nothing is dereferenced. The name is in the group's required
  list, so the host does not attach without it.
- Its `game.field.session.connection` is non-null.
- `game.fn.net_client_session_status()` returns 2 (connected).

A connection pointer alone is not enough. After the host goes away, the pointer stays set until the game tears the
session down, but the transport is already dead. A leave request sent then never gets a reply, so a live check that
trusted the pointer would leave the client stuck.

`LeavePending()` is true when `S.leave_requested` is set and `S.leave_connection` equals the session's current
`game.field.session.connection`. When the flag is set for an older connection, `LeavePending()` first clears
`S.leave_requested` and `S.leave_connection`, then returns false. A leave request therefore never outlives the
connection it was sent on.

Wherever 1022 and 1024 set `S.leave_requested`, they also set `S.leave_connection` to the current connection.

### 1.4 Admission errors and end screens

D2RLoader's own admission error codes:

| Name | Value | Meaning |
|---|---|---|
| `ErrDuplicateName` | 61953 | another player in the game has the same character name |
| `ErrContentTooNew` | 61954 | the character needs a higher content tier than the game |
| `ErrContentRequired` | 61955 | the game needs a content tier the character does not have |
| `ErrEnvironment` | 61956 | TCP/IP environment admission failed |
| `ErrLevelRange` | 61957 | the character level is outside the game's level range |

`EndScreenFor(error)`: the five D2RLoader codes map to `game.const.end_screen_duplicate_name`, `end_screen_content_too_new`, `end_screen_content_required`, `end_screen_environment`, `end_screen_level_range`. Any other value is looked up in `game.const.error_end_screen_map` (pairs of game error code and end-screen id); a value not in the map gives `game.const.end_screen_generic`.

### 1.5 Packets sent to one client

- `SendServerError(clientId, error)`: build a server-error packet: opcode `game.const.packet_server_error`, `game.field.server_error_packet.error = error`, length `game.const.server_error_packet_size`. Send it with `game.fn.server_send_raw(game.fn.server_instance(), clientId, &span)`, where `span` is a stack `Span { const uint8_t* begin; const uint8_t* end; }` with `begin` at the first packet byte and `end` one past the last (`begin + game.const.server_error_packet_size`). The game routine takes `(server, int32 clientId, const Span* data)`; it never takes a bare packet pointer.
- `RejectAdmission(client, error)`: log a rejection line (client id, error); `SendServerError(client id, error)`; the caller returns `error`.

### 1.6 Socket-callback registry

`Registry` maps a callback identity (the callback object's address) to a **weak** reference to the game TCP socket that owns the callback. All registry operations take the registry mutex.

- `Lookup(cb)`: the stored weak reference for `cb`, or none.
- `Store(cb, weak)`: insert or replace the entry for `cb`; a replaced reference is released. Returns true.
- `Erase(cb)`: remove the entry for `cb` and release its reference.
- `ResolveFromCallback(cb)`: `Lookup(cb)` if present. Otherwise derive the owner from the callback: `t = game.field.socket_callback.target` of `cb`; null `t` gives none. Lock the owner's `game.field.tcp_socket.self_weak` reached from `t` through `game.fn.socket_from_callback_target(t)`; if the owner is gone, none. The owner is valid only when its `game.field.tcp_socket.read_anchor` address equals `t`; then the result is a weak reference to it, else none.

### 1.7 Display names of roster records

`DisplayName(rec)`: `game.fn.social_display_name(rec)` if non-empty; else `game.field.roster_record.name` if non-empty; else `game.field.roster_record.alt_name` if non-empty; else "".

`TaggedSlot(id)` is D2RLoader's own 64-bit identity form: the top 16 bits hold the tag 54005 and the low 32 bits hold a unit id; the bits between are 0. `IsTagged(v)` tests the top 16 bits for that tag.

`NameForIdentity(v)`: when `IsTagged(v)`, the record is `game.fn.find_roster_record(v mod 2^32)`; when `v` is non-zero and below 2^32, the record is `game.fn.find_roster_record(v)`; anything else has no record. The result is `DisplayName(record)`, or "" without a record.

### 1.8 `PushChatText(kind, color, unitId, text)`

1. Return 0 if `text` is empty or longer than `game.const.chat_text_max`.
2. `cd = game.fn.chat_data()`; return 0 if null.
3. Return 1 if `PushChatLine(cd, text, game.const.chat_text_max, color)` pushed the line, else 0.

`PushChatLine(cd, text, max, color)` pushes one line through the game's chat push and reports whether it did. The game's push returns nothing, so no result is read from it. Every record it passes lives on
the core's stack; a record that points at storage marks it not owned (the top bit of its capacity set), so the game
copies from it and never frees it.

1. Copy `text` (at most `max` bytes) and a terminating NUL into a stack buffer. `str = {data = buffer, size =
   length, capacity = max | not-owned}`.
2. `extra = {4, data = a zeroed 16-byte stack buffer, size 0, capacity = 15 | not-owned}`, and `z0`–`z3` are four
   separate zeroed 16-byte records.
3. Set the one-byte `game.field.chat_data.dirty` of `cd` to 1.
4. Call `game.fn.orig_PushChatEntry(cd, &str, color, 0, &extra, &z0, &z1, &z2, &z3, false)`. Every record is 16-byte aligned.
5. If the length is non-zero, set `ChatKeepVisible = game.const.chat_keep_visible_frames`. Report pushed.

## 2. Export table

| Ordinal | Name | Signature |
|---|---|---|
| 1001 | `ProcessReauthentication` | `bool ()` |
| 1012 | `HandleClientChatMessage` | `int64 (Game* game, Unit* sender, const uint8* packet, uint32 size)` |
| 1013 | `ResolveSocialPlayerRecordName` | `void (RosterRecord* rec)` |
| 1015 | `DisplayServerChatMessage` | `int64 (const uint8* packet)` |
| 1016 | `PushChatEntry` | `void (ChatData* cd, ChatText* text, int64 color, int64 channelFlags, int64 extra1, int64 extra2, int64 extra3, int64 extra4, int64 extra5, uint8 extra6)` |
| 1017 | `DisplayServerSystemMessage` | `int64 (const uint8* packet)` |
| 1018 | `FindSocialPlayerRecordByAccountId` | `RosterRecord* (uint64 identity)` |
| 1019 | `PushClientChatEntry` | `void (ChatFormat* fmt, uint8 color, int64 passthrough1, ChatArg* arg1, ChatArg* arg2, OwnedString* s1, OwnedString* s2)` |
| 1020 | `HandleClientEndGameCommand` | `int64 (int32 clientId)` |
| 1021 | `SendServerDisconnectCommandByClientId` | `int64 (int32 clientId)` |
| 1022 | `BeginActiveGameShutdown` | `int64 ()` |
| 1023 | `ReceiveServerEndGame` | `int64 (void* packet)` |
| 1024 | `RequestActiveGameShutdown` | `uint32 ()` |
| 1030 | `AddPlayerToGame` | `uint32 (Client* client, Game* game, void* passthrough1)` |
| 1031 | `HandleServerControlPacket` | `int64 (ByteSpan* packet)` |
| 1032 | `ReceivePlayerCommonStatChangeBig` | `void (const uint8* packet)` |
| 1033 | `ReceivePlayerCommonStatChangeMedium` | `void (const uint8* packet)` |
| 1034 | `ReceivePlayerCommonStatChangeSmall` | `void (const uint8* packet)` |
| 1035 | `SendPlayerCommonStatChangeBig` | `int64 (void* conn, uint32 life, uint32 mana, uint32 stamina, uint8 lifeRegen, uint8 manaRegen, uint16 x, uint16 y, uint8 dx, uint8 dy, uint32 extra)` |
| 1036 | `SendPlayerCommonStatChangeMedium` | `int64 (void* conn, uint32 life, uint32 mana, uint32 stamina, uint16 x, uint16 y, uint8 dx, uint8 dy, uint32 extra)` |
| 1037 | `SendPlayerCommonStatChangeSmall` | `int64 (void* conn, uint32 stamina, uint32 x, uint16 y, uint8 dx, uint8 dy)` |
| 1107 | `SendActiveGameSessionPacket` | `int64 (Session* session, ByteSpan* packet)` |
| 1110 | `UpdateClientsAndAutosave` | `void (Game* game)` |
| 1112 | `NotifyServerListenerReady` | `int64 (void* server, uint16 boundPort)` |
| 1113 | `NotifyServerListenerFailed` | `int64 (void* server, ErrorText* error)` |
| 1114 | `StopServerPacketQueueManager` | `void (void* manager)` |
| 1121 | `ToggleServerOverlay` | `bool ()` |
| 1134 | `SendClientGameplayPacket` | `void (const uint8* packet, uint32 size)` |
| 1143 | `ProcessTcpSocketPendingReadsSynchronized` | `int64 (SocketCallback* cb)` |
| 1148 | `DestroyTcpSocketPendingReadCallbackRetained` | `void (SocketCallback* cb, uint8 flag)` |
| 1149 | `MoveTcpSocketPendingReadCallbackRetained` | `int64 (SocketCallback* src, SocketCallback* dst)` |
| 1150 | `CopyTcpSocketPendingReadCallbackRetained` | `int64 (SocketCallback* src, SocketCallback* dst)` |
| 1357 | `RemoveClientFromGame` | `void (Game* game, int32 clientId, int64 passthrough1, int64 passthrough2)` |
| 1358 | `ResetPacketStreamParser` | `bool (PacketReader* reader)` |

All pointer types are opaque. Their members are reached only through `game.field.*` bindings. `ByteSpan` is a pair of byte pointers `(begin, end)`; `ErrorText` starts with a text pointer (`game.field.error_text.text`); `ChatArg` is `(value, present)` (`game.field.chat_arg.value`, `.present`); `ChatFormat` is the game's string record `{text, length, capacity}`. `OwnedString` starts with that record (capacity bit 63 set means not owned) and exposes `game.field.owned_string.owns`.

## 3. Export behaviour

### 3.1 1001 `ProcessReauthentication`

Unsupported. The export exists so that the game's import resolves. It performs no reauthentication, has no side effects and returns `true`.

### 3.2 1012 `HandleClientChatMessage`

Replaces the server's handler for a client chat packet. The original is never called. Always returns 0.

**Parsing.** The packet is valid when: `packet` is non-null, `size > game.const.client_chat_min_size`, the opcode is `game.const.packet_client_chat`, and the bytes after the header (`game.const.client_chat_header_size`) form exactly: a NUL-terminated message of at least one character, a NUL-terminated target, a tail length `n` (`game.const.client_chat_tail_prefix_bits` wide) and `n` tail bytes, ending exactly at `size`. The header supplies `kind = game.field.client_chat_packet.kind` and `subkind = game.field.client_chat_packet.subkind`. An invalid packet logs a skip line and returns.

**Sender.** If `game` or `sender` is null the reason is `missing-context`; log and return. Otherwise search the game's clients (`game.field.game.first_client`, then `game.field.client.next`) first for `game.field.client.player_unit == sender`, then for `game.field.client.unit_kind == game.field.unit.kind(sender)` and `game.field.client.unit_id == game.field.unit.id(sender)`. When no client matches and `subkind != D2rlChatKind` (210, D2RLoader's own value), log `missing-sender` and return.

**Ordinary chat** (client found and `subkind != D2rlChatKind`): build a server chat packet (opcode `game.const.packet_server_chat`) with `kind = game.const.chat_kind_normal`, `language = subkind`, `unit_kind` and `unit_id` of the sender, `style = game.const.chat_style_normal`, `color = game.const.chat_color_player`, `sender` = the client's `game.field.client.name` cut to `game.const.server_chat_sender_max` characters, `text` = the message cut to `game.const.server_chat_text_max` characters; unused bytes are 0. Broadcast it with `game.fn.server_broadcast(game, packet)`. Return.

**D2RL console command** (`subkind == D2rlChatKind`, client possibly absent):
1. Skip leading spaces, `=` and the whitespace characters 9–13. Nothing left: return.
2. The command word runs to the next space, `=` or whitespace character. An empty word: return.
3. If the tail length is `game.const.client_chat_debug_tail_size`, store `game.field.client_chat_tail.first` in `game.var.debug_command_point_a` and `game.field.client_chat_tail.second` in `game.var.debug_command_point_b`.
4. `ctx = game.fn.console_context()`; null: return.
5. `c = core.console.classify_remote(ctx, message, client)`:
   - `NeedsOperator`: if `core.console.is_operator(client)` (false for an absent client), call `game.fn.run_debug_command(game, sender, message, game.var.debug_command_argument)`; else `Reply("Operator permission required.")`.
   - `LocalOnly`: `Reply("Command is local-only.")`. `HostOnly`: `Reply("Host permission required.")`. `OperatorOnly`: `Reply("Operator permission required.")`.
   - `NotCommand`: nothing.

`Reply(text)` runs only when the client was found: a server chat packet with `kind = D2rlChatKind`, `language = 0`, the sender's unit kind and id, `style = game.const.chat_style_notice`, `color = game.const.chat_color_notice`, `sender = "D2RLoader"`, `text` cut to `game.const.server_chat_text_max`, sent to that client with `game.fn.server_send_to_client(client, packet)`.

### 3.3 1013 `ResolveSocialPlayerRecordName`

Null `rec`: log only. Otherwise:
1. If `game.field.roster_record.alt_name` is empty, copy `game.field.roster_record.name` into it, cut to `game.const.roster_alt_name_max` characters, NUL-terminated.
2. Then, if `game.field.roster_record.social_name` is empty, copy the name into it, cut to `game.const.roster_social_name_max` characters, NUL-terminated.

The original is not called. Non-empty fields are never changed.

### 3.4 1015 `DisplayServerChatMessage`

Log the packet. If `HandleServerChat(packet)` handles it, return its result; otherwise forward.

`HandleServerChat(p)` handles only a non-null packet with opcode `game.const.packet_server_chat`:
- **`kind == D2rlChatKind`:** if `text` is non-empty: `core.console.append(text, level)`, where `level` is `color` when it is 1–4, else 1. Handled, result 1. Empty text: not handled.
- **`kind == game.const.chat_kind_normal`** and `unit_kind == game.const.unit_kind_player` and non-empty `text`: let `name = sender` (NUL-terminated). If `text` starts with `name`, `": "` and at least one more character, drop that prefix. An empty remainder: not handled. Compose `line` = (if `name` is non-empty: `game.const.color_escape_name`, `name`, `": "`, `game.const.color_escape_text`) then the remainder, cut to `game.const.chat_line_max` bytes. If `game.fn.chat_data()` is null: log, not handled. Else `PushChatLine(cd, line, game.const.chat_line_max, color)` (§1.8): pushed means handled with result 1; not pushed means not handled.
- Anything else: not handled.

### 3.5 1016 `PushChatEntry`

If `cd` is non-null, set the one-byte `game.field.chat_data.dirty` to 1. Call the original with the export's arguments, except that `channelFlags` is replaced by 0. Afterwards, if `text` is non-null and `game.field.chat_text.length` is non-zero, set `ChatKeepVisible = game.const.chat_keep_visible_frames`.

### 3.6 1017 `DisplayServerSystemMessage`

1. If `packet` is non-null, its `game.field.system_packet.kind` is `game.const.system_kind_reload_a` or `_reload_b`, and `core.reload.restart_active()` is true: return 0 (suppressed; the original is not called).
2. `JoinLeave(packet)` handled: return its result.
3. `SocialFormat(packet)` handled: return its result.
4. `Normalize(packet)`: null result returns 0; otherwise forward with that packet.

Fields: `kind`, `color`, `unit_id`, `first` (identity), all `game.field.system_packet.*`. "Local" means `game.fn.local_player_slot()` is below `game.const.max_players`, the unit `game.fn.local_player_unit(slot)` exists and its `game.field.unit.id` equals `unit_id`.

**`JoinLeave(p)`** applies only when `kind` is `game.const.system_kind_join` or `_leave` and `first == 0`:
- `unit_id == 0`: for a join, handled with result 0 (suppressed); for a leave, not handled.
- Local: handled, result 0.
- `rec = game.fn.find_roster_record(unit_id)` exists: `name = DisplayName(rec)` (with `game.field.roster_record.name` tried before the alt name when the social name is empty). Pick `game.const.string_player_joined` or `_left` by kind, `fmt = game.fn.localized_string(id)`; if `name` and `fmt` are non-empty, `text = format(fmt, name)` cut to `game.const.chat_text_max`; a non-empty text gives handled with `PushChatText(kind, color, unit_id, text)`. Every other outcome with a record: handled, result 0.
- No record: not handled.

**`SocialFormat(p)`** applies only when `kind == game.const.system_kind_social`. `ok = game.fn.social_message_format(p, fmt, argA, argB)` fills a format string and two optional identities (`value`, `present`). `nameA = NameForIdentity(argA)` when `argA.present`, else ""; `nameB` likewise; when the packet's `unit_id` is non-zero, `game.fn.find_roster_record(unit_id)` is tried first for both.
- `fmt` empty: not handled when `ok`, else handled with result 0.
- `argA.present`: needs a non-empty `nameA`. If `argB.present` too, needs a non-empty `nameB` and `text = format(fmt, nameA, nameB)`; else `text = format(fmt, nameA)`.
- `argA` absent: if `argB.present` and `nameB` is non-empty, `text = format(fmt, "", nameB)`; if `argB` is absent and `fmt` contains no `%s`, `text = fmt` cut to `game.const.chat_text_max`.
- A non-empty `text`: handled with `PushChatText(kind, color, unit_id, text)`. Otherwise the `fmt`-empty rule applies.

**`Normalize(p)`** returns `p` itself unless `kind` is join or leave and `first == 0`. Then: local gives null; no roster record for `unit_id` gives `p`; otherwise a copy of the packet whose `first` is `TaggedSlot(unit_id)`.

### 3.7 1018 `FindSocialPlayerRecordByAccountId`

- `IsTagged(identity)`: return `game.fn.find_roster_record(identity mod 2^32)` (may be null).
- `identity` in 1 … 2^32 − 1: return `game.fn.find_roster_record(identity)` if non-null.
- Anything else: null. Account-service lookups are unsupported (§0.1); the original is never called.

### 3.8 1019 `PushClientChatEntry`

The original is not called.
1. Build `text` (capacity `game.const.chat_text_max`): fails when `fmt` is null or its length is 0. `ArgText(arg, s)` is `NameForIdentity(arg.value)` when `arg` is present and that name is non-empty; else the text of `s` when `s.owns` and `s.size` is non-zero; else "". With `fmtText` the text `fmt` points to (or ""):
   - `arg1` and `arg2` both present: `format(fmtText, ArgText(arg1, s1), ArgText(arg2, s2))`; only `arg1` present: `format(fmtText, ArgText(arg1, s1))`; only `arg2` present: `format(fmtText, "", ArgText(arg2, s2))`.
   - Neither present: the first `length` bytes of `fmtText`, cut to the capacity, if it contains no `%s`; else `format(fmtText, "", "")`.
   - Success means a non-empty `text`.
2. Success: `PushChatText(0, color, 0, text)`. Failure: log only.
3. Clear `arg1.present` and `arg2.present` (when non-null).
4. For `s1` and `s2` (when non-null) with `owns` set: if the capacity's bit 63 is clear and `data` is non-null, free `data` with `game.fn.allocator_free(game.fn.default_allocator(), data)`; then clear `owns`.

### 3.9 1020 `HandleClientEndGameCommand`

- `clientId == 0`: forward.
- Otherwise: `core.plugins.forget_client(clientId)`; save `T.current_client`, set it to `clientId`; `r = forward`; `core.tcpenv.forget_client(clientId)`; restore `T.current_client`; return `r`.

### 3.10 1021 `SendServerDisconnectCommandByClientId`

Log the request. If `clientId == T.current_client` (the thread is inside 1020 for this client): send the exit packet (opcode `game.const.packet_server_game_exit`, length `game.const.server_game_exit_size`) to that client with `game.fn.server_send_raw(game.fn.server_instance(), clientId, &span)` (the `Span` of §1.5) and return 1; the original is not called. Otherwise forward.

### 3.11 1022 `BeginActiveGameShutdown`

Log "Active game shutdown requested.". If `!S.server_ending` and `TcpSessionLive()`: unless `LeavePending()`, call `game.fn.client_request_leave()` and set `S.leave_requested` and `S.leave_connection`; return 0 (the original is not called; the server's end-game reply finishes the shutdown). Otherwise `EndRecord("game shutdown started")` and return `RunShutdown(forward)`.

### 3.12 1023 `ReceiveServerEndGame`

1. `EndRecord(LeavePending() ? "leave request completed" : "server ended the game")`.
2. `core.plugins.publish_network_state()`.
3. If `!S.leave_requested`:
   - Set `S.server_ending` and run `r = forward`.
   - Clear `S.connecting`, `S.active`, `S.leave_requested` and `S.leave_connection`. **Keep `S.server_ending` set.**
   - Return `r`.
4. Else: clear `S.leave_requested` and `S.leave_connection`, set `S.server_ending`, and return `RunShutdown(game.fn.orig_BeginActiveGameShutdown)`.

Step 3 keeps `S.server_ending` because the original 1023 does not shut the game down inline. It only selects the end
screen. The real shutdown comes later, through 1022 or 1024. With `S.server_ending` still set, that later call skips
the leave request, takes the `RunShutdown(forward)` branch, runs the original once, and the `ClearTracker()` and the
tcpenv and hostui resets inside `RunShutdown` clear the flag. Clearing it in step 3 would let the later call send a
leave request to a host that has gone and return without shutting down.

### 3.13 1024 `RequestActiveGameShutdown`

If `!S.server_ending` and `TcpSessionLive()`: unless `LeavePending()`, call `game.fn.client_request_leave()` and set `S.leave_requested` and `S.leave_connection`; return 1. Otherwise `EndRecord("game shutdown requested")` and return `RunShutdown(forward)` (32-bit result).

### 3.14 1030 `AddPlayerToGame`

Returns 0 on success or an error code. Log the attempt (client id, or "none" for a null client).

1. Null `client`: go to step 5.
2. `core.plugins.forget_client(client id)`. Null `game`: go to step 5. `sum = core.saves.summary(client)`.
3. **Duplicate name.** `own` = `sum.name` when present and non-empty; else the player's name when non-empty. The player's unit is `game.fn.client_player_unit(client, 0)`: the second argument is an int flag, `0` for a plain lookup and `1` to re-check by unit kind and id, and the core always passes `0`. The unit does not hold the name itself: it is an inline character array at `game.field.player_data.name` in the player data that `game.field.unit.data` of the unit points to, read for at most `game.const.unit_name_max` characters. A unit without player data, or an unbound field, gives an empty name; else `game.field.client.name`. For every other client of the game, its name is taken the same way without a save summary. Names compare equal when they match ASCII case-insensitively up to their terminators. A match: `RejectAdmission(client, ErrDuplicateName)`.
4. **Content tier and level** (only with a save summary):
   - `g = game.field.game.content_tier`. If `sum.content_tier` is set and differs from `g`: a third-tier character rejects `ErrContentTooNew`; a third-tier game rejects `ErrContentRequired`; an expansion game with a classic character rejects `game.const.error_classic_in_expansion`; a classic game with an expansion character rejects `game.const.error_expansion_in_classic`.
   - If `game.field.game.level_base` is not negative, `game.field.game.level_spread` is not `game.const.level_spread_none`, `sum.level` is non-zero and `|level_base − sum.level| > level_spread`: reject `ErrLevelRange`.
5. **Environment.** If `core.tcpenv.admit(client, game)` is false: log "Player admission rejected: environment mismatch."; with a client, `RejectAdmission(client, ErrEnvironment)` and then `core.tcpenv.forget_client(game.fn.client_id(client))`; return `ErrEnvironment`. The forget drops the refused client's record, so a later client that reuses the id starts a fresh handshake.
6. `e = game.fn.orig_AddPlayerToGame(client, game, passthrough1)` (forwarding all three ABI arguments unchanged).
   - `e == 0`: log success; if the client id is non-zero, `core.hosting.player_event(client, joined)`. Return 0.
   - Otherwise log the failure with `EndScreenFor(e)`. With a client: `id = game.fn.client_id(client)`, `SendServerError(id, e)`, `core.tcpenv.forget_client(id)`. Return `e`.

### 3.15 1031 `HandleServerControlPacket`

Null `packet`, null begin, null end, or empty span: return 0. If the first byte is not `game.const.packet_server_error`: forward. Otherwise:
1. `error = game.field.server_error_packet.error` when the span holds at least `game.const.server_error_packet_size` bytes, else 0.
2. `EndRecord("server error received")`; `ClearTracker()`; `core.hostui.reset()`; `core.plugins.publish_network_state()`; `core.tcpenv.reset()`.
3. `screen = EndScreenFor(error)`; log; `game.fn.client_show_end_screen(screen)`. Return 0. The original is not called for this packet.

### 3.16 Wide player-stat packets (1032–1037)

D2RLoader replaces the game's three player common-stat packets with wide forms so that life, mana and stamina keep their full value. Each wide packet is the opcode byte followed by a little-endian bit stream: fields are written in the order given, least significant bit first, each field continuing at the next free bit. The packet length is the number of bytes the stream touches. Every field width is a host constant.

| Form | Opcode | Field order | Capacity |
|---|---|---|---|
| Big | `game.const.packet_stat_big` | life, mana, stamina, lifeRegen, manaRegen, x, y, dx, dy, extra | `game.const.stat_big_capacity_bits` |
| Medium | `game.const.packet_stat_medium` | life, mana, stamina, x, y, dx, dy, extra | `game.const.stat_medium_capacity_bits` |
| Small | `game.const.packet_stat_small` | stamina, x, y, dx, dy | `game.const.stat_small_capacity_bits` |

Widths: `game.const.wide_stat_bits_vital` (life, mana, stamina, extra), `game.const.wide_stat_bits_regen`, `game.const.wide_stat_bits_coord` (x, y), `game.const.wide_stat_bits_delta` (dx, dy). A value is written masked to its width.

**Senders (1035, 1036, 1037).** Build the packet in a zeroed buffer of the capacity. Writing stops if the next field would pass the capacity; then nothing is sent and 0 is returned. Otherwise return `game.fn.client_send(conn, bytes, length)`. In 1037, `x` is masked to the coordinate width.

**Receivers (1032, 1033, 1034).** Do nothing unless `packet` is non-null and starts with the matching opcode. Read the fields in order; stop silently if the next field would pass the capacity. Then `u = game.fn.client_player_unit_by_slot(game.fn.local_player_slot())`; null: do nothing. Otherwise:
- Big and Medium: set base stats `game.const.stat_life`, `stat_mana`, `stat_stamina` to the value times `game.const.stat_fixed_point_scale`, with export 1249 `SetWideUnitStat(u, stat, value, 0)`, taken from the export table at registration (the game's own set-stat entry is a thunk into that export). Big also sets `game.const.stat_life_regen` and `stat_mana_regen` to the plain values.
- Small: sets only `game.const.stat_stamina` (scaled).
- All three: `sx(d)` is `d` when `d` is at most `game.const.signed_delta_limit`, else `d − 2^w` where `w` is the delta width; target sums wrap modulo `game.const.coord_wrap`. Call `game.fn.unit_set_path_target(u, x, y, 0, x + sx(dx), y + sy(dy))`.
- Big and Medium: if `life != 0` and `game.fn.unit_mode(u) == game.const.player_mode_dead`, call `game.fn.unit_set_mode(u, game.const.player_mode_revive)` and `game.fn.unit_refresh(u)`. Then `game.fn.unit_set_extra(u, extra + game.const.stat_extra_bias)`.

### 3.17 1107 `SendActiveGameSessionPacket`

- `session` null, or its `game.field.session.kind` is not `game.const.session_kind_tcpip`: forward.
- `packet` null, its begin null, or `end <= begin`: forward.
- First byte is `game.const.client_opcode_ping` or `game.const.client_opcode_init`: forward.
- First byte is `game.const.client_opcode_handshake`: if `core.tcpenv.deliver_client_manifest()` is false, `AbortTcpSession()` and return 0.
- Then `core.tcpenv.classify_outgoing(packet)`: `Forward` → forward; `Queued` → return 0; `NoSession` or `Overflow` → `AbortTcpSession()`, return 0.

`AbortTcpSession()`: `ClearTracker()`; `core.hostui.reset()`; `core.plugins.publish_network_state()`; `core.tcpenv.reset()`; `game.fn.client_show_end_screen(game.const.end_screen_environment)`.

### 3.18 1110 `UpdateClientsAndAutosave`

`core.plugins.server_game_tick(game)`; forward; `core.hosting.sync_players(game)`.

### 3.19 1112 `NotifyServerListenerReady`

Log the bound port. `r = forward`; `core.portmap.listener_ready(boundPort)`; `core.hosting.listener_ready(boundPort)`; store `Listener = {Ready, boundPort, 0, generation + 1}`; return `r`. `core.hosting.listener_ready` records the port locally; it starts no directory registration (§0.1).

**Listener state export.** The group exports `extern "C" int32_t ol_compat_tcpip_listener_state(uint16_t* port, int32_t* error, uint32_t* generation)`:

- It returns `Listener.state`: 0 `Idle`, 1 `Ready`, 2 `Failed`.
- It writes the port, error and generation through every non-null pointer.
- One call reads one consistent record. 1112 and 1113 publish the whole record at once (one lock, or one atomic
  64-bit word), so a reader never sees a new state with an old generation.
- It is callable from any thread.

The host publishes it to the core as `core.fn.tcpip_listener_state`, with the same signature. The core's host UI
records the generation before launching a host. A `Failed` state with a newer generation is that launch's bind
failure.

### 3.20 1113 `NotifyServerListenerFailed`

Log the error text (`"<no error text>"` for a null `error`, "" for a null text). `r = forward`; then `core.hosting.stop()`, `core.hostlaunch.stop_and_clear()`, `core.tcpenv.reset()`, `core.portmap.invalidate()`; then store `Listener = {Failed, 0, code, generation + 1}`; return `r`.

`code` is the `int32_t` at `game.field.listener_error.code` of a non-null `error`. It is 0 when `error` is null or the
field is unbound. 0 means "the game gave no code", and the UI shows the failure without a number. The field's layout
is still to be confirmed against the game. It is not in the required list.

### 3.21 1114 `StopServerPacketQueueManager`

Log "Stopping the server packet queue and listener.". `core.hosting.stop()`, `core.hostlaunch.stop_and_clear()`, `core.portmap.release()`, then forward.

### 3.22 1121 `ToggleServerOverlay`

The original is not called. If `core.debug.mod_disabled_debug()`: return false. If `game.var.server_overlay_visible` is bound and `game.var.server_overlay_locked` is false: flip the overlay flag (non-zero becomes 0, 0 becomes 1) and return true when it is now 1. Otherwise return false.

### 3.23 1134 `SendClientGameplayPacket`

`void SendClientGameplayPacket(const uint8_t *packet, uint32_t size)`. It returns nothing, like the game routine it replaces.

Do nothing unless `packet` is non-null and `size >= 1`, and either `size <= game.const.packet_single_max` or the packet is a valid large packet: `size < game.const.packet_large_limit`, its opcode is in `game.const.large_packet_opcodes`, and `size` equals the length that opcode's header declares (`game.fn.declared_packet_length(packet)`).

1. `frame = game.fn.client_frame()`. If `frame` equals the frame in `LastSent`, the packet is byte-identical to `LastSent`, and the opcode is not `game.const.client_opcode_never_dedupe`: return (duplicate dropped).
2. Store the packet and `frame` in `LastSent`. `game.fn.before_client_send(opcode)`.
3. `size <= game.const.packet_single_max`: `game.fn.client_send_packet(packet, size)`.
4. Larger: if the opcode is below `game.const.client_opcode_sync_limit` and `game.fn.client_sync_value(&v)` succeeds, send the sync packet (opcode `game.const.client_opcode_sync`, `game.field.sync_packet.value = v`, length `game.const.sync_packet_size`) through export 1107 with `game.var.active_session`. Then `core.channel.send_large_gameplay_packet(packet)`; a failure logs "Large gameplay packet could not be sent safely.".
5. `game.fn.after_client_send(opcode, size)`.

### 3.24 1143 `ProcessTcpSocketPendingReadsSynchronized`

1. Null `cb`: return 0.
2. `w = Lookup(cb)`; none: return 0 (the original is not called).
3. Lock `w`; an expired owner: return 0.
4. If the owner is null or its `game.field.tcp_socket.read_anchor` address differs from `game.field.socket_callback.target` of `cb`: release and return 0.
5. Enter the owner's `game.field.tcp_socket.lock`, `r = forward`, leave the lock, release the owner, return `r`.

### 3.25 1148 `DestroyTcpSocketPendingReadCallbackRetained`

`Erase(cb)` (no entry: nothing), then forward.

### 3.26 1149 `MoveTcpSocketPendingReadCallbackRetained`

1. `r = forward`. If `dst` is null return `r`; if `r` is 0 return 0.
2. `src` null: clear `game.field.socket_callback.target` of `dst`; return `r`.
3. `src == dst`: if `Lookup(src)` exists return `r`; else go to step 5.
4. `src != dst`: if `Lookup(src)` exists: `Store(dst, it)`, `Erase(src)`, return `r` (one registry critical section).
5. `w = ResolveFromCallback(src)`; if none, or `Store(dst, w)` fails: clear `dst`'s target. Return `r`.

### 3.27 1150 `CopyTcpSocketPendingReadCallbackRetained`

`r = forward`. If `dst` is null return `r`; if `r` is 0 return 0. `w = ResolveFromCallback(src)`; if none, or `Store(dst, w)` fails, clear `dst`'s target. Return `r`. The source entry is kept.

### 3.28 1357 `RemoveClientFromGame`

If `clientId != 0`: `c = game.fn.find_client(clientId)`; when `c` is non-null, `game.field.client.game` of `c` is `game`, `game.field.client.player_unit` is non-null and `core.tcpenv.is_admitted(c)`: `core.hosting.player_event(c, left)`. Then forward.

### 3.29 1358 `ResetPacketStreamParser`

If `reader` is non-null, `game.field.packet_reader.state == game.const.reader_state_stopping` and `game.field.packet_reader.pending == 0`, and the current thread has an active read record for `reader` (`core.packets.thread_record(reader)`): `core.packets.log_reader_stop(record)` (diagnostic only). Then forward with `reader` and return the original's `bool` unchanged: one game site tests it in `al`. When the original is not bound the export returns `false`.

## 4. Coverage

34 of 34 exports are specified: 1001, 1012, 1013, 1015–1024, 1030–1037, 1107, 1110, 1112–1114, 1121, 1134, 1143, 1148–1150, 1357, 1358.

## 5. Binding registry entries needed (neutral names)

| Name | Kind | Meaning |
|---|---|---|
| `game.fn.orig_<export>` | functions | the original game function each forwarding export replaces |
| `game.var.active_session`, `game.field.session.kind`, `.connection`, `game.const.session_kind_tcpip`, `game.fn.net_client_session_status` (`int32_t ()`, 2 = connected) | global, fields, constant, function | active game session |
| `game.field.listener_error.code` | field (optional) | the error code a failed listener reports (§3.20) |
| `game.fn.client_request_leave`, `client_show_end_screen` | functions | client leave and end screen |
| `game.const.end_screen_duplicate_name`, `_content_too_new`, `_content_required`, `_environment`, `_level_range`, `end_screen_generic`, `error_end_screen_map` | constants | end screens |
| `game.const.error_classic_in_expansion`, `error_expansion_in_classic` | constants | game admission errors |
| `game.fn.server_instance`, `server_send_raw` (`(server, int32 clientId, const Span* data)`), `server_send_to_client`, `server_broadcast` | functions | server sends |
| `game.const.packet_server_error`, `server_error_packet_size`, `game.field.server_error_packet.error`, `game.const.packet_server_game_exit`, `server_game_exit_size` | constants, field | server error and exit packets |
| `game.const.packet_client_chat`, `client_chat_min_size`, `client_chat_header_size`, `client_chat_tail_prefix_bits`, `client_chat_debug_tail_size`; `game.field.client_chat_packet.kind`, `.subkind`; `game.field.client_chat_tail.first`, `.second` | constants, fields | client chat packet |
| `game.const.packet_server_chat`, `server_chat_sender_max`, `server_chat_text_max`; `game.field.server_chat_packet.kind`, `.language`, `.unit_kind`, `.unit_id`, `.style`, `.color`, `.sender`, `.text` | constants, fields | server chat packet |
| `game.const.chat_kind_normal`, `chat_style_normal`, `chat_style_notice`, `chat_color_player`, `chat_color_notice`, `color_escape_name`, `color_escape_text`, `chat_line_max`, `chat_text_max`, `chat_keep_visible_frames` | constants | chat presentation |
| `game.fn.chat_data`, `game.field.chat_data.dirty`, `game.field.chat_text.length`, `game.field.chat_arg.value`, `.present`, `game.field.owned_string.owns`, `game.fn.default_allocator`, `allocator_free` | functions, fields | chat entries and owned strings |
| `game.var.debug_command_point_a`, `debug_command_point_b`, `debug_command_argument`, `game.fn.console_context`, `run_debug_command` | globals, functions | remote console commands |
| `game.field.system_packet.kind`, `.color`, `.unit_id`, `.first`; `game.const.system_kind_join`, `_leave`, `_social`, `_reload_a`, `_reload_b`, `string_player_joined`, `string_player_left` | fields, constants | system messages |
| `game.fn.find_roster_record`, `social_display_name`, `social_message_format`, `localized_string`; `game.field.roster_record.name`, `.alt_name`, `.social_name`; `game.const.roster_alt_name_max`, `roster_social_name_max` | functions, fields, constants | roster records |
| `game.fn.local_player_slot`, `local_player_unit`, `client_player_unit_by_slot`, `game.const.max_players` | functions, constant | local player |
| `game.field.game.first_client`, `.content_tier`, `.level_base`, `.level_spread`; `game.const.level_spread_none`, `content_tier_classic`, `content_tier_expansion`, `content_tier_third` | fields, constants | game admission settings |
| `game.field.client.next`, `.player_unit`, `.unit_kind`, `.unit_id`, `.name`, `.game`; `game.fn.client_id`, `client_player_unit` (`(client, int32 flag)`), `find_client` | fields, functions | clients |
| `game.field.unit.kind`, `.id`, `.data`; `game.field.player_data.name`; `game.const.unit_name_max`, `unit_kind_player` | fields, constants | units and player data |
| `game.const.packet_stat_big`, `_medium`, `_small`, `stat_big_capacity_bits`, `stat_medium_capacity_bits`, `stat_small_capacity_bits`, `wide_stat_bits_vital`, `_regen`, `_coord`, `_delta`, `signed_delta_limit`, `coord_wrap`, `stat_extra_bias`, `stat_fixed_point_scale` | constants | wide stat packets |
| `game.const.stat_life`, `stat_mana`, `stat_stamina`, `stat_life_regen`, `stat_mana_regen`, `player_mode_dead`, `player_mode_revive` | constants | stats and modes |
| `game.fn.client_send`, `unit_set_path_target`, `unit_mode`, `unit_set_mode`, `unit_refresh`, `unit_set_extra` | functions | stat packet effects |
| `game.const.client_opcode_ping`, `_init`, `_handshake`, `_sync`, `_never_dedupe`, `client_opcode_sync_limit`, `sync_packet_size`, `game.field.sync_packet.value` | constants, field | client session packets |
| `game.const.packet_single_max`, `packet_large_limit`, `large_packet_opcodes`; `game.fn.declared_packet_length`, `client_frame`, `before_client_send`, `after_client_send`, `client_send_packet`, `client_sync_value` | constants, functions | gameplay packet send |
| `game.var.server_overlay_visible`, `server_overlay_locked` | globals | server overlay |
| `game.field.socket_callback.target`, `game.fn.socket_from_callback_target`, `game.field.tcp_socket.self_weak`, `.read_anchor`, `.lock` | fields, function | TCP socket callbacks |
| `game.field.packet_reader.state`, `.pending`, `game.const.reader_state_stopping` | fields, constant | packet reader |

`core.reload.restart_active()` (true while a data-table reload restarts the offline game) and `core.packets.thread_record` / `log_reader_stop` are further core interfaces with the same stand-in rule as §0.3.

## 6. Synthetic behaviour test vectors

All inputs are synthetic fakegame objects and scripted `core.*` stand-ins. Every fake constant has a distinct arbitrary value. Unless a row says otherwise, the test manifest uses these fake values: widths vital 24, regen 6, coord 12, delta 8; capacities big 256, medium 256, small 128 bits; `signed_delta_limit` 128; `coord_wrap` 4096; `stat_fixed_point_scale` 100; `stat_extra_bias` 7; `chat_keep_visible_frames` 1200.

| ID | Export | Input | Expected |
|---|---|---|---|
| V-1001-1 | `ProcessReauthentication` | — | true; no calls |
| V-1012-1 | `HandleClientChatMessage` | valid packet, subkind 1, message "hi", sender client name "Ann" | one broadcast: kind normal, language 1, sender "Ann", text "hi"; returns 0 |
| V-1012-2 | `HandleClientChatMessage` | message empty | no broadcast, no send |
| V-1012-3 | `HandleClientChatMessage` | tail length byte off by one from size | invalid; no calls |
| V-1012-4 | `HandleClientChatMessage` | no matching client, subkind 1 | no calls |
| V-1012-5 | `HandleClientChatMessage` | subkind 210, "  spawn x", classify `NeedsOperator`, client id 0 | `run_debug_command` called once |
| V-1012-6 | `HandleClientChatMessage` | as V-1012-5, client id 3, not operator | one reply to client 3, sender "D2RLoader", text "Operator permission required." |
| V-1012-7 | `HandleClientChatMessage` | subkind 210, classify `LocalOnly` | reply "Command is local-only." |
| V-1012-8 | `HandleClientChatMessage` | subkind 210, message "   " | no calls |
| V-1012-9 | `HandleClientChatMessage` | subkind 210, debug tail (first 5, second 9) | point a = 5, point b = 9 |
| V-1012-10 | `HandleClientChatMessage` | message of 300 characters | broadcast text cut to `server_chat_text_max` |
| V-1013-1 | `ResolveSocialPlayerRecordName` | name "Bob", alt "", social "" | alt "Bob", social "Bob" |
| V-1013-2 | `ResolveSocialPlayerRecordName` | name "Bob", alt "X", social "Y" | unchanged |
| V-1013-3 | `ResolveSocialPlayerRecordName` | null | no change, no crash |
| V-1015-1 | `DisplayServerChatMessage` | server chat, kind 210, text "done", color 4 | console gets ("done", 4); returns 1; original not called |
| V-1015-2 | `DisplayServerChatMessage` | kind 210, color 9 | console level 1 |
| V-1015-3 | `DisplayServerChatMessage` | kind normal, player, sender "Ann", text "Ann: hello" | pushed line = name escape, "Ann", ": ", text escape, "hello" |
| V-1015-4 | `DisplayServerChatMessage` | kind normal, text "Ann: " | not handled; original called |
| V-1015-5 | `DisplayServerChatMessage` | other opcode | original called |
| V-1016-1 | `PushChatEntry` | cd non-null, channelFlags = 7, text length 3 | dirty 1; original receives channelFlags = 0; `ChatKeepVisible` 1200 |
| V-1016-2 | `PushChatEntry` | text length 0 | `ChatKeepVisible` unchanged |
| V-1017-1 | `DisplayServerSystemMessage` | kind reload_a, restart active | 0; original not called |
| V-1017-2 | `DisplayServerSystemMessage` | join, first 0, unit 12, record name "Cid", joined string "%s joined" | pushed "Cid joined" |
| V-1017-3 | `DisplayServerSystemMessage` | join, unit = local player unit | 0; nothing pushed |
| V-1017-4 | `DisplayServerSystemMessage` | leave, unit 12, no record | original called with the same packet |
| V-1017-5 | `DisplayServerSystemMessage` | social, fmt "%s waves", argA tagged 12 present, record "Cid" | pushed "Cid waves" |
| V-1017-6 | `DisplayServerSystemMessage` | social, fmt empty, format call returned true | original called |
| V-1017-7 | `DisplayServerSystemMessage` | social, fmt empty, format call returned false | 0; nothing pushed |
| V-1018-1 | `FindSocialPlayerRecordByAccountId` | `TaggedSlot(5)`, record for 5 | that record |
| V-1018-2 | `FindSocialPlayerRecordByAccountId` | 5, record exists | that record |
| V-1018-3 | `FindSocialPlayerRecordByAccountId` | 0; 2^32; 2^40 + 5 | null; original never called |
| V-1019-1 | `PushClientChatEntry` | fmt "%s left", arg1 present tagged 4 (record "Dee") | pushed "Dee left"; arg1.present cleared |
| V-1019-2 | `PushClientChatEntry` | fmt "plain", no args | pushed "plain" |
| V-1019-3 | `PushClientChatEntry` | fmt length 0, s1 owns data | nothing pushed; s1 freed once, owns cleared |
| V-1020-1 | `HandleClientEndGameCommand` | client 4 | plugins forget 4; original sees `T.current_client` 4; tcpenv forget 4; afterwards `T.current_client` restored |
| V-1020-2 | `HandleClientEndGameCommand` | client 0 | original only |
| V-1021-1 | `SendServerDisconnectCommandByClientId` | inside V-1020-1, client 4 | exit packet to 4; returns 1; original not called |
| V-1021-2 | `SendServerDisconnectCommandByClientId` | client 5, not current | original called |
| V-1022-1 | `BeginActiveGameShutdown` | TCP/IP live, not leaving | leave requested once; returns 0; original not called |
| V-1022-2 | `BeginActiveGameShutdown` | V-1022-1 state again | no second leave request; 0 |
| V-1022-3 | `BeginActiveGameShutdown` | not TCP/IP, `S.active` | record_end("game shutdown started"); original once; publish called twice; tcpenv reset and hostui reset once; flags clear |
| V-1023-1 | `ReceiveServerEndGame` | `S.active`, no leave | record_end("server ended the game"); original once; flags clear |
| V-1023-2 | `ReceiveServerEndGame` | `S.active`, leave requested | record_end("leave request completed"); original of 1022 runs inside `RunShutdown` |
| V-1023-3 | `ReceiveServerEndGame` then `BeginActiveGameShutdown` | `S.active`, no leave, TCP/IP live | 1023: original once, `S.server_ending` still set; 1022: no leave request, original once, tcpenv and hostui reset once, flags clear |
| V-1022-4 | `BeginActiveGameShutdown` | TCP/IP, connection set, session status 1 | not live: record_end("game shutdown started"); original once; no leave request |
| V-1022-5 | `BeginActiveGameShutdown` | leave requested for connection A, current connection B, live | stale flag cleared; one new leave request; returns 0 |
| V-1024-1 | `RequestActiveGameShutdown` | TCP/IP live | leave requested; returns 1 |
| V-1030-1 | `AddPlayerToGame` | save name "Eve", other client "eve" | `ErrDuplicateName` returned and sent; original not called |
| V-1030-2 | `AddPlayerToGame` | third-tier save, expansion game | `ErrContentTooNew` |
| V-1030-3 | `AddPlayerToGame` | expansion save, third-tier game | `ErrContentRequired` |
| V-1030-4 | `AddPlayerToGame` | level base 30, spread 5, save level 40 | `ErrLevelRange` |
| V-1030-5 | `AddPlayerToGame` | admit false | `ErrEnvironment` |
| V-1030-8 | `AddPlayerToGame` | admit false, client id 3 | `ErrEnvironment` sent to 3; then tcpenv forget 3; original not called |
| V-1030-6 | `AddPlayerToGame` | all checks pass, original 0, client id 2 | 0; player_event(joined) |
| V-1030-7 | `AddPlayerToGame` | original returns 17 | 17; server error 17 sent; tcpenv forget |
| V-1031-1 | `HandleServerControlPacket` | server error packet, error 61956 | end screen `end_screen_environment`; original not called; flags clear; tcpenv reset once |
| V-1031-2 | `HandleServerControlPacket` | error packet shorter than its size | error 0 → mapped through the map / generic |
| V-1031-3 | `HandleServerControlPacket` | other opcode | original called |
| V-1031-4 | `HandleServerControlPacket` | empty span | 0; no calls |
| V-1035-1 | `SendPlayerCommonStatChangeBig` | life 1, mana 2, stamina 3, regen 4 and 5, x 6, y 7, dx 8, dy 9, extra 10 | one send of 20 bytes; reading it back with V-1032 rules yields the same fields |
| V-1036-1 | `SendPlayerCommonStatChangeMedium` | any fields | one send of 18 bytes |
| V-1037-1 | `SendPlayerCommonStatChangeSmall` | x 70000 | coordinate written masked (368); one send of 9 bytes |
| V-1032-1 | `ReceivePlayerCommonStatChangeBig` | packet from V-1035-1 | life 100, mana 200, stamina 300, regens 4 and 5; path target (6, 7, 0, 14, 16); extra set to 17 |
| V-1032-2 | `ReceivePlayerCommonStatChangeBig` | dx 200 | target x = (x − 56) mod 4096 |
| V-1032-3 | `ReceivePlayerCommonStatChangeBig` | dx 128 | target x = x + 128 |
| V-1032-4 | `ReceivePlayerCommonStatChangeBig` | life 5, unit mode dead | mode set to revive, refresh called |
| V-1032-5 | `ReceivePlayerCommonStatChangeBig` | wrong opcode; no local unit | no effect |
| V-1034-1 | `ReceivePlayerCommonStatChangeSmall` | stamina 9 | only stamina set (900); path target set |
| V-1107-1 | `SendActiveGameSessionPacket` | session kind not TCP/IP | original |
| V-1107-2 | `SendActiveGameSessionPacket` | TCP/IP, ping opcode | original |
| V-1107-3 | `SendActiveGameSessionPacket` | TCP/IP, classify `Queued` | 0; original not called |
| V-1107-4 | `SendActiveGameSessionPacket` | TCP/IP, handshake, delivery fails | end screen environment; 0 |
| V-1107-5 | `SendActiveGameSessionPacket` | TCP/IP, classify `Overflow` | end screen environment; tcpenv reset |
| V-1110-1 | `UpdateClientsAndAutosave` | game G | plugin tick(G), original(G), sync_players(G), in order |
| V-1112-1 | `NotifyServerListenerReady` | port 4000 | original first; portmap and hosting receive 4000; nothing sent; listener state `Ready`, port 4000, generation 1 |
| V-1113-1 | `NotifyServerListenerFailed` | null error | original; hosting stop, hostlaunch clear, tcpenv reset, portmap invalidate, in order |
| V-1113-2 | `NotifyServerListenerFailed` | after V-1112-1, error with code 10048 | listener state `Failed`, port 0, error 10048, generation 2 |
| V-1114-1 | `StopServerPacketQueueManager` | manager M | hosting stop, hostlaunch clear, portmap release, then original(M) |
| V-1121-1 | `ToggleServerOverlay` | debug disabled by mod | false; flag unchanged |
| V-1121-2 | `ToggleServerOverlay` | flag 0, unlocked | flag 1; true |
| V-1121-3 | `ToggleServerOverlay` | flag 1, unlocked | flag 0; false |
| V-1121-4 | `ToggleServerOverlay` | locked | false; unchanged |
| V-1134-1 | `SendClientGameplayPacket` | 10-byte packet, frame 3, twice | sent once |
| V-1134-2 | `SendClientGameplayPacket` | never-dedupe opcode, twice in frame 3 | sent twice |
| V-1134-3 | `SendClientGameplayPacket` | same packet, frame 4 | sent again |
| V-1134-4 | `SendClientGameplayPacket` | valid large packet, opcode below sync limit, sync value 7 | sync packet through 1107, then the channel send |
| V-1134-5 | `SendClientGameplayPacket` | size 0; null packet; large with a wrong declared length | nothing |
| V-1143-1 | `ProcessTcpSocketPendingReadsSynchronized` | unregistered callback | 0; original not called |
| V-1143-2 | `ProcessTcpSocketPendingReadsSynchronized` | registered, owner alive, anchor matches | lock entered, original called, lock left; its result returned |
| V-1143-3 | `ProcessTcpSocketPendingReadsSynchronized` | registered, owner expired | 0 |
| V-1150-1 | `CopyTcpSocketPendingReadCallbackRetained` | src derivable from its target | dst registered with the same owner; src entry unchanged |
| V-1150-2 | `CopyTcpSocketPendingReadCallbackRetained` | src owner expired | dst target cleared |
| V-1149-1 | `MoveTcpSocketPendingReadCallbackRetained` | src registered | dst registered, src entry erased |
| V-1149-2 | `MoveTcpSocketPendingReadCallbackRetained` | src null | dst target cleared |
| V-1149-3 | `MoveTcpSocketPendingReadCallbackRetained` | original returns 0 | 0; registry unchanged |
| V-1148-1 | `DestroyTcpSocketPendingReadCallbackRetained` | registered cb | entry erased, then original |
| V-1357-1 | `RemoveClientFromGame` | client 3 of this game, admitted | player_event(left), then original |
| V-1357-2 | `RemoveClientFromGame` | client 3 of another game | original only |
| V-1358-1 | `ResetPacketStreamParser` | reader stopping, nothing pending, thread record present | diagnostic logged; original(reader), its true returned |
| V-1358-2 | `ResetPacketStreamParser` | null reader | original(null) only, its true returned |
| V-1358-3 | `ResetPacketStreamParser` | original returns false | false |
