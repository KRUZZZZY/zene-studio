FIXED

new-p16-337-port: FIXED

# Cluster new-p16-337-port - "Port: A large read batch can exceed the per-line memory bound"

Port job. This finding is the accepted fix on `bugs/qwen-new-p16-337`
(commit `84143e3c3470dd436dc30e337a2f018948ab76ea`, "Fix the unbounded collab
read batch"), which is not an ancestor of this branch
(`git merge-base --is-ancestor 84143e3c34 HEAD` -> EXIT=1, seen this session).
The fix and regression are ported by hand; the only adaptation from the
original is the test's home file (see File-length below).

## Verdict and cause

REAL, present at this branch's base `c0482f9ec4`. `CollabLink::onReadyRead()`
appended `m_socket->readAll()` to its buffer before any size check
(base `src/core/CollabLink.cpp:183`). The per-line guard (base `:189-193`) and
the never-ending-line guard (base `:199`) bound one line and one partial
line; nothing bounded the batch, and Qt's socket read buffer is unlimited by
default (0 = unlimited, `QAbstractSocket::setReadBufferSize` docs). Measured
this session on the unfixed code: a 540672-byte burst of 16384 legal 32-byte
lines read the whole burst before dispatching a single line
(`logs/test-1.log`, RED below; same measurement repeated as
`logs/test-9-red-no-fix.log`).

## The fix (ported from 84143e3c34, unchanged in substance)

- `include/CollabLink.h:46-49` - `MaxReadChunkBytes` (64 KiB): one read step,
  and the socket's read-buffer size.
- `src/core/CollabLink.cpp:112-114` - constructor bounds the socket's read
  buffer (`setReadBufferSize(MaxReadChunkBytes)`); backpressure instead of
  Qt buffering the peer's burst.
- `src/core/CollabLink.cpp:183-195` (`onReadyRead`) and `:197-222` (new
  `dispatchLines`) - read one step at a time, dispatch every complete line
  in the step before reading the next. The newline search resumes where it
  stopped (`m_scanned`, `include/CollabLink.h:98-99`,
  `src/core/CollabLink.cpp:203-215`), so a line spanning many steps is not
  rescanned per step.
- Unchanged, same order and reason string: the per-line cap close
  (`src/core/CollabLink.cpp:209-213`) and the never-ending-line close
  (`:219-220`). Both callers keep their caps through the unchanged
  constructor parameter: `src/core/CollabHost.cpp:247` (`MaxPeerLineBytes`)
  and `src/core/CollabClient.cpp:193` (`MaxHostLineBytes`).

Siblings checked: `sendLine`'s write-side bound (`MaxQueuedBytes`,
`src/core/CollabLink.cpp:148-152`, unchanged); the host backlog budget in
`CollabHost` (unchanged); the Unix control server's reader, which stops
appending once its buffer passes its cap in 4 KiB chunks
(`src/core/ControlServer.cpp:281-292`, `:365`), so its batch is bounded by
the cap itself - a different mechanism, not touched. No audio-path code:
`CollabLink` is TLS socket I/O on the object's (GUI/network) thread. No
control command, undo step, signal or save-format change.

## Regression test

`tests/src/core/CollabTransportTest.cpp` (`BurstSslSocket` at `:201`, slot
declarations at `:456-462`) and the new companion
`tests/src/core/CollabTransportTestParts3.h` (three cases at `:28`, `:57`,
`:74`):

1. `burstOfShortLinesIsReadInBoundedSteps` - the regression. A 540672-byte
   burst of 16384 legal 32-byte lines from `BurstSslSocket` (readable bytes
   set by the test): asserts the link read at most half the burst before its
   first dispatch, the socket read buffer is bounded, all lines arrive
   unchanged, the burst is not rejected, and every byte is consumed. Fails
   pre-fix with "the link had read 540672 of 540672 bytes before it
   dispatched a single line" (`Parts3.h:47`).
2. `lineLongerThanTheReadStepIsStillDelivered` - a 256 KiB line (four read
   steps) arrives whole; the step bound is not a line cap.
3. `largeLineArrivesOverASocketWithABoundedReadBuffer` - the same over a
   real `QSslSocket`/`QTcpSocket` pair; the bounded read buffer must not
   stall a line larger than it.

Test matrix: normal = case 1 + existing round-trip/snapshot family;
failure = existing `completeOversizedLineIsRejected` (stays green); exhaustion
= case 1's burst and case 2's four-step line; reconfiguration = none (no new
setting; caps are the constructor's `maxLineBytes`, unchanged); audio thread
= none of this code runs there; platforms = `setReadBufferSize`/`read(...)`
and `std::min` only, Qt 5/Qt 6 compatible API.

### File-length adaptation

The original placed cases 1-3 in `CollabTransportTestParts2.h`. On this
train that file crossed the ratchet: gates run 1 flagged
`NEW: new file over 500 lines: tests/src/core/CollabTransportTestParts2.h (508)`
(EXIT=1, `logs/gates-1.log`). The three cases therefore live verbatim in a
new companion `CollabTransportTestParts3.h` (included after Parts2 at
`CollabTransportTest.cpp:543`), registered next to Parts1/Parts2 in
`tests/fork-sources.txt:833` and `tests/all-sources.txt:2990`;
`CollabTransportTestParts2.h` itself has no diff in this port. Gates run 2
then PASSes (below). This is a test-home move only; no assertion changed.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-337-port.r2/logs`.
Builds run from the worktree root; `ctest` runs from `build/tests`.

| Phase | Command | Log | EXIT |
|---|---|---|---|
| Baseline RED build (test only) | `cmake --build build --target CollabTransportTest -j4` | `build-1.log` | 0 |
| Baseline RED | `ctest -R '^CollabTransportTest$' --output-on-failure` | `test-1.log` | 8 (50 passed, 1 failed: burst assertion, 540672 of 540672) |
| GREEN build | `cmake --build build --target zene CollabTransportTest CollabPolicyTest CollabPanelTest -j4` | `build-2.log` | 0 |
| GREEN | `ctest -R '^CollabTransportTest$' --output-on-failure` | `test-2.log` | 0 |
| GREEN narrow + family | `./CollabTransportTest burstOfShortLinesIsReadInBoundedSteps lineLongerThanTheReadStepIsStillDelivered largeLineArrivesOverASocketWithABoundedReadBuffer`; `ctest -R 'Collab' --output-on-failure` | `test-3.log`, `test-4.log` | 0, 0 (4/4) |
| 4b save/reverse product diff | `git diff -- src/core/CollabLink.cpp include/CollabLink.h > logs/fix.patch`; `git apply -R logs/fix.patch` | - | 0, 0 |
| 4b reversed build + run | `cmake --build build --target zene CollabTransportTest -j4`; `ctest -R '^CollabTransportTest$' --output-on-failure` | `build-3-reverted.log`, `test-5-red-no-fix.log` | 0, 8 |
| 4b restore + build | `git apply logs/fix.patch`; `cmake --build build --target zene CollabTransportTest -j4` | `build-4-restored.log` | 0, 0 |
| 4b restored run + family | `ctest -R '^CollabTransportTest$' --output-on-failure`; `ctest -R 'Collab' --output-on-failure` | `test-6-green-with-fix.log`, `test-7-family.log` | 0, 0 (4/4) |
| Gates run 1 (Parts2 placement) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 1 (file-length FAIL only, Parts2.h 508) |
| Split build + test | `cmake --build build --target zene CollabTransportTest -j4`; `ctest -R '^CollabTransportTest$' --output-on-failure` | `build-5-split.log`, `test-8-split-green.log` | 0, 0 |
| Final 4b reverse | `git diff -- src/core/CollabLink.cpp include/CollabLink.h > logs/fix.patch`; `git apply -R logs/fix.patch` | - | 0, 0 |
| Final 4b reversed build + run | `cmake --build build --target zene CollabTransportTest -j4`; `ctest -R '^CollabTransportTest$' --output-on-failure` | `build-6-reverted.log`, `test-9-red-no-fix.log` | 0, 8 (`Parts3.h(47)`, 540672 of 540672) |
| Final 4b restore + build | `git apply logs/fix.patch`; `cmake --build build --target zene CollabTransportTest CollabPolicyTest CollabPanelTest -j4` | `build-7-restored.log` | 0, 0 |
| Final GREEN + narrow + family | `ctest -R '^CollabTransportTest$' --output-on-failure`; `./CollabTransportTest burstOfShortLinesIsReadInBoundedSteps lineLongerThanTheReadStepIsStillDelivered largeLineArrivesOverASocketWithABoundedReadBuffer`; `ctest -R 'Collab' --output-on-failure` | `test-10-green-with-fix.log`, `test-11-named.log`, `test-12-family.log` | 0, 0, 0 (family 4/4) |
| Gates run 2 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-2.log` | 0 (all 8 PASS, RESULT: PASS) |

Registration: `include/CollabLink.h` / `src/core/CollabLink.cpp` are already
fork sources; new `CollabTransportTestParts3.h` added to
`tests/fork-sources.txt` and `tests/all-sources.txt` (both lists end with a
newline; the `fork-sources` and `all-sources-reproduce` gates PASS in
`gates-2.log`); inherited `tests/src/core/CollabTransportTest.cpp` entry added
to `tests/upstream-modifications.txt` ("cluster new-p16-337-port: proves a
burst of short lines is read in bounded steps and dispatched as it arrives,
and that a line larger than one step still arrives whole (port of
new-p16-337, commit 84143e3c34)").

Files committed: `include/CollabLink.h`, `src/core/CollabLink.cpp`,
`tests/src/core/CollabTransportTest.cpp`,
`tests/src/core/CollabTransportTestParts3.h`, `tests/fork-sources.txt`,
`tests/all-sources.txt`, `tests/upstream-modifications.txt`, and this report.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Final 4b cycle on the shipped layout:
  `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0
  (`build-6-reverted.log`), `ctest -R '^CollabTransportTest$'` EXIT=8
  (`test-9-red-no-fix.log`, `readAtFirstDispatch * 2 <= burst.size()` FALSE,
  "540672 of 540672 bytes", `CollabTransportTestParts3.h(47)`);
  `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0 (`build-7-restored.log`),
  same ctest EXIT=0 (`test-10-green-with-fix.log`). The first RED (test-only
  change, no product change) is `test-1.log` EXIT=8 with the identical
  assertion.
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  `BurstSslSocket` hands over a byte array the test built, so the delivered
  batch is identical every run; `readAtFirstDispatch` is the socket's own
  read counter at the first `received` emission. No sleep or timing
  assertion; the only wait is the existing `QTRY_COMPARE_WITH_TIMEOUT`
  condition-spin used throughout this suite. Case 3 uses a real loopback
  socket but asserts only on line content/count.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause was the single unbounded `readAll()` plus the unlimited socket
  read buffer; both are changed in `CollabLink`. The only two construction
  sites (`CollabHost.cpp:247` `MaxPeerLineBytes`, `CollabClient.cpp:193`
  `MaxHostLineBytes`) go through the same constructor with unchanged cap
  semantics. Siblings checked and left consistent: `sendLine`'s
  `MaxQueuedBytes` write bound, the host backlog budget, the per-line and
  never-ending-line closes (moved verbatim, same order/reason), and the Unix
  control server's cap-stopped reader (`ControlServer.cpp:281-292`). Header
  declaration and definition changed together; `zene`, `CollabTransportTest`,
  `CollabPolicyTest` and `CollabPanelTest` were rebuilt (`build-2.log`,
  `build-7-restored.log`).
- **No collateral damage: old projects/saved data load as before; new limits
  do not hit legitimate callers.** No save format, project field, undo state
  or command changed (diff is two transport-only product files). The new
  bound is a read step, not a line/message cap: a line up to `maxLineBytes`
  is assembled from as many steps as needed - proven by the 256 KiB
  four-step line (`lineLongerThanTheReadStepIsStillDelivered`), the real-socket
  case, and the existing family streaming 900 KiB requests/snapshots over TLS
  (`peerRequestBacklogHasByteBudget`, `snapshotOnJoinAndResync`); the whole
  Collab family passes 4/4 (`test-12-family.log`), including `ControlCollab`.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict is
  FIXED and the defect was present at base `c0482f9ec4`
  (`src/core/CollabLink.cpp:183` `readAll()`, no `setReadBufferSize` anywhere
  in the base file), reproduced by the RED runs above.
- **Realtime/undo/commands.** Nothing on the audio thread changed (TLS
  socket I/O on the link's own thread); no new allocation/lock/wait/log in
  any render path, no undo step, no new control command (no command files
  edited).
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-337-port`
  EXIT=0 with `RESULT: PASS - submit` (`logs/submit-check-1.log`): commits on
  the branch PASS, working tree clean PASS, report PASS, tests added or
  changed PASS, gates PASS. Gates re-run on the committed tree EXIT=0, all
  eight PASS (`logs/gates-3.log`).

## Other findings

- Before a `CollabLink` exists (during the TLS-PSK handshake) the socket's
  read buffer is still unlimited: a peer that never completes the handshake
  can make Qt buffer whatever arrives until `PskHandshakeTimeoutMs` closes
  it (`include/CollabLink.h:53` region). Not changed here - a different
  phase of the connection; the finding is about the link's own buffer. Same
  note as the original new-p16-337 fix.
- `CollabLink::sendLine` writes payload and framing newline as two `write`
  calls (`src/core/CollabLink.cpp:156-157`); harmless for newline framing,
  noted only (also noted by the original fix).
