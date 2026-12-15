FIXED

# Cluster new-p17-86 — "A failed transport start can report an old successful probe"

## Verdict

**REAL, and fixed.** The defect is on this branch's base (`8e48d6bd35`) and the fix from round 1 is
kept; round 2 replaces the regression, which the review showed was port-dependent and wrong on the
Windows stub. The defect: `LinkUdpTransport::stop()` (the finding's line 152) closed the socket and
left `m_probe` untouched, and `start()` cleared `m_probe` only inside `measureLoopback()`
(`src/core/LinkUdpTransport.cpp:275`), which a failure in `socket()`, in `bind()` (`:229-235`) or in
the group join never reaches. A start that failed in socket setup therefore published the PREVIOUS
attempt's measurement through `loopbackProbe()` → `modelReport()` (`src/core/LinkSyncWire.cpp:221-228`)
→ `link.get_state`'s `transport.loopback_probe` (`src/core/ControlCommandsLink.cpp:165-176`), so a
failed attempt could report `delivered: true` for a socket that never opened.

The intended contract the defect broke is written down in two places:

* `include/LinkSync.h:170-178` — the probe is "the RECEIPT for `transportAvailable`", and
  `transportProbeAttempted == false` means "nobody measured", never "the probe passed".
* `src/core/ControlReversibilityTableAction.cpp:215-220` — the probe "is a report, not state", so it
  adds nothing to what `link.set_enabled`'s inverse has to restore.

## The fix (at the cause: two statements, unchanged from round 1)

| Location | Change |
| --- | --- |
| `src/core/LinkUdpTransport.cpp:139` | `start()` clears `m_probe` after the "already started" early return and before the first step that can fail, so a failed `socket()`/`bind()`/join reports no receipt. The early return keeps a RUNNING transport's measurement intact. |
| `src/core/LinkUdpTransport.cpp:172` | `stop()` clears `m_probe`: the measurement ended with the socket. |

`measureLoopback()` keeps its own reset (`:275`), so the recording path is still the one place that
writes a measurement. Nothing is retained as "historical": resetting removes it, and `link.get_state`'s
shape is unchanged (same four fields, same schema). The Windows stub has no probe state, so there is no
sibling to keep in step there.

## What round 2 changed, and why

**1. The Windows stub no longer fails the test.** The round-1 header rewrite had lost the platform
branch, so the driver required `attempted == true` on every platform, while the stub
(`src/core/LinkUdpTransport.cpp:404-426`) never measures and `LinkPeerTransport.h:105` returns the
default probe. The test now has a Windows branch with its own assertion: `stubNeverReportsAReceipt()`
(`tests/src/core/LinkTransportProbeTestSupport.h:268-284`) requires that the stub's report carries no
receipt before and after a stop, whatever a seam asks for. Both Windows branches were compiled here
with the platform guards swapped (`win-syntax-check.log`, `win-syntax-check-product.log`, EXIT=0 each),
so the branch is not merely written, it is type-checked.

**2. The shared UDP port is gone from the regression.** The round-1 blocker bound 224.76.78.75:20808
without `SO_REUSEADDR`, which meant another process holding that port made the test fail for a reason
that is not the bug. Round 2 replaces it with a controlled socket seam:

* `LinkUdpTransportTestSeam` (`include/LinkSync.h:358-373`) is two booleans — what the next start's
  socket setup reports, and what its delivery measurement reports — read at each `start()`. Null in the
  product.
* `createLinkUdpTransport()` (`include/LinkSync.h:375-381`) takes an optional seam pointer; the product
  callers (`src/core/LinkSync.cpp:153`) pass nothing and get the real socket code.
* `LinkUdpTransport` consults it in `joinGroup()` (`src/core/LinkUdpTransport.cpp:206-215`) and in
  `measureLoopback()` (`:280-281`). The seam path binds no port and sends no datagram; the recording of
  the four fields is the production one (`:275-284`), so a seam-driven attempt lands in exactly the
  fields a real one does.
* `LinkSyncEngine`'s one transport is swapped for a seam-driven real `LinkUdpTransport` by
  `SeamTransportFixture` (`tests/src/core/LinkTransportProbeTestSupport.h:197-216`), through the friend
  `LinkTransportProbeTestAccess` (`include/LinkSync.h:285`, `LinkTransportProbeTestSupport.h:71-79`).
  The engine's own transport is restored when the slot ends.

So a measured attempt, a stop and an early failed start are three seam settings instead of three
guesses about the machine: no port ownership, no multicast delivery, no clock, no sleep, no thread.

**3. Each half of the finding is its own slot**, so a red run fails at the assertion it is about:

* `aStopEndsTheReceipt` (`tests/src/core/ControlLinkCommandsTest.cpp:263-267`) — a measured start, then
  a stop: the report must carry no receipt.
* `aFailedStartDoesNotReportThePreviousProbe` (`:271-276`) — the finding's `when`: after that measured
  attempt and its stop, the next start fails in socket setup and the report must not show the old
  `delivered: true`.

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal start | `startMeasured()` (`LinkTransportProbeTestSupport.h:219-227`): seam setup ok + delivered, report `available: true`, `attempted: true`, `delivered: true`, positive `bound_ms`. |
| Stop | slot 1: report `{attempted: false, delivered: false, bound_ms: 0}`, `available: false`. |
| Failure in socket setup (the finding's `when`) | slot 2: seam setup fails, report `available: false` with a reason and `{attempted: false, delivered: false, bound_ms: 0}`. |
| Measurement failed (setup ok, nothing delivered) | the same production recording with the seam's `probeDelivered = false`; `measureLoopback()` still records `attempted: true` and returns false (unchanged behaviour, `:273-285`). |
| Exhaustion / bounds | none added: the transport holds no bounded resource in the seam path, and the 250 ms probe bound is production behaviour the failing start never reaches. |
| Reconfiguration | none: `link::DefaultGroup`/`DefaultPort` and the report schema are untouched; the seam is null in every product call. |
| Audio thread | `start()`, `stop()`, `loopbackProbe()`, `joinGroup()`, `measureLoopback()` are UI-thread only (`src/core/LinkUdpTransport.cpp:28-32`); the seam adds two boolean reads on that thread — no allocation, lock, wait, I/O or log. |
| Windows | the stub branch of both slots asserts the platform's contract; the stub accepts and ignores the seam (`src/core/LinkUdpTransport.cpp:410-412`). |
| Build requirement | no new file, no new target: the header is registered in `tests/fork-sources.txt` and `tests/all-sources.txt` (round 1) and included by `ControlLinkCommandsTest`. |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-86.r2/logs`. Every command was run
in the worktree; the EXIT recorded is the one the log file ends with.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git diff 8e48d6bd35..d75ffb79a2 -- src/core/LinkUdpTransport.cpp > fix.patch` | 0 | `fix.patch` |
| 2 | `git apply -R fix.patch` | 0 | — |
| 3 | `cmake --build build --target ControlLinkCommandsTest AbletonLinkSessionTest -j4` | 0 | `build-4-red-4b.log` |
| 4 | `cd build/tests && ctest -R "^ControlLinkCommandsTest$" --output-on-failure` | **8** | `test-5-red-4b.log` |
| 5 | `cd build/tests && ctest -R "^AbletonLinkSessionTest$" --output-on-failure` (same reverted tree) | 8 | `test-6-session-baseline-reverted.log` |
| 6 | `git apply fix.patch` | 0 | — |
| 7 | `cmake --build build --target zene ControlLinkCommandsTest AbletonLinkSessionTest AbletonLinkInteropTest -j4` | 0 | `build-5-green-family.log` |
| 8 | `cd build/tests && ctest -R "^ControlLinkCommandsTest$" --output-on-failure` | **0** | `test-9-green-final.log` (the chained run in `test-7-green-4b.log` was also 0) |
| 9 | `cd build/tests && ctest -R "^(ControlLinkCommandsTest\|AbletonLinkSessionTest\|AbletonLinkInteropTest)$" --output-on-failure` | 8 | `test-8-family.log` |
| 10 | `QT_QPA_PLATFORM=offscreen ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest aStopEndsTheReceipt aFailedStartDoesNotReportThePreviousProbe` | 0 | `test-4-green-slots.log` |
| 11 | earlier RED with the same code: `cmake --build ... && ctest -R "^ControlLinkCommandsTest$"` | 8 | `build-2-red.log`, `test-2-red.log` |
| 12 | earlier GREEN with the same code | 0 | `build-3-green.log`, `test-3-green.log` |
| 13 | Windows-branch syntax checks (guards swapped, test target's own flags) | 0 | `win-syntax-check.log`, `win-syntax-check-product.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

RED, with only the two fix statements reverted (log 4) — each slot fails for its own reason:

```
FAIL!  : ControlLinkCommandsTest::aStopEndsTheReceipt() ... (after a stop: loopback_probe is {attempted: 1, delivered: 1, bound_ms: 250}, expected {attempted: 0, delivered: 0, bound_ms: 0})
FAIL!  : ControlLinkCommandsTest::aFailedStartDoesNotReportThePreviousProbe() ... (after a failed start: loopback_probe is {attempted: 1, delivered: 1, bound_ms: 250}, expected {attempted: 0, delivered: 0, bound_ms: 0})
Totals: 16 passed, 2 failed, 1 skipped, 0 blacklisted, 3037ms
EXIT=8
```

GREEN, fix restored (log 8): `1/1 Test #93: ControlLinkCommandsTest ... Passed 3.43 sec`,
`100% tests passed, 0 tests failed out of 1`, `EXIT=0`. Run alone (log 10) the two slots print
`PASS : ControlLinkCommandsTest::aStopEndsTheReceipt()`,
`PASS : ControlLinkCommandsTest::aFailedStartDoesNotReportThePreviousProbe()` and
`Totals: 4 passed, 0 failed, 0 skipped`, so a skip cannot be mistaken for a pass.

## Family

`test-8-family.log`: `ControlLinkCommandsTest` **Passed** (3.58 s), `AbletonLinkInteropTest` **Passed**
(19.99 s), `AbletonLinkSessionTest` **SEGFAULT** (1.19 s). The crash is pre-existing and unrelated:
`joinBoth()` calls `QSKIP` inside a void helper (`tests/src/core/AbletonLinkSessionTest.cpp:215`), so
the caller continues to `m_a->numPeers()` at `:127` with `m_a` still null. It reproduces identically
with the product change reverted (log 5, EXIT=8) — same skip line, same SIGSEGV at `numPeers()`. Not
touched here.

## Gates

`feature_check.py` (log 14), unpiped exit code **0**:

```
feature-check kads-new-p17-86 (base 8e48d6bd3, 10 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Code lines of the changed files, measured with the gate's own counting rule
(`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-86.r2/logs/code_lines.awk`):
`tests/src/core/ControlLinkCommandsTest.cpp` 476, `tests/src/core/LinkTransportProbeTestSupport.h` 203,
`src/core/LinkUdpTransport.cpp` 267, `include/LinkSync.h` 183 — all under the 500 limit.

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`fix.patch` is the fix commit's diff for the one product file (`git diff 8e48d6bd35..d75ffb79a2 --
src/core/LinkUdpTransport.cpp`, EXIT 0): it reverts the two `m_probe` statements and nothing else, so
the seam and the test stay in place and the test still compiles. `git apply -R fix.patch` EXIT 0;
rebuild EXIT 0 (`build-4-red-4b.log`); ctest **EXIT 8** (`test-5-red-4b.log`, both slots, quoted
above). `git apply fix.patch` EXIT 0; rebuild EXIT 0 (`build-5-green-family.log`); ctest **EXIT 0**
(`test-9-green-final.log`). The same pair was also produced by the chained commands in
`test-2-red.log` (EXIT 8) and `test-3-green.log` (EXIT 0).

**The test is deterministic: no wall-clock timing, sleeps or races.**
There is no `QTest::qWait`, no timer, no thread and no clock in the new code. Nothing is measured from
the machine: the two seam booleans are the entire input, and every asserted value is read back from
`link.get_state` after a synchronous command on the UI thread. The seam path binds no UDP port and
sends no datagram, so no other process can change the outcome (the round-1 blocker that did is gone).
On POSIX the seam's `probeDelivered` is what makes an attempt "measured", and the production recording
code turns it into `{attempted: true, delivered: true, bound_ms: 250}` — RED shows the stale copy of
exactly that in both failure messages.

**The fix is at the cause and complete: every caller and sibling checked.**
`start()`'s only product caller is `LinkSyncEngine::ensureTransport()` (`src/core/LinkSync.cpp:487-494`);
`stop()`'s are `LinkSyncEngine::setEnabled(false)` (`src/core/LinkSync.cpp:191`) and
`~LinkUdpTransport` (`src/core/LinkUdpTransport.cpp:122`). The only reader of the probe is
`modelReport()` (`src/core/LinkSyncWire.cpp:221-228`, copied verbatim into the report) and, through it,
`link.get_state` (`src/core/ControlCommandsLink.cpp:165-176`); the Ableton backend sets its own four
fields to the default (`src/core/AbletonLinkBridge.cpp:250-253`) and is untouched. The Windows stub
(`src/core/LinkUdpTransport.cpp:404-426`) has no probe state and accepts-and-ignores the seam, and its
branch of the test was compiled here. `tests/control-link-sync.py:222-233` requires that
`available: true` comes with `attempted: true AND delivered: true`; this change can only make that
stricter, never looser. `src/core/ControlReversibilityTableAction.cpp:215-220` states the probe is a
report, not state, which is why resetting it changes no undo step.

**No collateral damage: old projects and saved data load as before; no limit or check added.**
The probe is not serialised and is not part of any command's arguments: no project, preset or settings
file carries it (it appears only in `include/LinkSync.h`, `src/core/LinkSyncWire.cpp`,
`src/core/AbletonLinkBridge.cpp`, `src/core/ControlCommandsLink.cpp`, the transport, its test support
and the docs). `link.get_state`'s schema and shape are unchanged, and its four values are unchanged in
every state except the two the bug is about. `link.set_enabled`'s transaction still records only the
`enabled` flag, so its undo step and reversibility class are untouched, and no new command was added
(the `ControlCommandsSnapshot` canary does not move). No file under `src/gui` changed. The seam's null
default means the shipped factory call site (`src/core/LinkSync.cpp:153`) is a one-argument call that
passes null, exactly as before. The review's untracked `Testing/` directory: not present in this
worktree — `git status --porcelain` is empty at the tip, and `build/Testing/` is ctest's own ignored
output.

**Verdict evidence (REAL, not ALREADY-FIXED or FALSE-POSITIVE):** `src/core/LinkUdpTransport.cpp:152`
before the fix was `stop()` with no `m_probe` assignment (the finding's own line number), the only
`m_probe = LoopbackProbe()` was inside `measureLoopback()`, and the RED run above shows the stale
`{attempted: 1, delivered: 1, bound_ms: 250}` surviving both a stop and a later failed start.

## Other findings

* **`AbletonLinkSessionTest` segfaults on a host that cannot deliver multicast** (pre-existing, not
  touched). `joinBoth()` calls `QSKIP` inside a void helper (`tests/src/core/AbletonLinkSessionTest.cpp:215`),
  so the caller continues to `m_a->numPeers()` at `:127` with `m_a` still null. Reproduced with the
  product change reverted: `test-6-session-baseline-reverted.log`, EXIT=8.
* **That test's skip message names the wrong reason.** `initTestCase` reads `probe->reason()`
  (`tests/src/core/AbletonLinkSessionTest.cpp:106-110`) after `probe->stop()`, so the message ends with
  "not started (link.set_enabled starts it)" instead of the socket reason; the measurement itself is
  copied before the stop, so the skip decision is unaffected.
* No other problem was found in the code this fix touches.
