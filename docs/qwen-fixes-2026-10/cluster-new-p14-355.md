ALREADY-FIXED

# Cluster new-p14-355: frozen voice capacity stale after loop changes

Finding (Luna patrol, BUG 17): `Track::updateFrozenVoiceCapacity` was said to run only on
freeze/load, so freezing with looping disabled and then enabling a short loop would leave
the capacity at 8 and refuse later overlapping passes.

## Verdict: ALREADY-FIXED on this branch (HEAD 23cd3568d9)

The fix landed in commit 0fb831a365 ("fix(audio): close pooled voice lifecycle gaps (cluster 5414)").
`git merge-base --is-ancestor 0fb831a365 HEAD` gave ANCESTOR_EXIT=0.

### Code evidence
- `src/core/Song.cpp:244-247`: the Song timeline's `Timeline::loopPointsChanged` and
  `Timeline::loopEnabledChanged` are connected (DirectConnection) to
  `Song::updateFrozenTakeVoiceCapacities()`.
- `src/core/Song.cpp:332-347`: `updateFrozenTakeVoiceCapacities()` hops to the Song's thread if needed,
  takes `requestChangesGuard()` and calls `Track::updateFrozenVoiceCapacity(loopEnabled, loopBegin, loopEnd)`
  for every track.
- `src/core/Track.cpp:382-400`: the capacity is derived from the take length and loop length,
  `max(8, ceil(takeTicks / loopTicks))`, and clamped to `AudioEngine::FrozenSampleVoicePoolCapacity`.
  With looping off, the old 8-pass allowance stays.
- `src/core/Timeline.cpp:33-71`: every loop mutator emits a signal when the value changes:
  `setLoopBegin`, `setLoopEnd` and `setLoopPoints` emit `loopPointsChanged`; `setLoopEnabled` emits
  `loopEnabledChanged`. `Timeline::loadSettings` (`Timeline.cpp:130-136`), used for project load and
  undo restore, goes through `setLoopPoints`/`setLoopEnabled`, so those changes recompute the
  capacity as well.
- `include/Timeline.h:143-145`: `m_loopBegin`/`m_loopEnd`/`m_loopEnabled` are private. Only the
  setters above write them, so no path can change the loop without going through a signal.
- Freeze, unfreeze and load paths also recompute the capacity (`src/core/Track.cpp:1418`, `1451`, `1508`).

### Existing regression test that covers the scenario in the finding
`tests/src/core/FrozenTakeRoundTwoTest.cpp:290`,
`FrozenTakeRoundTwoTest::longFrozenTakeOverShortLoopGetsTheRequiredCapacity`:
- `prepareFrozenTake` (`FrozenTakeRoundTwoTest.cpp:61-86`) disables looping (line 69) and only then
  freezes the take (line 78), so the capacity is computed as 8.
- The test then enables a 4-tick loop (lines 299-300) and requires all 48 overlapping passes to be
  accepted (lines 302-309), and the 49th to be refused with an overflow counted (lines 315-321).

### Proof that this test catches the bug
I temporarily commented out the two `connect` statements at `src/core/Song.cpp:244-247`, saved the
diff to `logs/revert-fix.patch`, rebuilt, and ran the test. Then I restored the file with
`git checkout -- src/core/Song.cpp`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-355.r1/logs/`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| build (HEAD) | `cmake --build build --target zene FrozenTakeRoundTwoTest -j4` | build-1.log | 0 |
| GREEN (HEAD) | `cd build/tests && ctest -R FrozenTakeRoundTwoTest --output-on-failure` | test-1.log | 0 (100% tests passed out of 1) |
| build (subscriptions removed) | same build command | build-2.log | 0 |
| RED (subscriptions removed) | same ctest command | test-2.log | 8 |
| build (restored) | same build command | build-3.log | 0 |
| GREEN (restored) | same ctest command | test-3.log | 0 (100% tests passed out of 1) |

The RED log (test-2.log) shows exactly the failure the finding describes:
```
FAIL!  : FrozenTakeRoundTwoTest::longFrozenTakeOverShortLoopGetsTheRequiredCapacity() 'track->play(TimePos(0), audio->framesPerPeriod(), 0, -1)' returned FALSE. (pass 8 was refused before the take's 48-pass overlap bound)
   Loc: [../../tests/src/core/FrozenTakeRoundTwoTest.cpp(305)]
```
After the restore, `git status --porcelain` printed nothing.

This branch adds no product change. The only file committed is this report.

## Gates
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-355`
gave EXIT=1 (logs/gates-1.log). The session guard refused it before any gate ran:
```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: ... returned non-zero exit status 97.
```
That gate step is BLOCKED by the harness: the script checks out a baseline tree outside the
worktree, and this session may not do that. No PASS/FAIL table was produced. I did not try to get
around the block. This lane changes no product file (the diff is this report only), so no
complexity, file-length or registration item can be new.

## Self-check
- **Test fails with the product change reverted and passes with it.** No product change was made
  here. I removed the existing fix instead (the `connect`s at `src/core/Song.cpp:244-247`, saved as
  logs/revert-fix.patch). RED: `ctest -R FrozenTakeRoundTwoTest` gave EXIT=8 (test-2.log, "pass 8 was
  refused"). GREEN at HEAD gave EXIT=0 (test-1.log). GREEN after restore gave EXIT=0 (test-3.log).
- **Determinism.** The test drives the engine by hand. `initTestCase` stops the audio device
  (`audioDev()->stopProcessing()`) and sets `AudioEngineWorkerThread::setDeterministicProcessing(true)`
  (FrozenTakeRoundTwoTest.cpp:111-112). Each period is rendered explicitly with
  `renderNextPeriod()` (line 58), and the pass count and overflow counter are exact integers.
  Caveat: the existing test ends with `QTest::qWait(130)` (line 323). That is post-assertion
  cleanup, after every check has run, so it cannot change the result. It is still a
  wall-clock wait in an inherited test that I did not write and did not change.
- **Fix at the cause and complete.** The cause (no recompute on loop change) is handled where loop
  state changes. All four Timeline loop mutators emit (Timeline.cpp:33-71). `loadSettings` (load and
  undo restore) uses them (Timeline.cpp:130-136). The fields are private (Timeline.h:143-145).
  Freeze, unfreeze and load also recompute (Track.cpp:1418, 1451, 1508). Only the Song timeline is
  subscribed (Song.cpp:244), which matches the code that reads the capacity: the recompute uses
  `getTimeline(PlayMode::Song)` (Song.cpp:341). Off-thread loop changes are queued to the Song's thread
  (Song.cpp:334-337). The recompute itself runs under `requestChangesGuard()` (Song.cpp:340) and stores
  an atomic that the render path reads with a relaxed load (Track.cpp:399, 1623). That is my reading
  of the design; TSan cannot run on this machine.
- **No collateral damage.** This lane changes no product code or saved data. In the existing fix,
  the capacity never drops below the former 8 (Track.cpp:386, 395), and it is clamped to the pool size
  (Track.cpp:396-397), so no caller loses the allowance it had before.
- **ALREADY-FIXED evidence.** `src/core/Song.cpp:244-247` (subscriptions), `src/core/Song.cpp:332-347`
  (recompute), `src/core/Track.cpp:382-400` (derivation), and fix commit 0fb831a365, an ancestor of HEAD.
- **Gates FAIL.** feature_check.py is refused by bunny-guard before any gate runs (see Gates above).
  The FAIL comes from the harness block, not from a gate result.

Delegation: Haiku ran the three builds and three ctest runs (GREEN, RED with the subscriptions
removed, GREEN after restore) and restored Song.cpp. I checked its claims against
revert-fix.patch, test-1/2/3.log and `git status`. Sonnet and DeepSeek were not used: no code or
test needed writing, because the fix and its regression test already exist on the branch.

## Other findings
- `feature_check.py` cannot run inside a guarded lane, because its baseline `git checkout` of
  `gate-baselines/tree` is refused by bunny-guard (exit 97). The gate tooling needs an exemption, or
  needs to prepare the baseline outside the session.
