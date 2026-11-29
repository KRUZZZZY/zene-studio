ALREADY-FIXED

# Cluster new-p10-162: GigPlayer ping-pong loops read the exclusive loop end

## Evidence

- The finding's behaviour existed before commit `a7c621d738` ("fix: GIG bidirectional loops (cluster new-p9-156)"),
  an ancestor of this branch (`git merge-base --is-ancestor a7c621d738 HEAD` -> EXIT=0). The pre-fix
  `getPingPongIndex` (`git show a7c621d738^:plugins/GigPlayer/GigPlayer.cpp`) returned `endf - looppos`,
  so `index == endf` gave `endf`, the exclusive end.
- Current code, `plugins/GigPlayer/GigPlayer.cpp:1486-1504`: the loop end is exclusive, so the last valid
  frame is `endf - 1`. With `halfPeriod = looplen - 1`, `index == endf` gives `looppos = 0` and returns
  `endf - 2`. The reverse half runs `endf-2 .. startf` (`looppos` 0..`halfPeriod-1`) and the forward half
  `startf+1 .. endf-1`. Both loop endpoints are played once and `endf` is never read.
  `looplen <= 1` returns `startf` (line 1494-1497).
- The only caller, `loadBidirectionalSample` (`GigPlayer.cpp:1289-1348`), uses the same `halfPeriod` for its
  segment lengths: reverse segments are `halfPeriod - loopPosition` long, forward ones
  `fullPeriod - loopPosition`. So no segment reads past `endf - 1`. A one-frame loop is handled separately
  (`halfPeriod == 0`, `repeatSampleFrame`, line 1313).
- Existing regression tests: `PluginPortsMigrationTest::gigplayerBidirectionalLoopReflectsAtExclusiveEnd()`
  (`tests/src/plugins/PluginPortsMigrationTest.cpp:3104`) and `gigplayerSingleFrameLoopRepeatsFrame()`.
  Both PASS in this session (`logs/test-1.filtered.log`).
- No new test or product change was written: the bug is not present, so a test that fails "without the fix"
  cannot exist on this branch. Step 4b does not apply.

## Commands

- `git merge-base --is-ancestor a7c621d738 HEAD` -> EXIT=0
- `cmake --build build --target PluginPortsMigrationTest -j4 > logs/build-1.log 2>&1` -> EXIT=0
- `cd build/tests && ctest -R PluginPortsMigrationTest --output-on-failure > logs/test-1.log 2>&1` -> EXIT=8.
  The 4 failures are unrelated, see below. `Totals: 95 passed, 4 failed, 2 skipped`; both Gig loop tests PASS.
  The raw log was 660 MB of `FileRead::open` warnings, so I kept only the PASS/FAIL/SKIP lines in
  `logs/test-1.filtered.log`.

## Other findings

Four unrelated failures in `PluginPortsMigrationTest`, all from missing fixtures in this worktree
(`thirdparty/stk-rawwaves/*.raw` not found, SWH Decimator fixture not loaded): `malletsVoiceLimitIsEnforcedPerInstrument`,
`malletsVoiceLimitSurvivesDeviceChange`, `nonRealtimeLadspaEffectsAreInvalid`, `slice8PluginsAreLiveAndExact`.
Not touched.

Delegation: Haiku built `PluginPortsMigrationTest` and ran its ctest, reporting exit codes and failing names;
I checked the failing names against the log myself. I did the code reading and the verdict.

## Self-check

- Regression test fails without the fix / passes with it: not applicable, the verdict is ALREADY-FIXED and no
  product code changed. The pre-fix code is shown by `git show a7c621d738^:plugins/GigPlayer/GigPlayer.cpp`
  (returns `endf - looppos`, i.e. `endf` at `index == endf`). The existing test
  `gigplayerBidirectionalLoopReflectsAtExclusiveEnd` was recorded failing before that fix in
  `docs/qwen-fixes-2026-10/cluster-new-p9-156.md` and passes now (`logs/test-1.filtered.log`).
  I did not re-run the revert in this session; that rests on the p9-156 report.
- Determinism: the test renders a fixed `data/gigproof/pingpong.gig` fixture through
  `partc::renderInstrumentInFreshThread` and compares fixed sample indices (loop end 128 at 44100 Hz). It uses
  no sleeps or timing.
- Cause and completeness: `getPingPongIndex` has one caller, `loadBidirectionalSample`
  (`GigPlayer.cpp:1326`). Its segment lengths use the same `halfPeriod`, so nothing reads `endf`.
  The `tests/reference/GigPlayer` copy is the old upstream reference, not product code.
- Collateral damage: none, no product code or saved data changed.
- ALREADY-FIXED evidence: `plugins/GigPlayer/GigPlayer.cpp:1486-1504` (see Evidence).
