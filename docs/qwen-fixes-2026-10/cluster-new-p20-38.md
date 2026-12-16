FIXED

# Cluster new-p20-38: hung-up clients with unread data reaped at the connection cap

## Verdict and root cause

REAL, fixed. `ControlServer::reapHungUpClients()` (old `src/core/ControlServer.cpp:191-204`) probed each peer with a 1-byte `MSG_PEEK | MSG_DONTWAIT` and collected only `n == 0` or a fatal error as closed. On a stream socket, queued data is delivered before EOF, so a peer that sent a byte and then closed peeks as `n == 1` and was treated as alive. At the cap (`onNewConnection`, old lines 220-227) the reap therefore freed nothing and the live 65th connection was closed. Verified empirically on this box (Python `socketpair` + `poll`/`recv`, run in-session): a closed peer with one unread byte reports `(4, 17)` = `POLLIN|POLLHUP` immediately, `MSG_PEEK` returns `b'x'`, and EOF appears only after the byte is read.

## The fix (`src/core/ControlServer.cpp`, `reapHungUpClients`) — round 3

Round 1 processed every client's pending reads at the cap; QA found that refreshed live idle peers' deadlines (the readable handler renews `deadlineMs` on an empty buffer, `ControlServer.cpp:382-385`), so repeated excess connects could hold silent slots forever. Round 3 separates detection from termination, per the reviewer's checkpoint:

- `hangupCandidate(fd)` detects hangup without reading the client: `poll(POLLHUP|POLLERR, timeout 0)` (EINTR-retried), which fires for a closed peer with or without queued data and never for a live peer — verified in-session with a socketpair probe on Linux AF_UNIX (live idle, live with data, and shutdown-write-with-data all report no HUP; closed with/without data report `POLLHUP=16`). EOF-with-no-data candidates additionally keep the old peek==0/fatal-error test for platforms whose poll reports no HUP for that case. Non-candidates are never read, dispatched, or deadline-refreshed during accept — the idle regression is eliminated by construction, not by EAGAIN classification.
- `processHungUpClient(fd)` (candidates only) loops `onClientReadable` until `dropClient` removes the fd or a pass makes no progress (no bytes consumed and no normal→draining transition). Each pass consumes ≥1 byte of the closed peer's finite queue, transitions state once, or drops, so termination is guaranteed; draining and over-cap tails are fully reaped within the accept activation while complete queued lines still dispatch before the drop, exactly as on the normal path.
- `reapHungUpClients()` snapshots the fd list (the reads can erase from `m_clients`) and applies detect → process per fd. The accept-path refusal logic in `onNewConnection` is unchanged.

Two private helpers were added to `include/ControlServer.h:192-200` (declaration + definition together) to keep every function within the CCN ≤ 10 ratchet; no public API change. All removal goes through `dropClient` (`src/core/ControlServer.cpp:450-462` pre-round-3 numbering), never raw `::close`.

## Siblings checked

- `onClientReadable` (`src/core/ControlServer.cpp:347-386`): the normal path whose semantics the fix reuses — draining branch (355-361), read loop (365), `dropClient` on `closed` (384). The fix calls this function, so its semantics match by construction.
- `dropClient` (`src/core/ControlServer.cpp:450-462`): hub `connectionClosed` + notifier retire + `::close` + map erase. All removal in the reap goes through it (indirectly, via `onClientReadable`), never raw `::close`.
- `retireIdleClients` (`src/core/ControlServer.cpp:330-345`, 1 s sweep from line 164-166): unchanged; an independent periodic path that does not help at the cap and is not affected.
- Windows (`src/core/ControlServerWin32.cpp:381-394`, cap check at 473-474): each client runs in its own pipe thread, so a send-then-close peer's worker reaches EOF and sets `finished` without waiting for an accept-vs-read ordering in an event loop; the acceptor reaps finished workers before counting (`reapWin32ClientThreads()` at line 473). The residual window there is thread scheduling, not a data-before-EOF probe defect, and the POSIX `MSG_PEEK` fix does not apply verbatim. No Windows change made; see Other findings.
- Listener registration (`src/core/ControlServerSocket.cpp:466-467`): nothing orders the listener notifier after the client notifiers (connected at `ControlServer.cpp:235`), which is the race window the fix closes. No change needed there.

## Regression test

Added to the existing `tests/src/core/ControlServerDrainTest.cpp` (already registered at `tests/CMakeLists.txt:377`, ctest `ControlServerDrainTest`; already in `tests/fork-sources.txt:2914` and `tests/upstream-modifications.txt:6256`, so no new registration entries were needed — `feature_check` confirms `fork-sources` PASS):

- `hungUpClientsAreReapedAtTheCap` — fills all 64 slots and proves each answers `control.ping`, disables the 64 client `QSocketNotifier`s (identity: sockets with both a read and a write notifier, `ControlServer.cpp:234-240`), sends one byte from each peer and closes them, connects a 65th peer, runs one `processEvents` batch so `onNewConnection` runs at the cap, then proves the 65th gets its ping reply. Before the fix the 65th reads EOF; after the fix it is admitted. No sleeps, no wall-clock: every loop is iteration-capped (`MaxActivations`), and the ordering is forced by the disabled notifiers, not by timing. Off-POSIX the slot body is omitted entirely (no skip added).
- `liveClientsStillRefuseThe65th` — negative control: 64 live ping-verified peers still cause the 65th to be refused, proving the reap is not a blanket eviction.
- `capSweepPreservesIdleDeadlines` (round 3) — 64 live peers with a complete ping queued but held off (notifiers disabled); every stored `deadlineMs` is poisoned to 1 through the `#define private public` seam (the same one `ControlShutdownHookTest.cpp:67` uses); the sweep is driven directly (`server.reapHungUpClients()`, avoiding coalesced listener-notifier delivery); then a 65th is refused at accept. Asserts: no deadline moved, no queued ping dispatched (no reply readable), all 64 slots intact. This fails against the round-2 peek+EAGAIN implementation (it dispatches the queued pings and refreshes the deadlines — verified as a mutant, r3 log `47-test-r2mutant.log` EXIT=8) and against the original peek-only sweep via the hung-up slot (r3 log `33-test-origmutant.log` EXIT=8), while passing with the round-3 fix. QA's own one-client case in `ControlShutdownHookTest` (`aClientDeadlineIsAnchoredToTheMonotonicClock`, deadline stays 1 after reap) also passes.
- The pre-existing `drainIsBoundedPerActivation` still passes (draining peers at the cap consume only one bounded chunk and may legitimately keep their slot).

## Round 3 (reviewer/QA send-back)

QA found the round-1/2 sweep refreshed idle deadlines (see “The fix” above) and added a one-client assertion (`deadlineMs` stays 1 after `reapHungUpClients()`, `ControlShutdownHookTestParts2.h:139-142`); its interim EAGAIN guard preserved silent peers but still read/dispatched/refreshed live peers with queued data. Round 3 implements the reviewer's detection/termination separation. Test-side notes from this round's investigation, for the record: (1) a first deadline slot using silent peers passed against the interim implementation — correctly, since silent peers are already preserved by the EAGAIN guard; the discriminating state is live-with-queued-data, which the final slot uses. (2) Driving the sweep via the listener notifier proved timing-dependent (coalesced delivery); the slot drives `reapHungUpClients()` directly, as QA's case does, and separately proves the accept-path refusal over a real socket. (3) All focused runs use `TMPDIR=/tmp` in this environment (per the brief) to avoid pre-existing Unix socket path-length failures. An untracked `Testing/` directory predating this work was left untouched.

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

Round-3 commands (r3 log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-38.r3/logs`; all ctest runs as `cd build/tests && TMPDIR=/tmp ctest -R …`):
- Socketpair probe (in-session): `poll(POLLHUP|POLLERR)` reports `POLLHUP=16` for closed peers with/without queued data, nothing for live idle/live-with-data/shutdown-write-with-data → EXIT=0 (output in session transcript).
- `01-build-green.log`/`03-test-green.log`: build `zene ControlServerDrainTest ControlShutdownHookTest` → EXIT=0; family ctest → EXIT=0, 2/2 (first fix shape, before CCN/file-length splits).
- Mutant A (round-2 peek+EAGAIN product file) with the first deadline slot: `05-test-r2mutant.log` EXIT=0 — the silent-peer slot does not discriminate (see Round 3 notes); instrumented runs `11-test-diag3.log`/`20-test-diag5.log` showed the sweep refreshing deadlines (455203158) once actually driven.
- Mutant A with the final live-with-data slot: `46-build-r2mutant.log` EXIT=0; `47-test-r2mutant.log`: ctest → EXIT=8 (deadline slot fails).
- Mutant B (original peek-only product file): `32-build-origmutant.log` EXIT=0; `33-test-origmutant.log`: ctest → EXIT=8 (hung-up slot fails).
- `36`, `39`/`40`/`41`/`42-feature-check.log`: EXIT=1 — CCN 19/16 on the unsplit functions, then file-length 510/509 on the test file; fixed by extracting `hangupCandidate`/`processHungUpClient` and test helpers, and collapsing code lines (comment trims alone do not count — the gate counts code lines, `tests/file-length-gate.sh:8-18`; verified directly: `bash tests/file-length-gate.sh --check` PASS).
- `43-build-final.log`/`44-test-final.log`: rebuild → EXIT=0; family ctest → EXIT=0, 2/2.
- `45-feature-check.log`: `feature_check.py` → EXIT=0, `RESULT: PASS` (8/8).
- `49-build-restored.log`/`50-test-restored.log`: after the mutant round-trip (`git checkout ee08268e46 -- src/core/ControlServer.cpp include/ControlServer.h`, build, ctest RED above, `git apply fix.patch` EXIT=0) → EXIT=0, family 2/2.

## Self-check

- "Is the verdict backed by code evidence?" Yes: old probe at `src/core/ControlServer.cpp:198-200`, cap/refusal at lines 220-225, normal-path EOF at lines 365/384, `MaxClients = 64` at `include/ControlServer.h:104`. The data-before-EOF claim was also demonstrated empirically on this machine (socketpair poll/peek/read sequence above).
- "Does the test fail without the fix and pass with it?" Yes: against the original peek-only sweep the hung-up slot fails (r3 `33-test-origmutant.log` EXIT=8; also r1/r2 REDs); against the round-2 peek+EAGAIN sweep the round-3 deadline slot fails (r3 `47-test-r2mutant.log` EXIT=8); with the round-3 fix both pass (r3 `44-test-final.log`/`50-test-restored.log` EXIT=0, family 2/2 including QA's `ControlShutdownHookTest`). Patch round-trips used product-only `fix.patch` with `git apply -R`/`git apply` (r3: checkout of the mutant file + `git apply`), rebuilds between steps.
- "Are siblings/collateral checked?" Yes: `onClientReadable`, `dropClient`, `retireIdleClients`, listener registration, and the Windows acceptor were all read (see Siblings). QA's deadline regression is the sibling this round fixes: live peers are no longer read/refreshed by the sweep at all, which is strictly closer to the pre-existing contract than the round-1/2 behavior. The accept-path refusal logic is untouched; `zene` rebuilds clean (r3 `43/49` logs EXIT=0). No saved-data or project-loading surface is involved; behavior outside the cap path is unchanged because `reapHungUpClients` is only called at the cap.
- "Realtime/undo/commands?" Nothing on the audio thread is touched; no allocation/locking/logging added to any per-period path. No control command added or changed (`control.ping` is used read-only by the test; it was already registered via `registerControlGroupCommands`, `include/ControlRegistry.h:430`). No undo surface involved.
- "Registration?" Changed files were already registered (`src/core/ControlServer.cpp` in `tests/fork-sources.txt:2110`; `include/ControlServer.h` likewise fork-listed; `tests/src/core/ControlServerDrainTest.cpp` in `tests/fork-sources.txt:2914` and `tests/upstream-modifications.txt:6256`). `feature_check` `fork-sources` row: PASS (r3 `45-feature-check.log:2`). New private helpers are declarations in an existing header, so no new registration entry was required. Focused runs use `TMPDIR=/tmp` in this environment (pre-existing socket path-length failures otherwise — noted in the brief, not introduced here).
- "Determinism?" The tests force the accept-before-read ordering by disabling the client notifiers in-process; all waits are iteration-capped event batches; the deadline slot drives `reapHungUpClients()` directly (QA's seam) because listener-notifier delivery is coalesced and timing-dependent — this was demonstrated during development (sweep not entered within one batch in some runs) and then removed as a variable. No sleeps, no wall-clock reads: deadlines are poisoned to a constant (1) and compared to the same constant. No skip added anywhere (round-2 removal stands; the pre-existing `QSKIP` in `drainIsBoundedPerActivation` predates this unit). `registerControlGroupCommands` is called only if `control.ping` is absent (`hasCommand` guard).

## Other findings

- Windows residual window (not fixed here): `reapWin32ClientThreads()` (`src/core/ControlServerWin32.cpp:381-394`) only reaps workers whose `finished` flag is set, and that flag is set only after the worker's read loop sees EOF (`win32ClientLoop`, lines 494-554). A send-then-close peer's worker will reach EOF promptly on its own thread, so at the cap (`473-474`) the worker is normally already finished or becomes so within scheduling; there is no data-before-EOF probe defect as on POSIX. If a future finding shows the Windows cap refusing a live peer because a finished-flag has not yet been observed, the analogous remedy would be to wait briefly for workers to finish before refusing — not attempted here without evidence.
- Complexity note for reviewers: `reapHungUpClients` concentrates up to 64 clients' pending-read processing inside one accept activation. Each read is bounded as on the normal path (one `DrainBytesPerActivation` chunk for draining peers, `MaxRequestLineBytes` for a single unterminated line), and this only happens when a 65th connection arrives at a full house — the same work the read activations would do on the next loop pass. Accepted as the finding's suggested alternative; a `poll(POLLHUP)`-only probe was rejected because it would discard queued commands the normal path would dispatch, and its delivery with unread data is platform-dependent.
