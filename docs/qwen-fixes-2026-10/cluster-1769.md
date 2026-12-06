FALSE-POSITIVE

1769: FALSE-POSITIVE

# Cluster 1769: latency-compensated automation can miss clips that start before the read time

## Verdict

Not a defect. The finding assumes the compensated read time is LATER than the transport time
("a clip starting after `time` but before that read time is never collected"). On this branch
`AutomationLatency::readTime()` moves the read EARLIER: it returns `time - ticksFor(latency)`
(`src/core/AutomationLatency.cpp:325-331`), and `ticksFor()` is never negative
(`:348-352`). The clip collection window is `[0, time]`
(`src/core/TrackContainer.cpp:541`), a superset of `[0, readTime]`; every clip that can apply at
`readTime` starts at or before `time`, so it is collected. The gap the finding describes lies on
the other side of `time`, and the extra clips it contributes are dropped where the read happens
(`:566-568`, `:472-473`). No product code changed.

Note the direction of the whole MX-160 feature: the audio reaching a latent device is late, so
the curve is read at `t - upstream latency` (`include/AutomationLatency.h:47`), the per-tick read
moves back (`include/AutomationLatency.h:102-105`), and the sample-accurate block start moves back
by the same amount (`include/AutomationLatency.h:106-109`, `src/core/AutomationLatency.cpp:339-346`,
`src/core/Song.cpp:1679-1683`).

## Evidence (file:line, read this session)

The read is earlier, never later:

- `src/core/AutomationLatency.cpp:330` - `return frames > 0 ? TimePos(time.getTicks() -
  ticksFor(frames, Engine::framesPerTick())) : time;` (the whole function is `:325-331`).
- `src/core/AutomationLatency.cpp:348-352` - `ticksFor`: `0` for a non-positive latency or
  divisor, else `lround(frames / framesPerTick)`, which is `>= 0` for `frames > 0`. So
  `readTime <= time` for every clip, and `readTime == time` when compensation is off or the clip's
  latency is 0 or unknown.
- `include/AutomationLatency.h:47` - the class contract: "a clip with one shared target latency is
  read at curve(t - upstream latency)".
- `include/AutomationLatency.h:102-105` - `readTime`'s own doc: "`time` itself unless compensation
  is on and the clip is an automation clip with latency upstream, then that many ticks earlier".
- `src/core/AutomationLatency.cpp:339-346` and `include/AutomationLatency.h:106-109` -
  `shiftBlock`/`shiftFrames` move a block start BACK by the clip's latency; a start pushed before
  0 becomes tick -1, which "every clip starts after".

The collection is a superset of what can apply at the read time:

- `src/core/TrackContainer.cpp:531-549` `gatherAutomationClips`: for the clip list it takes
  `level.insertClipsInRange(*track, 0, time)` (`:541`). For the pattern/editor path
  (`clipNum >= 0`) it collects that one clip (`:544`) and the read filter below decides it.
- `include/AutomationRenderScratch.h:163-170` `insertClipsInRange`: keeps a clip when
  `s <= end && e >= start`, i.e. every clip whose start position is at or before `time`. Since
  `readTime <= time`, every clip with `startPosition() <= readTime` is in the collected set.
- `src/core/TrackContainer.cpp:566-569` - the absolute pass skips only clips with
  `startPosition() > readTime`, so a clip that starts between `readTime` and `time` is collected
  but contributes nothing; it cannot be "missed", because it does not apply either way.
- `src/core/TrackContainer.cpp:472-473` - the relative pass applies the same test
  (`clip->startPosition() > readTime`) to the same collected list.
- `src/core/Song.cpp:757` (and the overflow retry at `:773`) - the per-tick render path passes the
  transport tick `timeStart` into the same `fillAutomatedValues`, so the render path and the
  control/editor entry (`:494-510`) share the bound.

Every caller was checked: `TrackContainer::automatedValuesAt` (`src/core/TrackContainer.cpp:494-510`)
and `TrackContainer::fillAutomatedValues` (`:513-528`) are reached from `Song::processAutomations`
(`src/core/Song.cpp:757`, `:773`), `PatternStore::fillAutomatedValues`
(`src/core/PatternStore.cpp:234-247`), and the control/GUI/test entry points - all of them pass a
plain timeline (or pattern-local) position, never an already-compensated one, so the subtraction
happens once.

Executable evidence, run this session: `W3EngineTest::automationReadsWhereTheLatentAudioIs`
(`tests/src/core/W3EngineTest.cpp:208-248`) drives a real latent chain and asserts the direction -
`:234` `QVERIFY(lag >= 1)` (the lag is positive) and `:240` `QCOMPARE(heard, readAt(probe, 96 - lag))`
(with compensation on, the value at tick 96 is the drawn value at 96 - lag). The test passes
(`PASS : W3EngineTest::automationReadsWhereTheLatentAudioIs()`, `Totals: 3 passed, 0 failed,
0 skipped`, EXIT=0).

## Why there is no RED/GREEN regression test

A test cannot tell the two collection bounds apart, so there is nothing for a red test to catch:
because the read compares each collected clip's `startPosition()` against `readTime` anyway
(`src/core/TrackContainer.cpp:566-568`, `:472-473`), collecting through `readTime` instead of
`time` produces the identical value map for every clip set - the extra clips are skipped either way.
I did not write a test that passes both before and after a change; that would be a test that proves
nothing (procedure step 4b). The direction the finding depends on is already pinned by the existing
test above, and its arithmetic by `tests/src/core/W3EngineTest.cpp:185-187`
(`ticksFor(0) == 0`, `ticksFor(449, 100.0) == 4`, `ticksFor(451, 100.0) == 5`).

Not ALREADY-FIXED: there was never a version of this code with the read time ahead of the
collection. `git log -L :gatherAutomationClips:src/core/TrackContainer.cpp` shows the bound was
`track->getClipsInRange(clips, 0, time)` before the RTSan refactor (`c186b01de0`), and
`readTime` was introduced later, as a subtraction, by `5092914994` ("0.5.0 W3 engine:
latency-compensated automation (MX-160)").

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/1769.r1/logs/`.

| # | Command | Result |
| --- | --- | --- |
| 01 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/01-feature-check.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` (8 rows PASS, "0 changed files" at that point) |
| 02 | `cmake --build build --target W3EngineTest -j4 > .../logs/02-build-W3EngineTest.log 2>&1; echo EXIT=$?` | EXIT=0, `[100%] Built target W3EngineTest` |
| 03 | `cd build/tests && ctest -R W3EngineTest --output-on-failure > .../logs/03-test-W3EngineTest.log 2>&1; echo EXIT=$?` | EXIT=0, `1/1 Test #430: W3EngineTest ... Passed` |
| 04 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./W3EngineTest automationReadsWhereTheLatentAudioIs > .../logs/04-test-latency-read-direction.log 2>&1; echo EXIT=$?` | EXIT=0, `PASS : W3EngineTest::automationReadsWhereTheLatentAudioIs()`, `Totals: 3 passed, 0 failed, 0 skipped` |
| 05 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/05-feature-check-after-commit.log 2>&1; echo EXIT=$?` (after commit `bf86b50569`) | EXIT=0, `RESULT: PASS`, 8 rows PASS (`1 changed files`) |
| 06 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 1769 > .../logs/06-submit-check.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS - submit`, 5 PASS / 0 FAIL |

05 and 06 were issued on one shell line after this report's first commit (`bf86b50569`), each
command redirecting into its own log and appending its own `EXIT=` line; both exit codes above are
the ones in those logs. `<worktree>` is
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-1769`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it:** not
  applicable, and step 4b was not run: there is no product change to reverse (the verdict is
  FALSE-POSITIVE). The reasoning above shows a red test is impossible for this finding - the two
  collection bounds yield the same value map because the read filters on `readTime` itself.
- **The test is deterministic:** the evidence run uses no wall clock, sleep or race.
  `W3EngineTest::automationReadsWhereTheLatentAudioIs` drives the real path through
  `automation.latency_compensation` and `Song::automatedValuesAt(TimePos(tick))` at explicit tick
  values (`96` and `96 - lag`), with the latency injected by the test-local
  `partd::LatentDelayEffect` (`4000` frames) and the channel alignment (`100` frames); no thread is
  involved. The assertions I cite (`W3EngineTest.cpp:234`, `:240`, `:185-187`) are pure values.
- **The fix is at the cause and complete:** there is no fix. I checked both consumers of the
  collected list (`TrackContainer.cpp:552-570` absolute, `:462-478` relative), both collection
  entry points (`:541` range, `:544` single clip) and every caller of `fillAutomatedValues`
  (`Song.cpp:757`, `:773`, `PatternStore.cpp:247`); all of them use the transport time and a read
  time that is at or before it.
- **No collateral damage:** no product, test, schema or data file changed; this commit adds only
  this report. Old projects load and render exactly as before, and no new limit or check exists -
  nothing can reject a caller that legitimately exceeds one.
- **FALSE-POSITIVE evidence:** `src/core/AutomationLatency.cpp:325-331` and `:348-352` (the read is
  `time - lag` with `lag >= 0`), `include/AutomationLatency.h:47` and `:102-109` (the contract),
  `src/core/TrackContainer.cpp:541` with `include/AutomationRenderScratch.h:163-170` (the window
  `[0, time]` is a superset of `[0, readTime]`), and `src/core/TrackContainer.cpp:566-568`,
  `:472-473` (the excess is filtered at the read). Executed proof of the direction:
  `tests/src/core/W3EngineTest.cpp:234`, `:240`, log `04-test-latency-read-direction.log`, EXIT=0.

## Other findings

- `docs/qwen-fixes-2026-10/cluster-new-p16-295.md:21-23` cites `src/core/Song.cpp:748` and
  `:754-760` for `fillAutomatedValues`/`insertClipsInRange`; those calls now sit at `:757` and
  `:764`/`:783`. Documentation drift only, not fixed here.
- No defect found in the neighbourhood of this finding: the `clipNum >= 0` (pattern editor) path
  collects its one clip and relies on the same `readTime` filter, and the recording gather in
  `Song::processAutomations` uses the same `[0, timeStart]` bound.
