# D2RCore compatibility spec — Fallback to the original

This rule applies to every group in `compat/d2rcore/`. It says what an export that wraps a game routine does when
something its own behaviour needs is missing. Where a group spec says otherwise, this spec wins. Examples are the
stash spec's §0 rule that returns 0 when the original itself is missing, and the neutral values the noname spec
returns from unbound slots. Those group sections now say so; the rest of the group lines change as their exports move to this rule.

## 1. The rule

A wrapper export that cannot do its own work does exactly what the game would have done without it: it calls the
original with the same arguments and returns the original's result. It never returns a made-up value (0, null,
false) in place of the original. It never calls the original without context the original needs. It never reaches
an unbound binding first.

Two other rules stay in force:

- **Missing original.** The original itself is never missing at run time. It is a required binding (§6), so the host
  refuses to attach when it is unbound. This is fail closed, outside gameplay.
- **Faults.** A fault is something that went wrong while code ran: a C++ exception, or an access violation. It follows
  the fault ruling (§7). In gameplay, the process ends with a local crash dump and nothing is sent. Outside gameplay,
  the faulting behaviour is switched off and the export calls the original from then on.

## 2. Terms

- **Original.** The game routine that the patched call site, or patched pointer, would have reached without the
  compat core. It is bound as `game.slot.*`, `game.fn.orig_*` or `game.fn.original_*`. A group spec can also name a
  plain `game.fn.*` binding as an export's original, as the noname startup-stage forwards do.
- **Wrapper.** An export that calls its original on at least one path. An export with no original is not a wrapper,
  whether it is a placeholder or a full reimplementation. Register-adapter stubs that forward to an original are
  wrappers (noname §13).
- **Added behaviour.** Everything a wrapper does apart from calling its original. It can run before the call
  (pre-processing, or a path that replaces the call) or after it (post-processing).
- **Need.** Anything the added behaviour uses: a binding of any kind (`game.fn`, `game.var`, `game.field`,
  `game.const`, `game.slot`, `svc.*`, `core.*`), a pointer it dereferences, or a precondition (§3).
- **Reference core.** D2RCore, the core whose export table the compat core reproduces. "As the reference does" means
  the same observable result for the same inputs.

## 3. What counts as missing

A need is **missing** when any of these holds:

1. **Unbound binding.** The binding is absent, bound with another kind, or a null function or variable. Check the
   binding itself with `ol_cr_bindings_is_bound` or `ol::cr::Field::bound`. Do not infer it from a null result: the
   idiom `fn ? fn(x) : nullptr` treats "unbound" and "the game returned null" as the same thing, and a wrapper must
   not use it on a path that decides whether the original runs.
2. **Null pointer from our side.** The added behaviour would dereference a pointer that is null because of the
   compat core. Examples: a helper whose binding is unbound, a service that answered "unavailable", or a value that
   only exists once a binding resolves.
3. **Precondition the export cannot check.** The added behaviour would make a call or read whose shape is not
   verified:
   - a binding whose prototype the group spec marks unverified;
   - a field whose width or type is unverified;
   - a call that the reference makes with a register it never wrote. This is a hidden input (§4.3), and our code
     must reproduce it. Until the group spec states that input, the call counts as missing.

**Game state is not missing.** When the reference itself checks a condition and takes a branch, that branch is
behaviour, and the wrapper matches it exactly, even when the branch returns 0 without calling the original.
Examples:

- the herald export (1085) returns 0 for a null missile or a missile with no record, as the reference does;
- the bind-demon start export (1079) returns 0 when the skill record is absent, as the reference does.

For each null check in the added behaviour, the group spec states which kind it is. The default is "missing".

**A fault is not missing.** See §7.

## 4. How to fall back

### 4.1 Decide before acting

A wrapper checks every need of a path before the first side effect on that path. A side effect is:

- a write to game memory;
- a call to a game function that changes state;
- a call to the original;
- a change to shared compat-core state.

If any need is missing, the wrapper skips the added behaviour and calls the original (§4.2). Its result is the
wrapper's result.

- **Post-processing.** When a need of post-processing is missing, the wrapper returns the original's result unchanged.
  It never substitutes a value, and it never discards the result.
- **Mid-path discovery.** When a need can only be found missing after a side effect, the export's group spec names
  how the side effect is undone before the original is called. A wrapper with no such plan checks the need earlier.
- **One call.** On every path, the original is called at most once.

### 4.2 The forward

The call to the original passes:

- **Every argument the callers pass.** The callers' arity comes from the call-shape audit. That includes arguments the
  export never reads, and stack arguments. A wrapper's own signature therefore declares the callers' full argument
  list. It does not stop at the arguments it uses.
- **The values as received.** The wrapper does not change an argument unless the reference changes it on that path. An
  example of a reference substitution is the room-flags rewrite in 1166.
- **The same widths.** A byte stays `uint8_t`, a 32-bit value stays 32-bit, and a 16-bit value stays `uint16_t`. The
  wrapper does not widen, sign-extend or narrow an argument. A float stays a float in its vector register.
- **The full return register, at the width callers read.** This holds even when the reference's own prototype says
  `void` but its tail leaves the original's result in the return register (1166 is one such export). A wrapper
  whose callers read the result declares that return type.

### 4.3 Hidden register inputs

A hidden input is a register value that the original, or a helper the added behaviour calls, reads without the
reference's code ever writing it. The value is still the caller's. It arises in three cases:

- **The original reads more arguments than the export declares.** The reference never touches those registers, so
  they pass through. Example: an export that declares three arguments while the callers pass a fourth in the fourth
  argument register.
- **The reference tail-jumps to the original.** Every argument register and stack slot passes through unchanged.
- **The reference calls a helper with an argument register still holding the export's argument.** Example: the
  belt-use export (1371) calls the local-player lookup while the first argument register still holds the export's
  context argument. The lookup reads that context.

Our code is compiled C++ and cannot rely on a register keeping its value, so it passes every hidden input
explicitly:

- **Arguments to the original:** declare the extra parameter, with its width, and forward it.
- **Inputs to a helper:** pass the value the reference left in the register as an explicit argument, and declare the
  helper's binding with that parameter.
- **Non-volatile registers of the caller:** use a register-adapter stub (noname §13).

Each group spec lists its exports' hidden inputs. Until a wrapper's hidden inputs are stated, any call in the added
behaviour that depends on one counts as missing (§3, item 3).

## 5. Logging

- **Once.** A wrapper logs a missing need once per process for each (export, need) pair. The count starts again only
  when the group registers against new bindings.
- **Text and level.** An unbound binding logs at `ERROR`, because it is a gap in the binding table:
  `<Export>: <binding> is unbound; the added behaviour is skipped.` A runtime need logs at `WARN`:
  `<Export>: <need> is missing; the added behaviour is skipped.` Here `<need>` names the pointer or precondition.
- **Sink.** The line goes through `core.log.error` or `core.log.warn`, or to `stderr` when they are unbound.
  `ol::cr::UnboundLog` already produces the unbound text.
- **Record mode.** Every occurrence records `unbound`, with the binding name, the ordinal and the return address,
  through `ol_cr_record`. The gap report then counts how often each fallback happened.
- **Cost.** After the first report, checking a need costs no lock and no allocation. Wrappers sit on per-frame and
  per-hit paths. `UnboundLog::report` takes a lock and builds a string on every call, so a wrapper reports through a
  per-site flag first and calls it only once.
- **Success.** A successful forward logs nothing.

## 6. A missing original

- **Required list.** Every wrapper's original binding is on its group's required list, `ol_cr_<group>_required[]`.
  A group with no list gets one. With the original unbound, `ol_cr_first_unbound_required` returns its name and the
  host refuses to attach. That is fail closed, outside gameplay, before any patched site can run.
- **Record mode.** The host attaches anyway (`compat-record-mode.md`). A call that then finds the original null
  records `unbound` and returns the neutral value of its type. This is the only path on which a wrapper returns a
  value it did not get from the original. It is reachable only in record mode.
- **Outside record mode.** A null original at call time is a host defect. The wrapper applies the fault ruling (§7)
  with the detail `original unbound`. It never returns a neutral value.

A wrapper does not test the original for null on its normal path in any other way. The shared forward helper (§8)
makes that test.

## 7. Faults, and how the rule fits the fail-closed helpers

**Unbound fields.** `ol::cr::Field` stops the process when code reads an unbound field. In a wrapper that stop is a
backstop, never the check:

- every field the added behaviour uses is tested through `UnboundLog::ready` (or the §8 helper) before its first use;
- reaching `Field`'s stop from a wrapper is a defect in that wrapper.

**Raw offsets.** Offset getters that carry no bound flag return offset 0 for an unbound field:

- `ol_cr_bindings_get_field` called directly;
- the local `gf`, `g_field`, `get_field` and `b_fld` helpers;
- console's raw `fld`.

A wrapper's added behaviour does not use them. It holds fields as `ol::cr::Field` and reads them through `fld`
helpers that take a `Field` (as world does). The widestats `fld` helper writes an unbound field to scratch memory.
That is a silent degraded fallback, and wrappers do not use it.

**C++ exceptions.** An exception thrown by added behaviour is a fault, not a missing need. A wrapper catches it only
to apply the fault ruling:

- **In gameplay** (from the host's game-create callback to its game-destroy callback, as the plugin-fault ruling
  defines it): the wrapper calls `core.fault.end_process(<Export>)`. That call does not return. The host writes a
  local crash dump and ends the process, and nothing is sent off the machine.
- **Outside gameplay:** the wrapper logs `<Export>: its added behaviour raised <what>; it is switched off and the
  game's original runs.` at `ERROR`, once. It switches its added behaviour off for the rest of the process. If the
  original has not run yet on this call, it calls it now; if it has, it returns the original's result. Later calls
  go straight to the original. This matches the combat host's ruling for a faulted source outside gameplay.

Further limits:

- A `catch (...)` that returns a constant, or swallows the exception and goes on, is not allowed in a wrapper.
- `record::Recover`, thrown by `record::fatal` to the export guard in record mode, keeps its present meaning.
- `noexcept` wrappers keep `noexcept` only when nothing in their added behaviour can throw.
- A fault inside the original belongs to the game. The wrapper does not catch it.
- Structured exceptions (access violations) raised in added behaviour reach the host's process-level crash path,
  which applies the same ruling.

## 8. Shared helper

`compat/d2rcore/include/openloader/compat/d2rcore_fallback.hpp` gives every group one way to follow this spec:

```cpp
namespace ol::cr::fallback {

// One per wrapper export, with static storage: holds the once-flags and the fault latch.
struct Site {
    uint32_t    ordinal;
    const char* name;
};

// True when the added behaviour may run: the site is not switched off and every need is bound.
// On the first missing need it logs once (§5), records `unbound`, and returns false.
template <class... Needs>
bool ready(Site& site, const Needs&... needs);   // Needs: ol::cr::Field, or a named binding check

// Logs and records a runtime need (§3, items 2 and 3) once; returns false.
bool missing(Site& site, const char* need);

// Calls the original with exactly these arguments and returns its result unchanged (§4.2).
// A null original: record mode records and returns R{}; otherwise fault(site, "original unbound").
template <class R, class... A>
R forward(Site& site, R (*original)(A...), A... args);

// Applies the fault ruling (§7). In gameplay it does not return.
// Outside gameplay it switches the site off and returns.
void fault(Site& site, const char* what) noexcept;

} // namespace ol::cr::fallback
```

The host supplies two core bindings, built from the fault handler the combat host already uses. Both go on every
group's required list:

| Binding | Type | Meaning |
|---|---|---|
| `core.fault.in_gameplay` | `bool()` | true between game create and game destroy |
| `core.fault.end_process` | `[[noreturn]] void(const char* where)` | writes the local crash dump and ends the process; sends nothing |

A wrapper written against the helper has this shape:

```cpp
R Export(A... args) {
    static fallback::Site site{ORD, "Export"};
    if (!fallback::ready(site, kNeeds...)) return fallback::forward(site, g.original, args...);
    try { /* pre-processing, or a replacing path that returns */ }
    catch (...) { fallback::fault(site, "an exception"); return fallback::forward(site, g.original, args...); }
    R r = fallback::forward(site, g.original, args...);
    try { /* post-processing; may read r, never replaces it unless the reference does */ }
    catch (...) { fallback::fault(site, "an exception"); }
    return r;
}
```

## 9. Tests

Each wrapper has tests in its group's `compat/d2rcore/tests/<group>/` suite:

1. **Missing need, one at a time.** For each need of the added behaviour, unbind only that need and call the export
   twice. Expect:
   - the original stub is called exactly once per call, with every argument equal to what the export received;
   - the export returns the stub's result unchanged;
   - exactly one log line, on the first call;
   - in record mode, an `unbound` record on each call.

   The existing forwarding check (`record::check_forwarding`, with probe values per parameter) is the assertion for
   the arguments and the result.
2. **Runtime need.** For each null-pointer or precondition fallback the group spec lists, the same expectations as
   test 1, with a `WARN` line.
3. **Game-state branches.** For each branch the group spec marks as game state (§3), the export behaves as the
   reference does. The test pins the branch's result, including any return without a call to the original.
4. **Missing original.** With only the original unbound, `ol_cr_first_unbound_required` returns its name. In record
   mode the export records `unbound` and returns the neutral value. Outside record mode it calls the
   `core.fault.end_process` stub.
5. **Hidden inputs.** For each hidden input the group spec lists, a distinct value placed in that argument reaches
   the original stub or the helper stub.
6. **Faults.** Make the added behaviour throw.
   - Outside gameplay: the original runs once; later calls skip the added behaviour; one `ERROR` line.
   - In gameplay: the `core.fault.end_process` stub is called with the export name, and the original does not run
     after it.
7. **Field backstop.** With every field binding of the group unbound, every wrapper runs to its original without
   reaching `Field`'s stop.
8. **Cost.** After the first report, a fallback call takes no lock and allocates nothing. This is checked with a
   counting allocator in the group's test binary.

A change that makes a wrapper follow this spec states, in its pull request, which live flow exercises that wrapper
in gameplay. For example, the belt flow exercises 1371.
