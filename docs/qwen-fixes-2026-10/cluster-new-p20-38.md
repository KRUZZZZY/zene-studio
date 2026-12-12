FIXED

# Cluster new-p20-38: hung-up clients with unread data reaped at the connection cap

## Verdict and root cause

REAL, fixed. `ControlServer::reapHungUpClients()` (old `src/core/ControlServer.cpp:191-204`) probed each peer with a 1-byte `MSG_PEEK | MSG_DONTWAIT` and collected only `n == 0` or a fatal error as closed. On a stream socket, queued data is delivered before EOF, so a peer that sent a byte and then closed peeks as `n == 1` and was treated as alive. At the cap (`onNewConnection`, old lines 220-227) the reap therefore freed nothing and the live 65th connection was closed. Verified empirically on this box (Python `socketpair` + `poll`/`recv`, run in-session): a closed peer with one unread byte reports `(4, 17)` = `POLLIN|POLLHUP` immediately, `MSG_PEEK` returns `b'x'`, and EOF appears only after the byte is read.

## The fix (`src/core/ControlServer.cpp`, `reapHungUpClients`)

The peek probe is replaced by processing each client's pending reads through the normal path, `onClientReadable(fd)`, over a snapshot of the fd list (the reads can erase from `m_clients` via `dropClient`/`refuseOverCapLine`, so iterating the map live would be unsafe). Complete queued lines are dispatched exactly as they would be moments later on the client's own readable activation, draining peers consume one bounded chunk (`drainPeer` budget), and a peer at EOF is dropped by the same code (`dropClient`, `src/core/ControlServer.cpp:450-462`) that drops it normally. This is the finding's "or process pending client reads before refusing connections at the cap" alternative; it avoids the unverified cross-platform `poll(POLLHUP)` question and never discards queued commands that the normal path would have dispatched. The call site in `onNewConnection` (cap check, reap, second size check, `::close(fd)` refusal) is unchanged and now consistent: the reap reaches real EOF. No header change: the declaration at `include/ControlServer.h:190-191` ("at the client cap, drop the peers whose sockets report they have hung up" — BUGS 11.31) now actually does what it says.

## Siblings checked

- `onClientReadable` (`src/core/ControlServer.cpp:347-386`): the normal path whose semantics the fix reuses — draining branch (355-361), read loop (365), `dropClient` on `closed` (384). The fix calls this function, so its semantics match by construction.
- `dropClient` (`src/core/ControlServer.cpp:450-462`): hub `connectionClosed` + notifier retire + `::close` + map erase. All removal in the reap goes through it (indirectly, via `onClientReadable`), never raw `::close`.
- `retireIdleClients` (`src/core/ControlServer.cpp:330-345`, 1 s sweep from line 164-166): unchanged; an independent periodic path that does not help at the cap and is not affected.
- Windows (`src/core/ControlServerWin32.cpp:381-394`, cap check at 473-474): each client runs in its own pipe thread, so a send-then-close peer's worker reaches EOF and sets `finished` without waiting for an accept-vs-read ordering in an event loop; the acceptor reaps finished workers before counting (`reapWin32ClientThreads()` at line 473). The residual window there is thread scheduling, not a data-before-EOF probe defect, and the POSIX `MSG_PEEK` fix does not apply verbatim. No Windows change made; see Other findings.
- Listener registration (`src/core/ControlServerSocket.cpp:466-467`): nothing orders the listener notifier after the client notifiers (connected at `ControlServer.cpp:235`), which is the race window the fix closes. No change needed there.

## Regression test

Added to the existing `tests/src/core/ControlServerDrainTest.cpp` (already registered at `tests/CMakeLists.txt:377`, ctest `ControlServerDrainTest`; already in `tests/fork-sources.txt:2914` and `tests/upstream-modifications.txt:6256`, so no new registration entries were needed — `feature_check` confirms `fork-sources` PASS):

- `hungUpClientsAreReapedAtTheCap` — fills all 64 slots and proves each answers `control.ping`, disables the 64 client `QSocketNotifier`s (identity: sockets with both a read and a write notifier, `ControlServer.cpp:234-240`), sends one byte from each peer and closes them, connects a 65th peer, runs one `processEvents` batch so `onNewConnection` runs at the cap, then proves the 65th gets its ping reply. Before the fix the 65th reads EOF (assertion at `ControlServerDrainTest.cpp:468`); after the fix it is admitted. No sleeps, no wall-clock: every loop is iteration-capped (`MaxActivations`), and the ordering is forced by the disabled notifiers, not by timing. Off-POSIX the slot body is omitted entirely (no skip added).
- `liveClientsStillRefuseThe65th` — negative control: 64 live ping-verified peers still cause the 65th to be refused, proving the reap is not a blanket eviction.
- The pre-existing `drainIsBoundedPerActivation` still passes (draining peers at the cap consume only one bounded chunk and may legitimately keep their slot).

## Round 2 (reviewer send-back)

The external checker flagged two added `QSKIP`s in the new slots (copied from the pre-existing `drainIsBoundedPerActivation` guard) as test weakening. Both are removed: the two new slots now simply omit their body on non-POSIX platforms, with a comment saying why (the Windows named-pipe transport has no equivalent event-loop race). The pre-existing `QSKIP` in `drainIsBoundedPerActivation` (line 300) is untouched — it predates this fix and is not part of the diff against base `be86a89e2f`. No product code changed in round 2; the RED/GREEN proof was re-run on the final tree in the r2 log folder (below), and `feature_check` passes with no new weakening.

## Commands and EXIT codes (copied from the logs; r1 log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-38.r1/logs`, r2 log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-38.r2/logs`)

RED (test written, product untouched):
- `01-build-red.log`: `cmake --build build --target ControlServerDrainTest -j4` → EXIT=0
- `02-test-red.log`: `ctest -R '^ControlServerDrainTest$' --output-on-failure` (from `build/tests`) → EXIT=8. `hungUpClientsAreReapedAtTheCap` FAIL at `ControlServerDrainTest.cpp(457)`: "'pingRoundTrip(latecomer, 7777)' returned FALSE. (the 65th peer was refused…)"; the live-peer control and the drain test PASS.

GREEN (fix applied):
- `03-build-green.log`: `cmake --build build --target zene ControlServerDrainTest -j4` → EXIT=0
- `04-test-green.log`: same ctest → EXIT=0, `100% tests passed out of 1`

Reverse-patch proof (step 4b), first pass:
- `git diff -- src/core/ControlServer.cpp > …/logs/fix.patch` → EXIT=0; `git apply -R …/logs/fix.patch` → EXIT=0 (`05-reverse-patch.log`)
- `06-build-nofix.log`: rebuild `ControlServerDrainTest` → EXIT=0; `07-test-nofix.log`: ctest → EXIT=8 (FAIL without the fix)
- `08-reapply-patch.log`: `git apply …/logs/fix.patch` → EXIT=0; `09-build-restored.log` → EXIT=0; `10-test-restored.log`: ctest → EXIT=0 (PASS with the fix)

Family:
- `11-build-family.log`: build `ControlShutdownHookTest` → EXIT=0
- `12-test-family.log`: `ctest -R '^(ControlServerDrainTest|ControlShutdownHookTest)$'` → EXIT=0, `100% tests passed out of 2`

Gates:
- `13-feature-check.log`: `python3 …/feature_check.py <worktree>` → EXIT=1, one FAIL: `pingRoundTrip` CCN 11 > 10 in the new test code. Fixed by extracting `pingReplyOk()` (the per-line scan) into its own helper; no product change.
- `14-feature-check.log`: same command → EXIT=0, `RESULT: PASS` (all 8 rows PASS). This is the final gate state.

Final-tree re-proof after the CCN refactor (test code changed, so RED/GREEN were re-run on the exact committed tree):
- `15-build-final.log`: build `zene ControlServerDrainTest` → EXIT=0; `16-test-final-green.log`: family ctest → EXIT=0, 2/2 passed
- `17-reverse-patch.log`: `git diff … > fix.patch && git apply -R fix.patch` → EXIT=0; `18-build-nofix.log` → EXIT=0; `19-test-final-red.log`: ctest → EXIT=8, FAIL at `ControlServerDrainTest.cpp(465)` with the same cap message
- `20-reapply-patch.log`: `git apply fix.patch` → EXIT=0; `21-build-restored.log` → EXIT=0; `22-test-final-restored.log`: family ctest → EXIT=0, 2/2 passed

Round-2 re-proof (r2 logs, after removing the two added `QSKIP`s; product patch now taken from the committed diff `be86a89e2f..HEAD` since the working tree was clean):
- `01-build-green.log`: build `zene ControlServerDrainTest` → EXIT=0; `02-test-green.log`: family ctest → EXIT=0, 2/2 passed
- `03-reverse-patch.log`: `git diff be86a89e2^..HEAD -- src/core/ControlServer.cpp > fix.patch && git apply -R fix.patch` → EXIT=0; `04-build-nofix.log` → EXIT=0; `05-test-red.log`: ctest → EXIT=8, FAIL at `ControlServerDrainTest.cpp(468)` ("the 65th peer was refused: hung-up clients holding slots were not reaped at the cap"), drain and negative-control slots PASS
- `06-reapply-patch.log`: `git apply fix.patch` → EXIT=0; `07-build-restored.log` → EXIT=0; `08-test-restored.log`: family ctest → EXIT=0, 2/2 passed
- `09-feature-check.log`: `feature_check.py` → EXIT=0, `RESULT: PASS` (8/8 rows; no weakening row)

## Self-check

- "Is the verdict backed by code evidence?" Yes: old probe at `src/core/ControlServer.cpp:198-200`, cap/refusal at lines 220-225, normal-path EOF at lines 365/384, `MaxClients = 64` at `include/ControlServer.h:104`. The data-before-EOF claim was also demonstrated empirically on this machine (socketpair poll/peek/read sequence above).
- "Does the test fail without the fix and pass with it?" Yes, three times: r1 `02-test-red.log`/`07-test-nofix.log`/`19-test-final-red.log` (EXIT=8) and r2 `05-test-red.log` (EXIT=8, FAIL at `ControlServerDrainTest.cpp(468)`) without the product change; r1 `04-test-green.log`/`10-test-restored.log`/`16-test-final-green.log`/`22-test-final-restored.log` and r2 `02-test-green.log`/`08-test-restored.log` (EXIT=0) with it. The patch round-trip used `fix.patch` (product files only) with `git apply -R` / `git apply`, rebuilds between each step.
- "Are siblings/collateral checked?" Yes: `onClientReadable`, `dropClient`, `retireIdleClients`, listener registration, and the Windows acceptor were all read (see Siblings). The fix is one function; the accept-path refusal logic is untouched. `zene` rebuilds clean (`03/09/15/21` logs EXIT=0). No saved-data or project-loading surface is involved; behavior outside the cap path is unchanged because `reapHungUpClients` is only called at the cap.
- "Realtime/undo/commands?" Nothing on the audio thread is touched; no allocation/locking/logging added to any per-period path. No control command added or changed (`control.ping` is used read-only by the test; it was already registered via `registerControlGroupCommands`, `include/ControlRegistry.h:430`). No undo surface involved.
- "Registration?" Both changed files were already registered (`src/core/ControlServer.cpp` in `tests/fork-sources.txt:2110`; `tests/src/core/ControlServerDrainTest.cpp` in `tests/fork-sources.txt:2914` and `tests/upstream-modifications.txt:6256`). `feature_check` `fork-sources` row: PASS (`14-feature-check.log:2`). No new product file, so no new registration entry was required.
- "Determinism?" The test forces the accept-before-read ordering by disabling the client notifiers in-process; all waits are iteration-capped event batches. Round 2 removed the two `QSKIP`s the round-1 slots had copied from the pre-existing drain guard (the external checker correctly counted them as added weakenings); the new slots now omit their body off-POSIX with an explanatory comment, and add no skip of any kind. The pre-existing `QSKIP` in `drainIsBoundedPerActivation` (line 300) predates this unit and is unchanged. `registerControlGroupCommands` is called only if `control.ping` is absent (`hasCommand` guard), making the test independent of other tests' registration order.

## Other findings

- Windows residual window (not fixed here): `reapWin32ClientThreads()` (`src/core/ControlServerWin32.cpp:381-394`) only reaps workers whose `finished` flag is set, and that flag is set only after the worker's read loop sees EOF (`win32ClientLoop`, lines 494-554). A send-then-close peer's worker will reach EOF promptly on its own thread, so at the cap (`473-474`) the worker is normally already finished or becomes so within scheduling; there is no data-before-EOF probe defect as on POSIX. If a future finding shows the Windows cap refusing a live peer because a finished-flag has not yet been observed, the analogous remedy would be to wait briefly for workers to finish before refusing — not attempted here without evidence.
- Complexity note for reviewers: `reapHungUpClients` concentrates up to 64 clients' pending-read processing inside one accept activation. Each read is bounded as on the normal path (one `DrainBytesPerActivation` chunk for draining peers, `MaxRequestLineBytes` for a single unterminated line), and this only happens when a 65th connection arrives at a full house — the same work the read activations would do on the next loop pass. Accepted as the finding's suggested alternative; a `poll(POLLHUP)`-only probe was rejected because it would discard queued commands the normal path would dispatch, and its delivery with unread data is platform-dependent.
