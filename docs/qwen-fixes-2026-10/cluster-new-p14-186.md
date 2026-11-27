FIXED

# Cluster new-p14-186: resetting the strip leaves stale EQ filter history

## Verdict: REAL

`mixerstrip::reset(MixerChannel&)` (`src/core/MixerStrip.cpp:407-427`) restores every strip model to its
default, including the EQ gains and mid frequency (`:416-419`), but it did not touch
`MixerChannel::m_eqState` (`include/Mixer.h:147`, `std::array<float, 24>`, the three bands' biquad
x1/x2/y1/y2 memories, two sides each). `applyChannelEq` (`src/core/MixerStrip.cpp:122-133`) returns early while
all three gains are 0 and so never runs or zeroes the filters, so the memories keep whatever the last EQ-on
block left in them. `Mixer::clearChannel` (`src/core/Mixer.cpp:2637`) calls `mixerstrip::reset`, so a cleared and
reused channel kept the history too. When EQ is switched on again, the filter starts from those old samples
and emits a transient even for silent input. Test run without the fix: silence in gave 1.464613 out.

## Fix

`src/core/MixerStrip.cpp:426`: `c.m_eqState.fill(0.f);` at the end of `reset()`. One line, at the cause; both
callers (`reset` direct, and `Mixer::clearChannel`) are covered. `load()` (`:382`) does not reset the
memories and is not changed: it only sets models, and its callers are not in this finding.

- Realtime: `reset()` runs on the control side and only writes 24 floats (no allocation, lock or log). `m_eqState`
  is documented "mixer worker only"; `clearChannel` already rewrites other channel state (fx chain, models) from the same
  caller, so this adds no new kind of access. Local TSan does not run on this box; this is reasoning from the design, not a measurement.
- No change to saved data, no control commands, no undo change.

## Regression test

`tests/src/core/ConsoleStripTest.cpp`, `ConsoleStripTest::resettingAStripClearsItsEqFilterHistory`
(deterministic, no timing). Puts +12 dB on the low band, runs a 0.5 DC block through `applyChannelEq`, checks
`m_eqState` is non-zero, resets (pass 0: `mixerstrip::reset`; pass 1: `Mixer::clearChannel`), sets +12 dB low again,
runs a silent block and requires every output frame to be exactly 0.

The test first went into `MixerStripTest.cpp`, which pushed it from under to 519 counted code lines and failed the
file-length gate (`gate-1.log`); I moved it here (386 non-blank lines before) instead. The new test does not use the console module.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-186.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED (first placement, MixerStripTest) | `cmake --build build --target zene MixerStripTest -j4` (`build-red.log`) / `ctest -R '^MixerStripTest$'` (`test-red.log`) | 0 / 8 (resettingAChannelClearsItsEqFilterHistory failed, 0.05895901 vs 0) |
| GREEN, final placement | `cmake --build build --target zene ConsoleStripTest MixerStripTest -j4` (`build-green2.log`) / `ctest -R '^(ConsoleStripTest\|MixerStripTest)$'` (`test-green2.log`) | 0 / 0 (2 of 2 passed) |
| 4b revert fix | `git diff -- src/core/MixerStrip.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b RED | build `zene ConsoleStripTest` (`build-revert2.log`) / `ctest -R '^ConsoleStripTest$'` (`test-revert2.log`) | 0 / 8 (`resettingAStripClearsItsEqFilterHistory` failed at ConsoleStripTest.cpp:435, actual 1.464613, expected 0; 10 passed, 1 failed) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b GREEN | build (`build-reapply2.log`) / `ctest -R '^ConsoleStripTest$'` (`test-reapply2.log`) | 0 / 0 |
| Gates | `python3 .../qwen/feature_check.py <worktree>` (`gate-2.log`) | 0, RESULT: PASS (first run `gate-1.log`: EXIT=1, file-length, fixed by moving the test) |

Earlier (first placement) green run: `ctest -R '^(MixerStripTest|MixerToolsTest|MixerStripFeaturesTest)$'` gave
EXIT=8 only because MixerStripFeaturesTest is not a built target (Not Run); MixerStripTest and MixerToolsTest passed.
`MixerToolsTest` (calls `applyChannelEq`) was not rerun after the final change, which touched only `reset()`; unverified beyond that run.

## Self-check

- **Fails reverted, passes fixed:** 4b table above: reverted, `ctest -R '^ConsoleStripTest$'` EXIT=8
  (`test-revert2.log`); re-applied, EXIT=0 (`test-reapply2.log`).
- **Deterministic:** no clocks, sleeps or threads. It drives `applyChannelEq` directly on `channel(3)` with a
  fixed 0.5 DC block then an all-zero block and requires exact 0.f output; the engine's audio device is stopped by `initTestCase`.
- **Cause and siblings:** `m_eqState` is only used by `applyChannelEq` (`MixerStrip.cpp:131`) and written
  by the test helper `stripRms` (`tests/src/core/ConsoleStripTest.cpp:128`, which zeroes it by hand). `reset()` has two
  callers: `Mixer::clearChannel` (`Mixer.cpp:2637`, test pass 1) and direct calls (pass 0). `load()` is a setter of models only and is not a reset path.
- **Collateral:** `reset()` only runs on clear/reset paths; it writes zeros to a 24-float array. No file format, no
  limit, no check added; saved projects load through `load()`, which is untouched.

## Other findings

None.

Delegation: Haiku ran the red build/test, the green build/test and the 4b revert/re-apply cycles (twice, once per test placement); I read the logs and the diff and made the fix, test and report myself.
