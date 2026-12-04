FIXED

# Cluster new-p17-252 - leaving clears the peer list without notifying its listeners

**Verdict: FIXED** (the finding is REAL; it is not one of the AGENTS.md "by design" behaviours).

## The bug, confirmed at the branch base

`CollabClient::leave()` cleared the cached peer list and returned without `peersChanged()`, while the two other
paths that clear the same list emit it. Line numbers from `git show HEAD:src/core/CollabClient.cpp`:

| path | clears the list | emits `peersChanged()` |
| --- | --- | --- |
| `leave()` | 163 | none - its last statement is the state change at 169 |
| `onClosed()` (transport close) | 199 | 200 |
| `onBye()` (host goodbye) | 322 | 323 |

The host side already does it the reported way: `CollabHost::stop()` clears at
[src/core/CollabHost.cpp](../../src/core/CollabHost.cpp):160 and emits at :168, guarded by `if (!peers.isEmpty())`.

Who is hurt: a listener that refreshes its peer list from `peersChanged()`. The panel is wired that way -
[src/gui/CollabPanel.cpp](../../src/gui/CollabPanel.cpp):158 refreshes on `CollabSession::changed`, and
[src/core/CollabSession.cpp](../../src/core/CollabSession.cpp):258 connects `CollabClient::peersChanged` to that
signal. The Leave button is [CollabPanel.cpp:156](../../src/gui/CollabPanel.cpp). So after a manual leave the
client's list is empty but the notification the panel listens for never arrives.

## The fix (at the cause, one place)

[src/core/CollabClient.cpp:163-173](../../src/core/CollabClient.cpp): `leave()` now remembers whether the list had
entries, clears it, and emits `peersChanged()` when it did - the same guarded shape as `CollabHost::stop()`.

- The emit is after the `setState(State::Idle, ...)` call on purpose: a listener that joins again from its handler
  would otherwise have its new `Connecting` state overwritten by the rest of this call. The comment in the code says so.
- A second `leave()` on an empty list announces nothing, so a listener is not woken for a change that did not happen
  (the regression test asserts this too).

Callers and siblings walked:

- `CollabClient::join()` calls `leave()` first ([CollabClient.cpp:116](../../src/core/CollabClient.cpp)); a reset
  before a new attempt now announces the cleared list, which is exactly what a listener needs.
- `~CollabClient()` calls `leave()` ([CollabClient.cpp:90-92](../../src/core/CollabClient.cpp)). Emitting from a
  destructor-reachable path is the established pattern here: `~CollabHost()` calls `stop()`, which emits
  ([CollabHost.cpp:124-126, 168](../../src/core/CollabHost.cpp)). In the session teardown the list is already empty
  by then, so the destructor stays silent: `CollabSession::resetToIdle()` calls `m_client->leave()` at :165 before
  `m_client.reset()` at :168 ([CollabSession.cpp](../../src/core/CollabSession.cpp)).
- The other clearing path, `onPeers()`, replaces the list and always emits
  ([CollabClient.cpp:310](../../src/core/CollabClient.cpp)); unchanged.
- `CollabHost::stop()` already had the guard; unchanged.

Scope: no control command was added or changed (`collab.leave` keeps its `NotMutating` class at
[src/core/ControlReversibilityTableCollab.cpp:57](../../src/core/ControlReversibilityTableCollab.cpp)), no undo
state, and nothing here runs on the audio thread - `CollabClient` lives on the GUI thread and the change touches no
render, play or process code.

## Regression test

`CollabTransportTest::leaveClearsPeers` - declared at
[tests/src/core/CollabTransportTest.cpp:236](../../tests/src/core/CollabTransportTest.cpp), defined at
[tests/src/core/CollabTransportTestParts1.h:115](../../tests/src/core/CollabTransportTestParts1.h). It joins a real
in-process TLS-PSK host on 127.0.0.1, waits for the peer list to hold the connected peer, then leaves and requires:
state `Idle`, an empty list, exactly one `peersChanged()`; then a second `leave()` must not add a second signal.

Determinism: the join handshake is awaited with `QTRY_*` conditions (event-loop polling capped at 10 s, the same
helpers the sibling close/goodbye regressions use), the peer list is awaited the same way before the spy is cleared,
and the observed `leave()` transition itself is synchronous - no sleeps, no wall-clock thresholds, no injected
timestamps needed. The assertion the bug fails is a plain `QCOMPARE(peersChanged.size(), 1)` at Parts1.h:128.

## Commands run, with their exit codes

Every log is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-252.r1/logs`.

| Step | Command | Log | Exit |
| --- | --- | --- | ---: |
| baseline suite, before any change | `cd build/tests && { ctest -R "^CollabTransportTest$" --output-on-failure -V; echo EXIT=$?; } > .../test-0-baseline.log 2>&1` | test-0-baseline.log | 0 (43 passed, 0 skipped) |
| build test for RED | `cmake --build build --target CollabTransportTest -j4` | build-2-red.log | 0 |
| RED, test only, product code untouched | `ctest -R "^CollabTransportTest$" --output-on-failure -V` | test-1-red.log | 8 (43 passed, 1 failed: `leaveClearsPeers` - Actual `peersChanged.size()` 0, Expected 1, Parts1.h:128) |
| build with the fix | `cmake --build build --target CollabTransportTest -j4` | build-3-green.log | 0 |
| GREEN | `ctest -R "^CollabTransportTest$" --output-on-failure -V` | test-2-green.log | 0 (44 passed, 0 failed, 0 skipped) |
| reverse patch | `git diff -- src/core/CollabClient.cpp > .../fix.patch && git apply -R .../fix.patch` | fix.patch | 0 |
| rebuild without the fix | `cmake --build build --target CollabTransportTest -j4` | build-4-reversed.log | 0 |
| RED again (4b) | `ctest -R "^CollabTransportTest$" --output-on-failure -V` | test-3-reversed-red.log | 8 (same assertion, Actual 0 / Expected 1) |
| reapply the fix | `git apply .../fix.patch` | fix.patch | 0 |
| rebuild with the fix | `cmake --build build --target CollabTransportTest -j4` | build-5-reapplied.log | 0 |
| GREEN again (4b) | `ctest -R "^CollabTransportTest$" --output-on-failure` | test-4-reapplied-green.log | 0 (1/1 passed) |
| dependent targets incl. `zene` | `cmake --build build --target zene CollabPolicyTest CollabPanelTest -j4` | build-6-family.log | 0 |
| collab family | `ctest -R "^CollabTransportTest$|^CollabPolicyTest$|^CollabPanelTest$" --output-on-failure` | test-5-family.log | 0 (3/3 passed) |
| end-to-end leave through the control socket | `ctest -R "^ControlCollab$" --output-on-failure` | test-6-controlcollab.log | 0 (1/1 passed; it drives `collab.leave` at tests/control-collab.py:176,182) |
| gates, working tree | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-1-feature_check.log | 0 (`RESULT: PASS`; all eight gates PASS) |
| gates, committed tree | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-2-post-commit.log | 0 (`RESULT: PASS`, 4 changed files, all eight gates PASS) |

## Self-check

Answers to the `submit_check.py` ASK items.

1. **The regression test FAILS with the product change reverted and PASSES with it.** Yes, both ways round.
   Test-only build: `test-1-red.log` exit 8 (`Actual (peersChanged.size()): 0`, `Expected (1): 1`,
   Parts1.h:128). With the fix: `test-2-green.log` exit 0. Reversal proof per the procedure:
   `git apply -R fix.patch` (exit 0), rebuild (exit 0), `test-3-reversed-red.log` exit 8 (same assertion),
   `git apply fix.patch` (exit 0), rebuild (exit 0), `test-4-reapplied-green.log` exit 0.
2. **The test is deterministic.** No sleep, no wall-clock threshold and no timing race decides the result. The
   handshake and the peer list are awaited with `QTRY_VERIFY_WITH_TIMEOUT` / `QTRY_COMPARE_WITH_TIMEOUT`
   (condition polling on the event loop), and the transition the test is about - `leave()` - is synchronous, so the
   two `QCOMPARE`s after it are immediate. There is no seam to inject because `leave()` takes no input.
3. **The fix is at the cause and complete.** `leave()` itself is the cause and the only path that cleared the list
   silently; `onClosed()` (CollabClient.cpp:204) and `onBye()` (:327) already emit, `onPeers()` (:310) always emits,
   and `CollabHost::stop()` ([CollabHost.cpp:168](../../src/core/CollabHost.cpp)) was already guarded exactly as
   the fix guards `leave()`. The callers of `leave()` - `join()` (:116) and `~CollabClient()` (:92), reached from
   `CollabSession::resetToIdle()` at CollabSession.cpp:165 - were each walked; the destructor path stays silent
   because the session empties the list before `m_client.reset()` at :168, and `~CollabHost()` setting that
   precedent (CollabHost.cpp:124) shows an emitting destructor path is accepted in this code.
4. **No collateral damage.** Nothing about stored data changes: no save, project or wire format is touched, so old
   projects load as before and no limit or check was added that another caller could exceed. The extra notification
   is an in-memory signal whose listeners only re-read state: the whole collab family still passes
   (`CollabTransportTest` 44/44, `CollabPolicyTest`, `CollabPanelTest` - test-5-family.log exit 0) and the
   end-to-end control test that really calls `collab.leave` passes too (test-6-controlcollab.log exit 0).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, and the pre-fix file at
   `git show HEAD:src/core/CollabClient.cpp` shows `leave()` clearing at :163 with no `emit peersChanged()` in its
   body while :200 and :323 do emit.

Also checked for the Definition of done: no control command added (the `ControlCommandsSnapshot` canary is
untouched), one honest undo step (no undo code touched), and no audio-thread code path is involved.

The gates were run twice: on the working tree before the commit (`gate-1-feature_check.log`) and again on the
committed tree (`gate-2-post-commit.log`); both printed `RESULT: PASS` with exit 0. `submit_check.py` reports
`RESULT: PASS - submit` (submit-check-1.log).

## Other findings (not fixed here)

- `CollabTransportTest::init()` (tests/src/core/CollabTransportTestParts1.h:27-29) skips the entire suite when the
  platform has no TLS-PSK backend. That is pre-existing, not added here; on this machine the suite ran 44 passed,
  0 skipped, so the regression is real here. A platform without ECDHE-PSK would skip it.
