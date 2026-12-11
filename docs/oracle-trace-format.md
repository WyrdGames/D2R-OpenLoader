# Oracle trace format v1 (seam between shim, record scripts, replay harness)

Our own format. It holds no Blizzard data itself; a *recorded trace* does
(addresses, bytes, build ids), so traces live only in a private run directory
outside this repository and are never committed. The replay harness
([tests/oracle](../tests/oracle/README.md)) reads a run directory from `ORACLE_TRACE`.

One run directory: `<private oracle dir>/runs/<UTC stamp>/`

```text
trace.jsonl[.zst]   one JSON object per line, written by the shim
marks.jsonl         phase marks written by the record script (same "mark" record shape)
counts.json         per-ordinal per-thread call totals (written by the shim at exit, also periodically)
run.json            run metadata from the record script (game dir hash, snapshot verify result, cmdline)
```

Timestamps: "t" = QueryPerformanceCounter converted to ns since shim load; the shim
writes one {"k":"clock","t":..,"unix_ns":..} line at start so marks.jsonl (written on the
Linux side with unix ns as "unix_ns") can be merged.

Records (field "k" = kind):

```text
  {"k":"header","v":1,"shim":"<version>","core_sha256":"..","core_size":N,
   "exports":[{"ord":N,"rva":"0x..","exec":true|false}, ...], "pid":N}
  {"k":"clock","t":0,"unix_ns":N}
  {"k":"call","seq":N,"tid":N,"depth":D,"ord":N,"t":N,
   "a":["0x..","0x..","0x..","0x.."],      rcx rdx r8 r9, always
   "s":["0x..", ...],                       stack args 5..14 (10 slots), always (raw; callee decides meaning)
   "x":["0x..", ...],                       xmm0..3 low 64 bits, always
   "in":{"<argIndex>":{"p":"0x..","n":N,"hex":".."}}   optional: pre-call bytes for known-size pointer args
   "hidden":{"<reg>":{"p":"0x..","n":N,"hex":".."}}    optional: pre-call bytes for hidden callee-saved register inputs
   "sub":[{"p":"0x..","n":N,"hex":".."}, ...]          optional: depth-1 secondary pointer dumps chased from struct args
   "ret_addr":"0x.."}                       caller return address (for grouping call sites)
  {"k":"ret","seq":N,"tid":N,"ord":N,"t":N,"rax":"0x..","x0":"0x..",
   "out":{"<argIndex>":{"p":"0x..","n":N,"hex":".."}}, optional: post-call bytes of same args
   "hidden_out":{"<reg>":{"p":"0x..","n":N,"hex":".."}}, optional: post-call bytes for hidden register inputs
   "sub_out":[{"p":"0x..","n":N,"hex":".."}, ...]}     optional: post-call depth-1 secondary pointer dumps
  {"k":"mark","t":N | "unix_ns":N,"phase":"boot|title|charselect|create|ingame|act1walk|save|exit","note":".."}
  {"k":"drop","ord":N,"tid":N,"since_seq":N,"count":N}   calls not written in full because of the cap
  {"k":"cb","seq":N,"tid":N,"note":".."}                  optional: shim-detected reentry / callback
```

Rules:
- seq is global (atomic), monotonically increasing per call; ret shares the call's seq.
- depth = per-thread nesting of shim calls (core calling back into the game which calls the core again).
- argIndex: 0..3 = a[], 4..13 = s[].
- Cap: each ordinal is written in full for its first ORACLE_CAP calls (default 5000, env
  ORACLE_CAP, 0 = unlimited); later calls only bump counts.json and emit a periodic "drop" line.
- Data exports (non-executable RVA) are forwarded as data, never thunked; header lists them with exec:false.
- Signature/size table (which args are pointers and how many bytes to dump) comes from OUR open
  compat core headers (D2R-OpenLoader compat/d2rcore/include), never from the original core. Unknown
  ordinals: raw registers only, no derefs. Every deref must be guarded (IsBadReadPtr-free:
  use VirtualQuery or SEH) so the shim never faults the game.
