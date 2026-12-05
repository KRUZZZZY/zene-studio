FIXED

# 5458 (BUG 9): VST3 transport sample positions are not valid project positions

Verdict: REAL, fixed at the cause. Before this work `ProcessContext::projectTimeSamples` and
`continousTimeSamples` were both filled from `continuousSamples`, a host-local counter advanced by
every chunk and reset by every `prepare()`, and no sample-time flag was ever set - a
transport-synced plug-in was told a position unrelated to the song.

Round 1 wired the song timeline in but was sent back on three points, all answered here:

1. the wrappers read the timeline **after** the period had advanced the song, so they reported the
   block's *end*;
2. the position multiplied every preceding tick by the rate **in force now**, so a tempo change
   moved the whole history;
3. the host advertised `kContTimeValid` on the *looping* position, whose value jumps backwards at a
   loop wrap, while VST3 defines that field as project time **without** the loop.

## 1. Decision, with the code that shows it

`projectTimeSamples` before the work, `plugins/Vst3Effect/Vst3Host.cpp` (HEAD before this branch's
fix, lines 709-711):

```cpp
	context.continousTimeSamples = continuousSamples;
	context.projectTimeSamples = continuousSamples;
	continuousSamples += chunk;
```

`continuousSamples` is set to 0 in `HostedPlugin::prepare()` (`Vst3Host.cpp:546` before the change)
and advanced only by `chunk`; nothing reads the song, and nothing sets a sample-time flag. The VST3
interface (`plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/vst/ivstprocesscontext.h:124,127`)
documents `projectTimeSamples` as the project's own position and `continousTimeSamples` as "project
time, without loop" - optional, with `kContTimeValid` (`.h:107`) saying whether it is filled in. The
project position existed but no plug-in ever saw it. REAL.

### Round 2: the three defects, as the reviewer stated them

1. **Block end, not block start.** `src/core/AudioEngine.cpp:1055-1063` captures the period start
   (`m_periodStartFrame`, `m_periodStartTick`) **before** `Engine::getSong()->processNextBuffer()`
   advances the song at `src/core/AudioEngine.cpp:1097`, and the instrument jobs are staged after
   that. `Vst3Effect::processImpl()`/`Vst3Instrument::processImpl()` run inside the period, so round
   1's read of `getPlayPos(Song::PlayMode::Song)` there returned the position the block ENDS at.
   Red evidence (`test-11-red.log`): *"block 0: the plug-in was told 38056, its block starts at 37800
   (the position the block ENDS at is 38056)"*.
2. **One scalar for the whole timeline.** `src/core/TempoMap.cpp:248-286` (`secondsAtTick`)
   integrates every tempo segment that precedes the tick, and `src/core/TempoMap.cpp:328-331`
   (`framesAtTick`) turns that elapsed time into frames; `Engine::framesPerTick()` is the single
   rate in force now. Multiplying ticks by it after a change is wrong by the earlier segment.
   Red evidence, with the block-start read isolated from the block-end defect: `test-10-scalar.log`
   (position = `tick * Engine::framesPerTick()`, correct block start) fails only the tempo case -
   *"block 14 at tick 9: the plug-in was told 2271; the elapsed project time to that tick is 3583"*,
   13 of 14 cases passing.
3. **Continuous clock.** `ivstprocesscontext.h:127` defines `continousTimeSamples` as project time
   without loop; the looping position wraps backwards. Red evidence (`test-11-red.log`): two cases
   fail on *"the looping project position was advertised as a loop-unwrapped continuous clock"*.

## 2. The fix

- `include/AudioEngine.h:398-410` - new audio-thread reader `std::int64_t periodStartProjectFrame() const
  noexcept`, one relaxed load, with the contract in its doc comment.
- `include/AudioEngine.h:936` - `std::atomic<std::int64_t> m_periodStartProjectFrame{0}`.
- `src/core/AudioEngine.cpp:1055-1078` - STAGE 0 publishes the block-start **project frame**:
  `tempoMap().snapshot().framesAtTick(periodStartTick, outputSampleRate(), getTempo())` plus
  `getTimeline(Song::PlayMode::Song).frameOffset()`, taken in the same block as `m_periodStartTick`
  and therefore before `processNextBuffer()` at `:1097`. `m_periodStartFrame` and the punch gate are
  untouched: that value multiplies the whole timeline by the current rate and is a different
  quantity, which is why it was not reused.
- `plugins/Vst3Effect/Vst3Effect.cpp:237-248` and `plugins/Vst3Instrument/Vst3Instrument.cpp:423-434`
  - both users of `HostedPlugin` report `Engine::audioEngine()->periodStartProjectFrame()`; tempo and
  playing state stay where they were.
- `plugins/Vst3Effect/Vst3Host.h:246-265` - the `setTransportPosition()` contract, including why the
  optional continuous clock is not advertised.
- `plugins/Vst3Effect/Vst3Host.cpp:610-622` - the setter fills `projectTimeSamples` and **clears**
  `kContTimeValid`; `Vst3Host.cpp:723-736` - each chunk carries the position of its first frame in
  `projectTimeSamples`, and `continousTimeSamples` keeps the host's own frame count (the value the
  host always put there) without a validity flag.

Realtime: the added work per period in the engine is one `TempoMapPublisher::snapshot()` (a bounded,
lock-free, allocation-free copy: `include/TempoMap.h:332-346`), one `framesAtTick()` over the map's
events (no allocation), and one relaxed atomic store; each wrapper does one relaxed load. No lock,
no allocation, no logging, no Qt call on the render path. TSan does not run on this box; the argument
is the ownership one above - the value is written and read by the render thread within one period,
with relaxed ordering and no reader that requires an earlier write to be visible.

Nothing is saved, so no project or preset format changed. No command, undo step or control surface
row was added; `ControlCommandsSnapshot` is untouched.

## 3. Test matrix and the regression tests

| path | case |
| --- | --- |
| normal / seek while stopped | `Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition` (`tests/src/plugins/Vst3EffectIntegrationTest.cpp:741`) |
| playback, consecutive blocks (the block START) | `Vst3EffectIntegrationTest::testEachBlockOfPlaybackReportsItsStartPosition` (`:778`) |
| tempo change, playback through it and a seek past it | `Vst3EffectIntegrationTest::testATempoChangeIsIntegralToTheProjectPosition` (`:826`) |
| loop wrap, project position follows the loop, continuous clock left invalid | `Vst3EffectIntegrationTest::testALoopWrapMovesThePositionBackAndLeavesContinuousInvalid` (`:938`) |
| chunking / exhaustion / reconfiguration / a host that reports no position | `Vst3ChunkProbeTest::testTransportPositionAdvancesPerChunk` (`tests/src/plugins/Vst3ChunkProbeTest.cpp:421`) |
| audio thread | no allocation, lock, wait or log added (section 2) |
| platforms | the fixture's witness blob uses fixed-width `int32`/`int64` only (mirrored in `tests/src/plugins/Vst3ChunkProbeState.h`, size-checked by `static_assert`); no Qt-6-only API added |

The tests drive the product entry points (`AudioEngine::renderNextPeriod()`, then
`EffectChain::processAudioBuffer()` into `Vst3Effect::processImpl()`), and read the plug-in's own
account of what it was told through the in-tree MIT chunk-probe fixture's state blob. Positions are
injected with `Song::setPlayPos(ticks, Song::PlayMode::Song)`, the tempo map is the test's own
`TempoMap`, and every expectation is the test's own arithmetic (`TempoMap::framesAtTick`) read at the
instant STAGE 0 reads it. No sleep, thread, timer or wall clock.

## 4. Commands, as run

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/5458.r2/logs`.

Step 4b, with the final test set - product change reversed, then re-applied:

```
git diff -- include/AudioEngine.h src/core/AudioEngine.cpp \
  plugins/Vst3Effect/Vst3Host.h plugins/Vst3Effect/Vst3Host.cpp \
  plugins/Vst3Effect/Vst3Effect.cpp plugins/Vst3Instrument/Vst3Instrument.cpp > .../logs/fix.patch
                                                              # PATCH_EXIT=0, 208 lines
git apply -R .../logs/fix.patch                               # REVERSE_EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument \
  Vst3ChunkProbeTest Vst3EffectIntegrationTest                # build-11-red.log    EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure           # test-11-red.log     EXIT=8
git apply .../logs/fix.patch                                  # APPLY_EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3BusMapTest \
  Vst3HostTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest \
  Vst3InstrumentTest Vst3InstrumentIntegrationTest Vst3InstrumentFixtureProbe
                                                              # build-12-green.log  EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure           # test-12-green.log   EXIT=0
```

Red (`test-11-red.log`), 2 of 8 binaries failing, 5 cases:

```
FAIL!  : Vst3ChunkProbeTest::testTransportPositionAdvancesPerChunk() Compared values are not the same
   Actual   (state.continousTimeFirst): 1512000
FAIL!  : Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition()
         '!stateHas(state, kContTimeValid)' returned FALSE. (the looping project position was
         advertised as a loop-unwrapped continuous clock)
FAIL!  : Vst3EffectIntegrationTest::testEachBlockOfPlaybackReportsItsStartPosition()
         'state.projectTimeLast == expected' returned FALSE. (block 0: the plug-in was told 38056,
         its block starts at 37800 (the position the block ENDS at is 38056))
FAIL!  : Vst3EffectIntegrationTest::testATempoChangeIsIntegralToTheProjectPosition()
         'state.projectTimeLast == lastExpected' returned FALSE. (block 0 at tick 0: the plug-in was
         told 256; the elapsed project time to that tick is 0)
FAIL!  : Vst3EffectIntegrationTest::testALoopWrapMovesThePositionBackAndLeavesContinuousInvalid()
         '!stateHas(state, kContTimeValid)' returned FALSE. (the looping project position was
         advertised as a loop-unwrapped continuous clock)
75% tests passed, 2 tests failed out of 8
```

Green (`test-12-green.log`): `100% tests passed out of 8` - `Vst3BusMapTest`, `Vst3HostTest`,
`Vst3ChunkProbeTest`, `Vst3EffectIntegrationTest`, `Vst3EditorTest`, `Vst3InstrumentFixtureProbe`,
`Vst3InstrumentTest`, `Vst3InstrumentIntegrationTest`. The effect binary directly:
`test-9-cases.log`, `Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 1151ms`, TEST_EXIT=0.

Isolation of the tempo defect (round 2's point 2): with the *block start* correct and the position
computed as `tick * Engine::framesPerTick()` - a temporary edit of the one line, then restored -
`./Vst3EffectIntegrationTest` (`test-10-scalar.log`, EXIT=1) fails only the tempo case (`block 14 at
tick 9: the plug-in was told 2271; the elapsed project time to that tick is 3583`), 13 of 14 pass.
`src/core/AudioEngine.cpp` was restored from a byte-identical copy (sha256
`3f950f71ab21ebbce806238de826178e1d561d31cc6e422df7e759e62eb4c37f` before and after).

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                              # gate-1.log          EXIT=0
```

```
feature-check kads-5458 (base 8e48d6bd3, 15 changed files)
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

## 5. Collateral check

- Every caller of what changed: `HostedPlugin` has two users, `Vst3Effect`
  (`plugins/Vst3Effect/Vst3Effect.cpp:237-248`) and `Vst3Instrument`
  (`plugins/Vst3Instrument/Vst3Instrument.cpp:423-434`); both report the same engine value. The host's
  own reset path (`prepare()`) was already clearing the position and its flag and is unchanged.
- Every target that compiles `AudioEngine.h` or `Vst3Host.h` was rebuilt in both states
  (`build-11-red.log`, `build-12-green.log`, both EXIT=0): `zene`, `vst3effect`, `vst3instrument`,
  `Vst3BusMapTest`, `Vst3HostTest`, `Vst3ChunkProbeTest`, `Vst3EffectIntegrationTest`, `Vst3EditorTest`,
  `Vst3InstrumentTest`, `Vst3InstrumentIntegrationTest`, `Vst3InstrumentFixtureProbe`.
- A host that never calls `setTransportPosition()` keeps the old counter numbering and no flag:
  asserted, not assumed, in the second half of `testTransportPositionAdvancesPerChunk`.
- `m_periodStartFrame`/`m_periodStartTick` and the punch gate are unchanged; the new atomic is a new
  quantity beside them, so the punch region and export paths read exactly what they read before.
- Old projects: the fix reads project state and saves nothing; no format, limit or check was added
  that could reject existing data.

## 6. Limits of what is verified here

- The host has no loop-unwrapped clock, so `continousTimeSamples` keeps the host's own frame count
  and is left unmarked (`kContTimeValid` clear). That is the optional field, and leaving it invalid
  is what the reviewer asked for when a correct clock is unavailable. Documented at
  `plugins/Vst3Effect/Vst3Host.cpp:615-621` and `plugins/Vst3Effect/Vst3Host.h:246-264`.
- TSan does not run on this box. The publication is one relaxed store per period and one relaxed
  load per plug-in request, within the same render thread's period; `snapshot()` is documented
  lock-free and allocation-free and is exercised by the engine's own timing path.
- The effect is driven immediately after `renderNextPeriod()` rather than through a mixer channel
  (the same order STAGE 2 uses for a channel's chain); the harness chain also caps a processed bus
  at the engine period, so a request longer than the period cannot be exercised through
  `Vst3Effect::processImpl` - the per-chunk offset is pinned on the host (1061 frames into 512).
- `Engine::framesPerTick()` lags a mid-block tempo change by one period (its follower updates after
  the advance). The fix does not read that scalar, so the reported position is unaffected; it is
  only used in the tests' message strings and as the negative control.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `test-11-red.log` EXIT=8 after `git apply -R fix.patch` (REVERSE_EXIT=0) and `build-11-red.log`
  EXIT=0; `test-12-green.log` EXIT=0 after `git apply fix.patch` (APPLY_EXIT=0) and
  `build-12-green.log` EXIT=0. The five failing cases are quoted in section 4.
- **The test is deterministic: no wall-clock timing, sleeps or races (the seam and the injected values are named here).** No sleep, thread, timer or
  clock: positions are injected with `Song::setPlayPos(<ticks>, Song::PlayMode::Song)`, playback is
  `Song::playSong()` with the device stopped by the fixture's `initTestCase`, and each block start is
  read synchronously between `AudioEngine::renderNextPeriod()` calls; the plug-in's answer is its
  own saved state, read synchronously after `chain.processAudioBuffer()` returns.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** Both `HostedPlugin`
  users are updated; the publisher runs where the other period-start values are captured and before
  the advance; the per-chunk path keeps the chunk's first frame; the engine value is the tempo-map
  integral, not the scalar (isolated by `test-10-scalar.log`). All eleven targets were rebuilt in
  both states.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.** Nothing is saved or loaded by this change: no file format, attribute,
  limit or check was added, and no command or undo step. `m_periodStartFrame`/punch gate unchanged; a
  host that reports no position keeps the old numbering and no flag (asserted).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** Not applicable - the verdict is FIXED and the pre-fix code is
  quoted in section 1.
- **Gates:** `gate-1.log`, RESULT: PASS, EXIT=0; no new complexity or file-length item.
- **No test is skipped or weakened:** no `QSKIP`/`QEXPECT_FAIL` added; the four integration cases and
  the host case are ordinary slots and pass in `test-12-green.log`.

## Other findings

- `plugins/ClapEffect/ClapEffect.cpp:222-226` and `plugins/ClapInstrument/ClapInstrument.cpp:333-337`
  report only tempo and playing state to CLAP plug-ins; CLAP's transport event
  (`clap_event_transport`) would need the same position plumbing. Out of this finding's scope (VST3),
  not changed.
- `Song::getFrames()` / `Song::currentFrame()` use `m_playMode`, which is `PlayMode::None` until the
  transport has run (`src/core/Song.cpp:1193`), so a stopped-and-never-played song reports frame 0
  even after a seek on the `Song` timeline. Callers that mean the project should ask for
  `PlayMode::Song` explicitly, as the engine's new publisher does. Not changed here.
- `TempoMap::addEvent()` does not activate the map: a map carrying events stays inactive until
  `setActive(true)`. That is intended (`tests/src/core/TempoMapTest.cpp` pins the inactive case), but
  it is easy to miss when authoring one in a test or a command; noted for the tempo-map lane.
