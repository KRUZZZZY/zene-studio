FIXED

# Cluster new-p17-86 — "A failed transport start can report an old successful probe"

## Verdict

**REAL, and fixed.** The finding is present on this branch (base `8e48d6bd35`). Its line 152 is
`LinkUdpTransport::stop()` in `src/core/LinkUdpTransport.cpp`; it closed the socket and left `m_probe`
untouched. `start()` cleared `m_probe` only inside `measureLoopback()`
(`src/core/LinkUdpTransport.cpp:245`), which a failure in `socket()` (`:139`), in `joinGroup()`'s
`bind()` (`:203-210`) or in `IP_ADD_MEMBERSHIP()` (`:216-225`) never reaches. A start that failed in
socket setup therefore published the PREVIOUS attempt's measurement through `loopbackProbe()`
(`:178`) → `modelReport()` (`src/core/LinkSyncWire.cpp:221-228`) → `link.get_state`'s
`transport.loopback_probe` (`src/core/ControlCommandsLink.cpp:165-176`), so a failed attempt could
report `delivered: true` for a socket that never opened.

The intended contract the defect broke is written down in two places:

* `include/LinkSync.h:168-176` — the probe is "the RECEIPT for `transportAvailable`", and
  `transportProbeAttempted == false` means "nobody measured", never "the probe passed".
* `src/core/ControlReversibilityTableAction.cpp:215-220` — the probe "is a report, not state", so it
  adds nothing to what `link.set_enabled`'s inverse has to restore.

A receipt from an earlier attempt is neither a measurement of this attempt nor state, so it must not
outlive the socket it describes.

## The fix (at the cause: two statements)

| Location | Change |
| --- | --- |
| `src/core/LinkUdpTransport.cpp:132-138` | `start()` clears `m_probe` after the "already started" early return and before the first step that can fail, so a failed `socket()`/`bind()`/join reports no receipt. The early return keeps a RUNNING transport's measurement intact. |
| `src/core/LinkUdpTransport.cpp:168-171` | `stop()` clears `m_probe`: the measurement ended with the socket. |
| `include/LinkPeerTransport.h:72-75` | the `LoopbackProbe` contract now says `attempted == false` covers a stopped transport and a start that failed before measuring. |
| `include/LinkSync.h:170-178` | the same sentence for `transportProbeAttempted` in the report. |
| `docs/LINK-SYNC.md:243-251` | the design doc records the lifetime rule next to the field it describes. |

Nothing is retained as "historical": resetting removes it, and `link.get_state`'s shape is unchanged
(same four fields, same schema). `measureLoopback()` keeps its own reset (`:245`), so the recording
path is still the one place that writes a measurement. The Windows stub has no probe state
(`src/core/LinkUdpTransport.cpp:372-389`), so there is no sibling to keep in step there.

## Regression test

The slot is `ControlLinkCommandsTest::aFailedStartDoesNotReportThePreviousProbe`
(`tests/src/core/ControlLinkCommandsTest.cpp:263-267`), in the registered ctest
`ControlLinkCommandsTest` (`tests/CMakeLists.txt:304`, `add_test` #93) — no new binary. Its socket
blocker and report assertions live in a new header, `tests/src/core/LinkTransportProbeTestSupport.h`
(the same shape as `ClipLinkTestSupport.h`), registered in `tests/fork-sources.txt` and
`tests/all-sources.txt` in this commit. It drives the real `link.*` commands through
`ControlRegistry` in the file's existing fixture and reads the report the finding is about:

1. `link.set_enabled true` with the group port free — the report must show the start reached the
   delivery measurement (`loopback_probe.attempted == true`). Whether the probe was DELIVERED is the
   host's fact and is not asserted.
2. `link.set_enabled false` — `attempted == false`, `delivered == false`, `bound_ms == 0`: a stopped
   transport reports no receipt.
3. `GroupPortBlocker` binds 224.76.78.75:20808 the way a non-Link application does (no
   `SO_REUSEADDR`), held by a destructor-released RAII object; `link.set_enabled true` then fails in
   socket setup. The report must show `transport.available == false`, a non-empty `reason`, and
   `loopback_probe` `{attempted: false, delivered: false, bound_ms: 0}`.

On this host `start()` records `attempted=1, delivered=false, bound_ms=250` whenever the port is free
(the host does not deliver multicast between two sockets), so step 2 is the assertion that catches the
defect here; on a host whose probe is DELIVERED the same step catches `delivered: true`. Both kinds of
host fail without the fix and pass with it. No wall clock, no sleep, no thread, no timer: every value
asserted is read back from the report after a synchronous command.

## Test matrix (checked before editing)

| Path | Covered by |
| --- | --- |
| Normal start | step 1 (`attempted == true`); the delivered case is the existing `enablingJoinsAndDisablingLeaves` slot, which skips on a host that cannot carry announcements. |
| Failure in socket setup (the bug) | step 3. |
| Stop | step 2. |
| Measurement failed (port free, nothing delivered) | the same recording path (`measureLoopback`, `:245-247`), unchanged; step 1 proves it still records. |
| Exhaustion / bounds | none added: the transport holds no bounded resource here, and the 250 ms probe bound is production behaviour the failing start never reaches. |
| Reconfiguration | none: `link::DefaultGroup`/`DefaultPort` and the report schema are untouched. |
| Audio thread | `start()`, `stop()`, `loopbackProbe()` are UI-thread only (`src/core/LinkUdpTransport.cpp:28-32`); the fix is a POD assignment (`LoopbackProbe`, four scalars) — no allocation, lock, wait, I/O or log. |
| Platforms | POSIX transport exercised here; the Windows stub branch of the helper asserts the same two fields after enable/disable. No Qt-6-only API, no `std::filesystem`. |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-86.r1/logs`. Every command below
was run in the worktree and its own exit code is the one recorded.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `git diff -- src/core/LinkUdpTransport.cpp include/LinkPeerTransport.h include/LinkSync.h > .../fix.patch` | 0 | `fix.patch` |
| 2 | `git apply -R .../fix.patch` | 0 | — |
| 3 | `cmake --build build --target ControlLinkCommandsTest -j4` (product change reverted) | 0 | `build-9-red-final-shape.log` |
| 4 | `cd build/tests && ctest -R "^ControlLinkCommandsTest$" --output-on-failure` | **8** | `test-10-red-final-shape.log` |
| 5 | `git apply .../fix.patch` | 0 | — |
| 6 | `cmake --build build --target ControlLinkCommandsTest -j4` (fix restored) | 0 | `build-11-green-final-shape.log` |
| 7 | `cd build/tests && ctest -R "^ControlLinkCommandsTest$" --output-on-failure` | **0** | `test-12-green-final-shape.log` |
| 8 | `cmake --build build --target ControlLinkCommandsTest -j4` (earlier RED, same test shape before the header split) | 0 | `build-1-red.log` |
| 9 | `cd build/tests && ctest -R "^ControlLinkCommandsTest$" --output-on-failure` (earlier RED) | **8** | `test-1-red.log` |
| 10 | `QT_QPA_PLATFORM=offscreen ZENE_LINK_BACKEND=zene-link-style ./ControlLinkCommandsTest aFailedStartDoesNotReportThePreviousProbe` | 0 | `test-3-green-slot.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `feature-check-3.log` |
| 12 | `bash tests/complexity-gate.sh --check` | 0 | `complexity-1.log` |
| 13 | `cmake --build build --target zene ControlLinkCommandsTest AbletonLinkSessionTest AbletonLinkInteropTest -j4` | 0 | `build-5-family.log` |
| 14 | `cd build/tests && ctest -R "^(ControlLinkCommandsTest\|AbletonLinkSessionTest\|AbletonLinkInteropTest)$" --output-on-failure` | 8 | `test-6-family.log` |
| 15 | `git apply -R .../fix.patch && cmake --build build --target AbletonLinkSessionTest -j4 && cd build/tests && ctest -R "^AbletonLinkSessionTest$"` (baseline for the family failure) | 8 | `build-6-sessiontest-reverted.log`, `test-7-sessiontest-reverted-baseline.log` |

RED, with the product change reverted (log 4):

```
FAIL!  : ControlLinkCommandsTest::aFailedStartDoesNotReportThePreviousProbe() 'linkprobetest::stoppedAndFailedAttemptsReportNoProbe(&problem)' returned FALSE. (after a stop: loopback_probe is {attempted: 1, delivered: 0, bound_ms: 250}, expected {attempted: 0, delivered: 0, bound_ms: 0})
   Loc: [../../tests/src/core/ControlLinkCommandsTest.cpp(266)]
Totals: 16 passed, 1 failed, 1 skipped, 0 blacklisted, 3352ms
0% tests passed, 1 tests failed out of 1
EXIT=8
```

GREEN, with the fix restored (log 7): `1/1 Test #93: ControlLinkCommandsTest ... Passed 3.14 sec`,
`100% tests passed, 0 tests failed out of 1`, `EXIT=0`. The slot alone, run directly, prints
`PASS : ControlLinkCommandsTest::aFailedStartDoesNotReportThePreviousProbe()` and
`Totals: 3 passed, 0 failed, 0 skipped` (log 10), so a skip cannot be mistaken for a pass.

## Family

`ControlLinkCommandsTest` passed (3.64 s) and `AbletonLinkInteropTest` passed (20.03 s) in log 14.
`AbletonLinkSessionTest` SEGFAULTed there, and it SEGFAULTs identically with the product change
reverted (log 15, `EXIT=8`) — a pre-existing defect in that test file, described under Other findings.

## Gates

`feature_check.py` (log 11), unpiped exit code **0**:

```
feature-check kads-new-p17-86 (base 8e48d6bd3, 9 changed files)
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

The first gate run (`feature-check-1.log`, EXIT=1) failed file-length: the test added 77 code lines to
`ControlLinkCommandsTest.cpp` and took it to 541, over the 500 limit. The fix was structural, not a
gate change: the blocker and the report assertions moved into
`tests/src/core/LinkTransportProbeTestSupport.h` (143 code lines) and the test file now carries 470
code lines (measured with the gate's own `code_lines` awk, `logs/code_lines.awk`). The second run
(`feature-check-2.log`, EXIT=1) failed fork-sources/all-sources-reproduce only because the new header
was still untracked and the manifests' recipe derives `git ls-files`; `git add` of that header fixed it
and the third run is the table above.

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Step 4b, exactly as the procedure asks: `git diff` of the three product files → `fix.patch` (EXIT 0);
`git apply -R fix.patch` (EXIT 0); rebuild (EXIT 0, `build-9-red-final-shape.log`); ctest **EXIT 8**
(`test-10-red-final-shape.log`, the failure text quoted above); `git apply fix.patch` (EXIT 0); rebuild
(EXIT 0, `build-11-green-final-shape.log`); ctest **EXIT 0** (`test-12-green-final-shape.log`).

**The test is deterministic: no wall-clock timing, sleeps or races.**
There is no `QTest::qWait`, no timer, no thread and no clock in the new code. The seam is the operating
system's own port ownership: a socket bound to 224.76.78.75:20808 WITHOUT `SO_REUSEADDR` makes the
transport's `bind()` (which sets `SO_REUSEADDR`) fail with `EADDRINUSE` before `measureLoopback()` runs
— the exact "failure during socket setup" in the finding. I confirmed both halves of that mechanism on
this box with a throwaway program before writing the test (`logs/scratch-socket-probe.log`: `plain bind
fd=3`, `bind(reuse=1) failed: Address already in use`; and `poll=0 recv=-1`, i.e. this host does not
loop the multicast datagram back, which is why the RED assertion here is `attempted`, not `delivered`).
Every asserted value is read back from `link.get_state` after a synchronous command on the UI thread.

**The fix is at the cause and complete: every caller and sibling checked.**
`start()`'s only product caller is `LinkSyncEngine::ensureTransport()` (`src/core/LinkSync.cpp:487-494`);
`stop()`'s are `LinkSyncEngine::setEnabled(false)` (`src/core/LinkSync.cpp:191`) and
`~LinkUdpTransport` (`src/core/LinkUdpTransport.cpp:121`). The only reader of the probe is
`modelReport()` (`src/core/LinkSyncWire.cpp:221-228`, copied verbatim into the report) and, through it,
`link.get_state` (`src/core/ControlCommandsLink.cpp:165-176`); the Ableton backend sets its own four
fields to the default (`src/core/AbletonLinkBridge.cpp:250-253`) and is untouched. The Windows stub
(`src/core/LinkUdpTransport.cpp:372-389`) has no probe state, and the header comments for both contracts
were updated with the code. `tests/control-link-sync.py:222-233` requires that `available: true` comes
with `attempted: true AND delivered: true` — my change can only ever make that stricter, never looser, so
that check still holds. `src/core/ControlReversibilityTableAction.cpp:215-220` states the probe is a
report, not state, which is exactly why resetting it changes no undo step.

**No collateral damage: old projects and saved data load as before; no limit or check added.**
The probe is neither serialised nor part of any command's arguments: no project, preset or settings
file carries it (`grep`-verified: the four fields appear only in `include/LinkSync.h`,
`src/core/LinkSyncWire.cpp`, `src/core/AbletonLinkBridge.cpp`, `src/core/ControlCommandsLink.cpp`, the
transport and the tests). `link.get_state`'s schema and result shape are unchanged, and its four values
are unchanged in every state except the two the bug is about (a stopped transport, and a start that
failed before measuring). `link.set_enabled`'s transaction payload still records `before`/`inverse` for
the `enabled` flag only, so its undo step and its reversibility class are untouched. No new command, so
the `ControlCommandsSnapshot` canary does not move. No file under `src/gui` changed.

**Verdict evidence (REAL, not ALREADY-FIXED or FALSE-POSITIVE):** `src/core/LinkUdpTransport.cpp:152`
before the fix was `stop()` with no `m_probe` assignment (the finding's own line number), the only
`m_probe = LoopbackProbe()` was at `:245` inside `measureLoopback()`, and the RED run above shows the
stale `{attempted: 1, bound_ms: 250}` surviving a stop on this branch.

## Other findings

* **`AbletonLinkSessionTest` segfaults on a host that cannot deliver multicast** (pre-existing, not
  touched). `joinBoth()` calls `QSKIP` inside a void helper (`tests/src/core/AbletonLinkSessionTest.cpp:215`),
  which returns only from the helper; the caller then continues to `m_a->numPeers()` at `:127` with
  `m_a` still null. Reproduced with my product change reverted (`build-6-sessiontest-reverted.log`,
  `test-7-sessiontest-reverted-baseline.log`, EXIT=8), so it is not collateral damage from this fix.
* **That test's skip message names the wrong reason.** `initTestCase` reads `probe->reason()`
  (`tests/src/core/AbletonLinkSessionTest.cpp:106-110`) AFTER `probe->stop()`, so the message ends with
  "not started (link.set_enabled starts it)" instead of the socket reason. The measurement itself is
  copied before the stop, so the skip decision is unaffected.
* No other problem was found in the code this fix touches.
