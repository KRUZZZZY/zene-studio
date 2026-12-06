FALSE-POSITIVE

# Cluster 4419: "Follow Stop leaves a stale legato phase origin"

## Verdict

The Follow Stop branch (`src/core/SessionFollow.cpp:318-326`) does leave `phaseOriginFor` set on the slot.
The slot is never read again in that state, so no relaunch can inherit the old origin. No product code changed.

## Evidence (code, read this session)

1. `evaluateFollow` is only reached from `afterLaunchEvents` (`src/core/SessionFollow.cpp:250`), which is only called from
   `SessionScheduler::advanceSlots` (`src/core/SessionScheduler.cpp:429`).
2. In that same loop iteration, right after `afterLaunchEvents` returns, an Idle slot is reset:
   `if( slot.state.phase == SlotPhase::Idle ) { slot = ActiveSlot{}; }` (`src/core/SessionScheduler.cpp:430-435`).
   `ActiveSlot{}` restores `phaseOriginFor` to -1 (`include/SessionScheduler.h:482`) and `track` to -1.
   So the Follow Stop branch's `slot.state.phase = Idle` (`SessionFollow.cpp:323`) is followed, within the same
   iteration, by the reset of the whole entry.
3. A relaunch of the same cell finds no entry (a reset slot has `track < 0`) and takes `claimSlot`
   (`SessionScheduler.cpp:288-298`), which does `slot = ActiveSlot{}` again. `legatoOriginFor`
   (`SessionFollow.cpp:175-192`) therefore sees `phaseOriginFor == -1`, finds no other playing slot on the column, and
   returns `slot.state.startedTick`.
4. The scheduler's other Idle paths already clear the marker explicitly (`takeColumnOver`, `SessionFollow.cpp:205`; the
   `Stopped` event, `SessionFollow.cpp:244`). The Follow Stop branch is covered by the generic reset instead.
5. A commit already on this branch records the same conclusion and pins it with a test:
   `2644ec0ae0 test(follow): a cell a Follow Stop ended starts again from its own top` ("Luna cluster 4419
   (investigated, not a defect)").
   The test is `SessionArrangementRecordTest::aFollowStopGivesBackItsLegatoPhaseOrigin`
   (`tests/src/core/SessionArrangementRecordTest.cpp:516-542`). It drives a legato cell, lets a Follow Stop end it one
   bar in, relaunches it at 2 bars, and asserts the playback position is 0. With a stale origin of 0 the position
   would be 2 bars worth of ticks, so the test would fail if the marker were ever read.

## Commands run (copied from this session; logs in `~/.config/kads/zene/state/runs/4419.r1/logs`)

- `cmake --build build --target zene SessionArrangementRecordTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R SessionArrangementRecord --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (`SessionArrangementRecordTest` Passed, 1/1)
- `cd build/tests && ./SessionArrangementRecordTest aFollowStopGivesBackItsLegatoPhaseOrigin > .../logs/test-2.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (`PASS : SessionArrangementRecordTest::aFollowStopGivesBackItsLegatoPhaseOrigin()`, 3 passed, 0 failed)

The build and the first ctest run were done by the Haiku assistant; I re-ran the slot directly myself.

No fix was applied, so there is no RED/GREEN pair and no revert step (4b). The existing test already passes on the
unmodified product code, which is what the verdict predicts.

## Gates

Run: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` and
`submit_check.py <worktree> 4419`; see the Self-check section below.

## Other findings

- `SessionFollow.cpp:355-361` (`FollowOutcome::SwitchScene`) resets `slot.state` and moves `slot.scene` without
  clearing `phaseOriginFor`. Playback ignores the stale marker (`SessionPlayback.cpp:187` requires
  `phaseOriginFor == startedTick`, and the new `startedTick` is later). `legatoOriginFor`'s `>= 0` test
  (`SessionFollow.cpp:184`) would trust it if that slot were later started again while still playing. I did not
  trace whether a Started event can reach such a slot, so this is unverified. Not changed here.

Delegation: Haiku built `zene` and `SessionArrangementRecordTest` and ran ctest for it (EXIT codes above, which I
re-checked from `test-1.log`). I read the code, decided the verdict and wrote this report myself. DeepSeek was not used.

## Gates (step 5): could not run

`python3 .../qwen/feature_check.py <worktree>` exits 1 (EXIT=1, `logs/gates-1.log`) before printing any table. Its baseline
step runs `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the bunny-guard refuses that
command: `bunny-guard: 'git -C ... checkout -q --detach ...' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`.
I did not work around the guard. Consequently `submit_check.py` reports `FAIL gates (feature_check.py)` (EXIT=1,
`logs/submit-1.log`); every other item it lists passes. This commit changes only this report under `docs/`, so no
product file, complexity item or file-length item is new. That reasoning is mine, not a gate result.

## Self-check

- Regression test fails with the change reverted and passes with it: not applicable. There is no product change.
  The pre-existing test passes on the unmodified code (EXIT=0, `logs/test-1.log`, `logs/test-2.log`).
- Deterministic: the test injects the clock (`clock(0)`, `ctx.positionTicks = 2 * kTicksPerBar`) and drives
  `processAudio` by hand with fixed `kTickStep`; no sleeps or threads.
- Fix at the cause and complete: no fix; the cause claimed by the finding does not exist (evidence 1-3 above). Siblings
  checked: `takeColumnOver` (`SessionFollow.cpp:205`) and the `Stopped` event (`:244`) clear the marker, the
  Restart and SwitchScene branches are discussed under "Other findings".
- Collateral damage: none; no product or saved-data code touched.
- FALSE-POSITIVE evidence: `src/core/SessionScheduler.cpp:430-435` (Idle slot reset to `ActiveSlot{}`),
  `include/SessionScheduler.h:482` (`phaseOriginFor = -1` default), `src/core/SessionScheduler.cpp:288-298`
  (`claimSlot` resets), `src/core/SessionFollow.cpp:175-192` (`legatoOriginFor`).
