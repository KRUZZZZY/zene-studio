FIXED

# Cluster 4927: launching a large grid overflows the content queue

Verdict: REAL. Gate step 5 could not run (see "Gates"); everything else below was seen this session.

## Evidence for REAL

- `src/core/SessionPlayback.cpp` `publishSessionSlotContent` pushed one queue command per CELL of the grid, empty cells
  included (`publishSessionCell` -> `SessionScheduler::publishSlotContent` -> `enqueue`, `src/core/SessionScheduler.cpp:235`).
- The queue is `SessionScheduler::CommandQueueCapacity = 256` (`include/SessionScheduler.h:225`); a full push is dropped and
  counted (`SessionScheduler.cpp:243`). The model thread cannot drain it. The grid allows 256 x 512 cells
  (`session.launch_slot` schema, `ControlCommandsSessionLaunch.cpp`).
- `launch_slot` / `launch_scene` / sub-scene launch ignored every push result, so a launch against a full queue reported
  success while content (and even the launch press) was dropped.
- RED measured: a 40x20 grid with 3 content cells published 256 commands (all empties first) and the last content cell never
  arrived.

## Fix

- `publishSessionSlotContent` no longer pushes empty cells (`src/core/SessionPlayback.cpp`); new
  `sessionContentCommandCount(model)` (`include/SessionPlayback.h`) counts the pushes a publish needs. Empty cells that lost
  their content are published at the edit by `syncSessionLauncher` (`src/core/SessionTransitions.cpp:90`), which resets the
  launcher when it cannot fit, and a project load/clear resets the table (`SessionFollow.cpp:490`), so nothing stale is left.
  The table side already treats an empty publish for an unknown cell as a no-op (`SessionPlayback.cpp:78`).
- `launchFitsQueue` (`src/core/ControlCommandsSessionLaunch.cpp`, declared in `ControlCommandsSessionShared.h`) refuses a
  launch with `ControlErrorKind::Busy` BEFORE anything is queued when content + launch presses exceed
  `commandQueueSpace()`. Used by `session.launch_slot`, `session.launch_scene` and the sub-scene launch
  (`ControlCommandsSessionSubScenes.cpp`), the three callers of `publishContentBeforeLaunch`.
- No new control command; nothing on the audio thread changed (model-thread pushes only; no allocation, lock or log added there).
- Not changed: `ControlCommandsSessionAudioRecord.cpp:226` also calls `publishSessionSlotContent`; it benefits from the
  smaller publish and already cancels on a failed `requestLaunch`.
- Behaviour kept: the content table's own 128-cell bound (documented in `SessionPlayback.h`) is untouched, so a grid with more
  content cells than that still launches and renders the cells that fit.

## Regression tests

- `tests/src/core/SessionPlaybackTest.cpp` `aSparseGridLargerThanTheQueuePublishesEveryContentCell`
- `tests/src/core/SessionPlaybackRenderTest.cpp` `aLaunchIsRefusedWhenTheQueueCannotTakeItsContent`

No timing, sleeps or threads: the scheduler is driven with `processAudio` and a fixed clock.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4927.r1/logs)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target SessionPlaybackTest SessionPlaybackRenderTest -j4` | 0 | build-red-1.log |
| RED | `ctest -R '^SessionPlaybackTest$' --output-on-failure` (build/tests) | 8 (aSparseGrid...: 256 vs expected 3, test:466) | test-red-1.log |
| RED | `ctest -R '^SessionPlaybackRenderTest$' --output-on-failure` | 8 (`'!refused.ok' returned FALSE`, test:262) | test-red-2.log |
| GREEN build | `cmake --build build --target zene SessionPlaybackTest SessionPlaybackRenderTest -j4` | 0 | build-green-1.log |
| GREEN | `ctest -R '^SessionPlaybackTest$'` | 0 | test-green-1.log |
| GREEN | `ctest -R '^SessionPlaybackRenderTest$'` | 0 | test-green-2.log |
| Family build | all 31 `Session*` test targets + zene, -j4 | 0 | build-green-2.log |
| Family | `ctest -R Session --output-on-failure` | 8: 37 of 38 passed; `AbletonLinkSessionTest` SIGSEGV in `AbletonLinkSession::numPeers()` (network/multicast test, no file of this change; NOT checked on master) | test-green-3.log |
| 4b | `git diff -- <5 product files> > fix.patch && git apply -R fix.patch` | 0 / 0 | fix.patch |
| 4b rebuild + run reverted | build `build-red-2.log` | 0 | |
| 4b reverted tests | `ctest -R '^SessionPlaybackTest$'` / `'^SessionPlaybackRenderTest$'` | 8 / 8 (both new tests FAIL) | test-red-3.log, test-red-4.log |
| 4b reapply | `git apply fix.patch`, rebuild `build-green-3.log` | 0 / 0 | |
| 4b reapplied tests | same two ctests | 0 / 0 | test-green-4.log, test-green-5.log |

## Gates

`python3 .../feature_check.py <worktree>`: EXIT=1, did NOT produce a table. The script's own
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` was refused by bunny-guard
("not allowed in a Bunny lane"); log gates-1.log. I did not work around it. So complexity, file-length and registration gates are
UNVERIFIED by the script. By hand: both changed `.cpp`/`.h` product files and both test files are already in
`tests/fork-sources.txt` (include/SessionPlayback.h, src/core/SessionPlayback.cpp, the two tests); no new files; the new functions
(`sessionContentCommandCount`, `launchFitsQueue`) are straight-line with CCN <= 4. `ControlCommandsSessionLaunch.cpp` and
`ControlCommandsSessionSubScenes.cpp` are also in `tests/fork-sources.txt` (lines 1910, 1918); `ControlCommandsSessionShared.h`
was not looked up.

## Other findings

- `AbletonLinkSessionTest` SIGSEGV in this environment (see above), unrelated to this change.
- `ControlCommandsSessionAudioRecord.cpp:226` ignores `publishSessionSlotContent`'s result; harmless now, left alone.

Delegation: Haiku built and ran the RED tests, then the GREEN build, the Session ctest family and the revert/reapply cycle; I read its
log results and the final `git status` and wrote the product code, tests and this report myself.

## Self-check

- Reverted/applied: with the five product files reverted (`git apply -R fix.patch`) both new tests fail (test-red-3.log, test-red-4.log,
  EXIT=8 each); with the fix reapplied both pass (test-green-4.log, test-green-5.log, EXIT=0 each). The first RED run, before any fix, failed the same way (test-red-1.log, test-red-2.log).
- Deterministic: no sleeps, timing or threads. `SessionPlaybackTest` drives `SessionScheduler::processAudio` with a fixed injected `SessionClockContext`;
  `SessionPlaybackRenderTest` fills the queue with `requestJump` until `commandQueueSpace()` is 0 (no audio thread drains it in that test binary) and drains it by calling `processAudio` itself.
- Complete: the three callers of `publishContentBeforeLaunch` (`launch_slot`, `launch_scene` via `launchRow`, sub-scene launch via `launchCells`) all call `launchFitsQueue` first.
  The other `publishSessionSlotContent` callers are `Song.cpp:2382` (project load; table was reset, empties were no-ops anyway) and `ControlCommandsSessionAudioRecord.cpp:226` (cancels on a failed `requestLaunch`). The Session ctest family passed except `AbletonLinkSessionTest` (unrelated SIGSEGV, not checked on master).
- Collateral: nothing is saved or loaded differently (the model and files are untouched). The only new refusal is when the queue genuinely lacks room, a case where the old code dropped the launch silently; grids with more content cells than the 128-entry table still launch as before because the check counts queue entries, not table entries. The one behaviour change is that empty cells are no longer pushed: a cell emptied without going through `syncSessionLauncher` would keep a stale table entry until the next reset. All model edits end in `syncSessionLauncher` (Q050-489), and the Session test family did not show such a case, but I did not audit every model writer individually.
- Gates: `feature_check.py` could not run (bunny-guard refused its internal `git checkout --detach`; gates-1.log). That is why the "gates" line of submit_check stays FAIL; I did not bypass it.
- Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
