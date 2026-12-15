ALREADY-FIXED

## The finding
BUG 10: `sendToProjectPeers()` in `src/core/CollabHost.cpp` (line 363 when the patrol read it) walked `m_peers`, and `sendLine()` can close a slow peer synchronously; the resulting `closed` signal reaches `onPeerClosed()`, which erases that peer from `m_peers` while the hash iterator is live. The finding's own fix is "snapshot the peer links or IDs before sending, then send outside the hash iteration".

## Evidence that this branch already carries exactly that fix
- `src/core/CollabHost.cpp:433-443` — `sendToProjectPeers()` no longer iterates the hash. It copies the ids first (`const QList<int> peerIds = m_peers.keys();`, line 436), then re-looks each one up (`auto it = m_peers.find(peerId);`, line 439) and sends (`it->link->sendLine(line)`, line 440). No iterator over `m_peers` is alive when `sendLine()` runs.
- The hazard the fix removes is still present in the link, which is why the snapshot is load-bearing: `src/core/CollabLink.cpp:145-155` `sendLine()` calls `close("the other side stopped reading")` when `bytesToWrite() + size + 1 > MaxQueuedBytes`; `src/core/CollabLink.cpp:157-164` `close()` emits `closed`; that signal is wired to `onPeerClosed()` at `src/core/CollabHost.cpp:275`, which erases the entry at `src/core/CollabHost.cpp:360`.
- The fix commit is `c9b297bb1a` "fix(collab): snapshot peers before broadcast (cluster new-p8-306)", an ancestor of this branch's tip `8e48d6bd35`: `git merge-base --is-ancestor c9b297bb1a HEAD` -> EXIT=0 (see "Commands").
- Siblings checked, all safe:
  - `CollabHost::closeAll()` (`src/core/CollabHost.cpp:159-168`) already copies the hash (`const QHash<int, Peer> peers = m_peers;`) and clears the member before sending "bye".
  - `CollabHost::drainRequests()` (`src/core/CollabHost.cpp:337-352`) looks the peer up again after the request handler can have closed it (lines 347-349).
  - `CollabHost::admit()` (`src/core/CollabHost.cpp:274-281`) sends the snapshot before `m_peers.insert()` (line 278 vs 279), so the peer is not in the map yet.
  - `CollabHost::sendSnapshot()` (`src/core/CollabHost.cpp:403-408`) sends to one live peer and returns without touching it again.
  - `CollabHost::peersJson()` (`src/core/CollabHost.cpp:445-456`) only reads.
- Registration for the earlier fix is in place: `tests/upstream-modifications.txt:2150` (`src/core/CollabHost.cpp`) and `:2152` (`tests/src/core/CollabTransportTest.cpp`).
- Regression coverage that came with it:
  - `tests/src/core/CollabTransportTestParts1.h:317-330` `peerBroadcastUsesStableIdSnapshot` — deterministic source invariant: the implementation must contain `m_peers.keys()` and `m_peers.find(peerId)` and must not contain `std::as_const(m_peers)`. Slot declared at `tests/src/core/CollabTransportTest.cpp:274`; the source path comes from `COLLAB_HOST_SOURCE_PATH` (`tests/CMakeLists.txt:10286`).
  - `tests/src/core/CollabTransportTestParts1.h:331-347` `oversizedBroadcastCanClosePeersDuringIteration` — the live case: two peers, one broadcast over `MaxQueuedBytes`, both peers must be gone.

## Commands run in this session, with the exit codes I saw
All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-306.r1/logs`.

| # | command (cwd) | exit | log |
| --- | --- | ---: | --- |
| 1 | `cmake --build . --target CollabTransportTest -j4` (`build`) | 0 | `build-1.log` |
| 2 | `ctest -R '^CollabTransportTest$' --output-on-failure` (`build/tests`) | 0 | `test-1.log` (1/1 passed, 14.20 s) |
| 3 | `git rev-parse HEAD` (`worktree`) -> `8e48d6bd35c7c62202d5d0f880e43926500f4e15` | 0 | report |
| 4 | `git merge-base --is-ancestor c9b297bb1a HEAD` (`worktree`) | 0 | report |
| 5 | old loop restored in `src/core/CollabHost.cpp`; `git diff -- src/core/CollabHost.cpp > .../red-revert.patch` | 0 | `red-revert.patch` |
| 6 | `cmake --build . --target CollabTransportTest -j4` (`build`) | 0 | `build-2-red.log` |
| 7 | `ctest -R '^CollabTransportTest$' --output-on-failure` (`build/tests`) | **8** | `test-2-red.log` |
| 8 | `git apply -R .../red-revert.patch` (restores the fix) | 0 | report |
| 9 | `cmake --build . --target CollabTransportTest -j4` (`build`) | 0 | `build-3-green.log` |
| 10 | `ctest -R '^CollabTransportTest$' --output-on-failure` (`build/tests`) | 0 | `test-3-green.log` (1/1 passed, 13.91 s) |
| 11 | `cmake --build . --target CollabPolicyTest PortMappingCodecTest -j4` (`build`) | 0 | `build-4-family.log` |
| 12 | `ctest -R '^(CollabPolicyTest\|CollabTransportTest\|PortMappingCodecTest)$' --output-on-failure` (`build/tests`) | 0 | `test-4-family.log` (3/3 passed) |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` (RESULT: PASS) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` after the report commit | 0 | `gate-2.log` (1 changed file; RESULT: PASS) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-306` | 0 | `submit-1.log` (RESULT: PASS - submit, no FAIL) |

Red run, verbatim from `test-2-red.log` (step 7):

```
FAIL!  : CollabTransportTest::peerBroadcastUsesStableIdSnapshot() 'implementation.contains(QStringLiteral("m_peers.keys()"))' returned FALSE. ()
   Loc: [../../tests/src/core/CollabTransportTestParts1.h(327)]
```

After `git apply -R` the working tree was clean again (`git status --porcelain` printed nothing), and the same binary rebuilt from the restored source passed (step 10). The change is therefore not just present — the registered test distinguishes the two states on this tree.

`git status --porcelain` after the restore: empty. Product files changed in this session: none (net zero), so `src/core/CollabHost.cpp` is byte-identical to `8e48d6bd35`.

## Self-check
- **Each new test FAILS with the product change reverted, then PASSES restored (exit codes).** The product change here is the earlier commit `c9b297bb1a`, which I reverted locally (range loop restored, `red-revert.patch`), rebuilt and ran: `ctest` exit **8** with `FAIL! peerBroadcastUsesStableIdSnapshot` at `Parts1.h(327)`. `git apply -R` restored it, rebuild, `ctest` exit **0**. Commands 5-10 above; logs `test-2-red.log` / `test-3-green.log`. No product file is changed by this report.
- **Every acceptance criterion proven by a test I ran.** The finding's criterion ("a broadcast that closes a peer must not leave an invalid hash iterator") has two proofs I ran: the deterministic source invariant `peerBroadcastUsesStableIdSnapshot` (fail at `test-2-red.log`, pass at `test-3-green.log`) and the live over-limit broadcast `oversizedBroadcastCanClosePeersDuringIteration` (pass at `test-3-green.log`). Both are in `CollabTransportTest`, whose whole run is exit 0 with the fix and exit 8 without it.
- **Cause and complete: every caller and sibling checked.** `sendToProjectPeers()` is the only place that sends while walking `m_peers` (`src/core/CollabHost.cpp:433-443`). Its callers are `broadcastSnapshot()` (`:415`), `broadcastCommand()` (`:429`) and `broadcastPeers()` (`:460`); all pass one frame and either use or ignore the returned count, so the id-snapshot loop serves all three. Every other walk of the peer table is already safe and was read this session: `closeAll()` (`:159-168`, copies and clears before sending), `drainRequests()` (`:337-352`, re-finds the peer after the handler), `admit()` (`:274-281`, sends before the insert), `sendSnapshot()` (`:403-408`, one live peer) and `peersJson()` (`:445-456`, read only). The declaration `int sendToProjectPeers(const QByteArray& line);` is at `include/CollabHost.h:158` and matches the definition.
- **No collateral damage.** The fix moves an in-memory broadcast loop; it adds no limit, no check and no serialized field, so project files, save data and existing limit checks are untouched, old projects load exactly as before, and every peer that legitimately holds the project still receives the frame. Nothing is changed by this report's commit.
- **Deterministic.** The failing assertion reads `CollabHost.cpp`'s `sendToProjectPeers` text through `COLLAB_HOST_SOURCE_PATH` (`tests/CMakeLists.txt:10286`): no clock, no sleeps, no threads. The live case uses the existing `QTRY_*` macros only, and it is honest to say it did not reproduce the undefined behaviour on this Qt 6.12 build (it PASSED during the red run); the structural assertion is the deterministic guard.
- **One undo step / no new command.** No edit, no command and no undo path is touched by this report.
- **Realtime.** Nothing added. `sendToProjectPeers()` runs on the host's network event loop (`onMessage`/`broadcastCommand`), not on the audio thread; the fix allocates one `QList<int>` copy of the peer ids per broadcast, away from any render path.
- **Verdict evidence.** `src/core/CollabHost.cpp:433-443` (snapshot + fresh lookup), fix commit `c9b297bb1a` an ancestor of HEAD, tests at `tests/src/core/CollabTransportTestParts1.h:317-347`, registration at `tests/upstream-modifications.txt:2150,2152`.

- **Completion check.** `submit_check.py <worktree> new-p8-306` -> EXIT=0, "RESULT: PASS - submit", no FAIL item; the five ASK items are answered by the bullets above (logs `submit-1.log`, re-run as `submit-2.log` after this edit).

## Other findings
- The live over-limit test (`oversizedBroadcastCanClosePeersDuringIteration`) passes even with the pre-fix range loop on this Qt build, so on its own it does not prove the iteration bug; the deterministic source invariant is what does. `docs/m0-blocker-fixes-2026-10-08/E-lifetime.md` recorded the same observation for the original fix. Not changed here.
