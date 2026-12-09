# services/chat

`OL_SERVICE_CHAT` (1300) from `<openloader/client/chat.h>`, gap IDs CH-01..CH-08. The service runs on top of
the host's `ol_chat_backend` (`<openloader/host/backend/chat.h>`). It is host-neutral: there are no Windows
headers and no game knowledge in it.

The core keeps plugin ownership, handles, the filter and item-link priority chains, slash commands, tabs and the
history. The host reports what happens at its decision points through `ol_chat_core_hooks` (`message`,
`inputState`, `itemLink`, `command`). The host only sees plain ids and merged decisions.

| Gap | Where |
|---|---|
| CH-01 | `postLine`: a local line. It is filed in the main log history as `OL_CHAT_CH_PLUGIN` and never sent. |
| CH-02 | `sendPlayerLine` (GAME thread, only in a process that runs the game). The core fills `{0}..{7}` in the template from `Config::playerString`. Lines wait while `SetPlayerInSpeech(id, true)`, up to 64 per player. |
| CH-03 | `addFilter`: lower priority runs first, and ties run in registration order. `CONSUME` drops the line. `HANDLED` replaces the text, and an empty rewrite counts as `CONSUME`. Any other value counts as `PASS` and logs one line. |
| CH-04 | `addTab`, `appendToTab`, `enumHistory` and `getHistoryText`. A tab name is unique and starts with the plugin id. Lines are filed by `channelMask` or by `match` returning `HANDLED`. |
| CH-05 | `getInputState` and `OL_EVENT_CHAT_INPUT`. |
| CH-06 | `insertItemLink`, the item-link listener chain and `showItemLinkTooltip`. |
| CH-07 | `registerCommand`. A stock name returns `OL_ERR_CONFLICT` unless `OL_CHAT_CMD_OVERRIDE_STOCK` is set. `PASS` lets the stock command run. |
| CH-08 | `send` goes through the game's chat path. The outgoing filters see the line at the host's `message` decision point, exactly like a line the player typed. |

Rules this service applies:

- **Re-entrancy.** No lock is held while a plugin callback or a backend slot runs. A filter may send, remove
  itself or add hooks. A filter that keeps re-sending is stopped at `kMaxDepth` (4) nested decision points, and
  that `send` returns `OL_ERR_LIMIT`.
- **History.** The main log keeps 1 000 lines. A tab keeps `historyLines` lines: 200 when the field is 0, and at
  most 10 000. `enumHistory` follows the array copy-out rule. Entries come oldest first, starting at index 0, so
  an entry's position is its `getHistoryText` index. Text longer than 511 bytes is cut on a UTF-8 boundary and
  ends with `...`. A plugin reads only the main log and its own tabs.
- **Active hooks.** Bit 0 (`message`) is always on, because the main log history needs every line. Bit 1
  (`itemLink`) is on only while a listener exists, and bit 2 (`command`) only while a command exists.
- **Unload.** `OnPluginUnload` removes the plugin's filters, listeners, commands and tabs, newest first.

Tests: `tests/contract/chat/`. The test host is the fakegame chat site in `tests/fakegame/sites/chat/`.
