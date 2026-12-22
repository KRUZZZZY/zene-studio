FIXED

Cluster new-p8-308 — the join limiter retains entries for every source address.

## Verdict evidence

REAL. Pre-fix, `JoinLimiter::entryFor` (`src/core/CollabHost.cpp:94` at base f014192e8) inserted into
`m_entries` for every new source address and only reset the counters when that same address returned
after `WindowMs`; nothing ever erased an address, so a host reachable from many distinct addresses
accumulated one permanent `QHash` entry per address. The post-fix code is at
`src/core/CollabHost.cpp:94` (`pruneExpired`), `:106` (`makeRoom`) and `:124` (`entryFor`), with
`MaxTrackedAddresses`/`trackedCount()` at `include/CollabHost.h:82` and `:88`.

Fix, at the cause in `JoinLimiter::entryFor`: when a new address arrives (the only moment the table
grows), `makeRoom` first drops every entry whose window has expired *and* whose ban has elapsed — the
same expiry the existing window reset applies, so a still-banned address is never forgotten early —
and, if the table is still at `MaxTrackedAddresses` (1024), evicts the oldest entry (earliest
`windowStart`, smallest address on ties so the choice does not depend on hash order). Returning
addresses are untouched: their counters, window reset and ban semantics are exactly as before, which
the pre-existing `joinLimiterBoundsAttemptsAndFailures` case still proves.

Test matrix: normal path (existing limiter case: attempt/failure limits and ban expiry, still
passes); failure path (a banned address stays tracked and refused while expired neighbours are
pruned, then is admitted after its ban and window expire); exhaustion (1024+ distinct fresh addresses
leave exactly `MaxTrackedAddresses` tracked, and the oldest, attempt-exhausted address is evicted and
readmitted); reconfiguration (none — the limiter is in-memory session state with no save/load, and no
setting changes it); audio-thread constraints (the limiter runs only on the UI-thread accept path in
`CollabHost::acceptDescriptor`/`onHandshakeFailed`; nothing on an audio path changed); platforms
(built and tested on this Linux/Qt 6.12 box; portable C++/QtCore only).

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-308.r1/logs`.

| Phase | Exact command | EXIT | Log |
| --- | --- | ---: | --- |
| RED build (test + header accessor, old logic) | `cmake --build build --target CollabTransportTest -j4 > …/logs/build-1.log 2>&1; echo EXIT=$?` | 0 | build-1.log |
| RED run (must fail) | `ctest -R '^CollabTransportTest$' --output-on-failure > …/logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | 8 | test-1.log — `joinLimiterPrunesExpiredAddresses`: Actual trackedCount 51, Expected 1 |
| GREEN build | `cmake --build build --target zene CollabTransportTest -j4 > …/logs/build-2.log 2>&1; echo EXIT=$?` | 0 | build-2.log |
| GREEN run | `ctest -R '^CollabTransportTest$' --output-on-failure > …/logs/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 | test-2.log |
| GREEN, named cases | `QT_QPA_PLATFORM=offscreen ./build/tests/CollabTransportTest joinLimiterPrunesExpiredAddresses joinLimiterBoundsAttemptsAndFailures > …/logs/test-2b.log 2>&1; echo EXIT=$?` | 0 | test-2b.log |
| 4b remove fix | `git diff -- include/CollabHost.h src/core/CollabHost.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch; echo EXIT=$?` | 0 | fix.patch |
| 4b rebuild without fix | `rm -f build/tests/CollabTransportTest; cmake --build build --target CollabTransportTest -j4 > …/logs/build-3.log 2>&1; echo EXIT=$?` | 2 | build-3.log — no member `trackedCount`/`MaxTrackedAddresses` |
| 4b run without fix | `ctest -R '^CollabTransportTest$' --output-on-failure > …/logs/test-3.log 2>&1; echo EXIT=$?` (from `build/tests`) | 8 | test-3.log |
| 4b restore fix | `git apply …/logs/fix.patch; echo EXIT=$?` | 0 | — |
| 4b rebuild with fix | `cmake --build build --target zene CollabTransportTest -j4 > …/logs/build-4.log 2>&1; echo EXIT=$?` | 0 | build-4.log |
| 4b run with fix | `ctest -R '^CollabTransportTest$' --output-on-failure > …/logs/test-4.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 | test-4.log |
| Family build | `cmake --build build --target CollabPolicyTest CollabPanelTest -j4 > …/logs/build-5.log 2>&1; echo EXIT=$?` | 0 | build-5.log |
| Family run | `ctest -R 'Collab' --output-on-failure > …/logs/test-5.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 | test-5.log — 4/4 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-308 > …/logs/gate-1.log 2>&1; echo EXIT=$?` | 0 | gate-1.log — RESULT: PASS (all 8 rows PASS) |

Note on the 4b proof: reverting the product patch also removes the `trackedCount()` accessor the test
reads, so the rebuild without the fix fails to compile (build-3.log, EXIT 2) and ctest then fails
(test-3.log, EXIT 8). The assertion-level proof that the *logic* is what the test catches is the RED
run above: with the pre-fix limiter logic (only the accessor added), the same test fails by assertion,
Actual 51 vs Expected 1 (test-1.log, EXIT 8).

## Self-check

- Regression test fails without the fix and passes with it: RED `ctest -R '^CollabTransportTest$'` EXIT 8
  (Actual trackedCount 51, Expected 1, test-1.log); GREEN EXIT 0 (test-2.log, test-4.log). The 4b
  patch-revert cycle: rebuild EXIT 2 / ctest EXIT 8 without the fix (build-3.log, test-3.log), EXIT 0
  restored (build-4.log, test-4.log).
- Deterministic: yes. The test injects timestamps through the existing `admit(address, nowMs)` /
  `recordFailure(address, nowMs)` seam (`tests/src/core/CollabTransportTestParts2.h:450`); no sleeps, no
  wall clock, no sockets. `git` worktree-local state only.
- Fix at the cause, complete: growth happened only in `JoinLimiter::entryFor` (`src/core/CollabHost.cpp:124`),
  and pruning/capping now happens at that single insertion point, covering both entry paths
  (`admit` at `:134` and `recordFailure`, which both call `entryFor`). Callers checked:
  `CollabHost::acceptDescriptor` calls `admit`, `CollabHost::onHandshakeFailed` calls `recordFailure`;
  no other `JoinLimiter` users exist in the tree (fff grep for `JoinLimiter` finds only CollabHost and
  the transport test), and `CollabHost::stop()` deliberately keeps the limiter across restarts, whose
  stale entries the new pruning now clears opportunistically.
- No collateral damage: windows, attempt/failure limits and ban durations are unchanged (existing
  `joinLimiterBoundsAttemptsAndFailures` passes, test-2b.log); the limiter is never persisted, so no
  project or saved data is affected; the 1024-address cap only evicts the oldest tracked address when
  a flood of distinct addresses arrives — `MaxPeers` is 8, so legitimate collaboration traffic (a
  handful of peers) never approaches it. Realtime/undo/commands: the limiter runs on the UI thread in
  the accept path (`src/core/CollabHost.cpp` header comment: everything runs on the UI thread, nothing
  touches an audio path); no control command was added and no audio-path function changed.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — verdict is FIXED; the pre-fix code cited
  above (`entryFor` inserting without ever erasing) is the evidence the finding was real.

## Other findings

None noticed in this pass.
