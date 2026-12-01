FIXED

new-p16-336: FIXED

Evidence: REAL. `src/core/CollabHost.cpp:326` sent every `hello` line to `CollabHost::rename`, and `rename` (`src/core/CollabHost.cpp:283-287` before this fix) assigned the name and called `broadcastPeers()` unconditionally, which serializes `peersJson()` and writes one `peers` frame to every project-holding peer (`src/core/CollabHost.cpp:463-467`, `:450-461`, `:438-448`). `hello` is dispatched before the request backlog (`:321-331`), so repeats were not counted and not capped: one connected peer sending N hellos cost N full peer-list serializations and N writes per project peer, even with an unchanged name. The client sends exactly one `hello`, as its link comes up (`src/core/CollabClient.cpp:191` in `onEncrypted`); there is no rename API in `CollabClient`/`CollabSession`, so a name belongs to the connection. Fix: the `Peer` records that its one hello was honoured (`include/CollabHost.h:143`, `bool helloSeen`) and `CollabHost::rename` returns before touching the name or the peer list on any later hello (`src/core/CollabHost.cpp:285-289`). `rename` has one caller (`:326`), and the only other unthrottled message kind, `resync`, was already rate-limited (`ResyncIntervalMs`); `cmd` lines go through `MaxBacklog`/`MaxBacklogBytes`. Regression: `CollabTransportTest::repeatedHelloDoesNotRebroadcastThePeerList` (`tests/src/core/CollabTransportTestParts2.h:450-476`), with the peer-name helper at `tests/src/core/CollabTransportTest.cpp:131-136`.

RED (test only, no product change): from the worktree, `cmake --build build --target CollabTransportTest -j4` EXIT=0 (logs/build-1.log); from `build/tests`, `ctest -R CollabTransportTest --output-on-failure` EXIT=8 (logs/test-1.log). Assertion: `FAIL! : CollabTransportTest::repeatedHelloDoesNotRebroadcastThePeerList() Compared values are not the same / Actual (peersChanged.size()): 5 / Expected (0): 0 / Loc: [../../tests/src/core/CollabTransportTestParts2.h(473)]`. The same run totalled `43 passed, 1 failed, 0 skipped`.

GREEN: from the worktree, `cmake --build build --target zene CollabTransportTest -j4` EXIT=0 (logs/build-3.log); from `build/tests`, `ctest -R CollabTransportTest --output-on-failure` EXIT=0 (logs/test-2.log, 1/1 passed).

4b: `git diff -- src/core/CollabHost.cpp include/CollabHost.h > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-336.r1/logs/fix.patch` EXIT=0; `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-336.r1/logs/fix.patch` EXIT=0; `cmake --build build --target zene CollabTransportTest -j4` EXIT=0 (logs/build-4.log); `ctest -R CollabTransportTest --output-on-failure` from `build/tests` EXIT=8 with the same `Actual (peersChanged.size()): 5 / Expected (0)` assertion (logs/test-3-red-no-fix.log). Then `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-336.r1/logs/fix.patch` EXIT=0; the same build command EXIT=0 (logs/build-5.log); the same ctest command from `build/tests` EXIT=0 (logs/test-4-green-with-fix.log). A full `cmake --build build -j4` is refused by the shared guard (`bunny-guard: build a named target: cmake --build build --target <zene|SomeTest>`, logs/build-2.log EXIT=97), so the header's dependents were rebuilt by name: `CollabHost.h` is included only by `src/core/CollabHost.cpp`, `src/core/CollabSession.cpp` and `src/core/CollabSessionSync.cpp` (all in `zene`) and `tests/src/core/CollabTransportTest.cpp` (`CollabTransportTest`).

Affected family: `cmake --build build --target CollabPolicyTest CollabPanelTest -j4` EXIT=0 (logs/build-6.log); `ctest -R Collab --output-on-failure` from `build/tests` EXIT=0, 4/4: CollabPolicyTest, CollabTransportTest, CollabPanelTest, ControlCollab (logs/test-6-collab-family.log). Direct run of the one function: `./CollabTransportTest repeatedHelloDoesNotRebroadcastThePeerList` from `build/tests` EXIT=0 with `PASS : CollabTransportTest::repeatedHelloDoesNotRebroadcastThePeerList()` (logs/test-7-single-function.log).

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-336` EXIT=0 (logs/gates-1.log):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Files committed for new-p16-336: `include/CollabHost.h`, `src/core/CollabHost.cpp`, `tests/src/core/CollabTransportTest.cpp`, `tests/src/core/CollabTransportTestParts2.h`, and this report.

## Self-check

- Regression proof: the test failed without the product change (RED, `peersChanged.size()` 5 vs 0, EXIT=8, logs/test-1.log) and passed with it (GREEN, EXIT=0, logs/test-2.log); the same pair was re-run through a reverse-applied patch (EXIT=8 in logs/test-3-red-no-fix.log, EXIT=0 in logs/test-4-green-with-fix.log).
- Determinism: no sleeps, timers, timestamps or clock. The test joins a real client over loopback, waits for the join's last peer-list frame (`firstPeerName(client.peers()) == "Alice"`), then sends five hellos and a request on the same connection. TCP keeps the order, so the request's reply (`QSignalSpy replies`) proves the host read all five hellos before the assertions run; nothing is inferred from elapsed time.
- Cause and siblings: the fix is in `CollabHost::rename`, the single place a hello changes host state, and its only caller is `onMessage`'s hello branch (`src/core/CollabHost.cpp:326`). The other message kinds are already bounded: `resync` by `ResyncIntervalMs` and its pending slot, `cmd` by `MaxBacklog`/`MaxBacklogBytes`. `admit` still broadcasts the initial peer list, `setPeerRole` and `onPeerClosed` still broadcast, so the peer list keeps flowing outside the hello path.
- Realtime/undo/commands: `CollabHost` runs on the UI thread only (file header comment, `src/core/CollabHost.cpp:27-33`); the change adds no allocation, lock, wait or log to any audio path, touches no undo step, and adds no control command (ControlCommandsSnapshot canary unchanged: no command files edited).
- Collateral: no limit or rejection was added, so no caller can be newly refused. A peer's name is still applied from its hello on every connection, including after a drop and a fresh join; only a repeat on the same connection is now ignored, which the protocol never used (`CollabClient` sends one hello per connection). The wire format, frame shapes and peer-list content are unchanged; projects, saves and loads are untouched (no serialization code in the diff).
- Not-real verdict items: none; this cluster is FIXED, with no ALREADY-FIXED or FALSE-POSITIVE decision.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-336 new-p16-336` result and its ASK items are answered below after the run recorded in `logs/submit-check-1.log`.

## Other findings

- `logs/build-2.log` records that a full `cmake --build build -j4` is refused by the shared build guard; not a defect, just the reason every build here names its targets.
