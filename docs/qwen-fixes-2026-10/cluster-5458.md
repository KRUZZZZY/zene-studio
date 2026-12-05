FIXED

# 5458 (BUG 9): VST3 transport sample positions are not valid project positions

Verdict: REAL, fixed at the cause. `ProcessContext::projectTimeSamples` and
`ProcessContext::continousTimeSamples` were both filled from `continuousSamples`, a host-local
counter advanced by every chunk and reset by every `prepare()`; the only transport flags the host
ever set were `kPlaying` and `kTempoValid`, so the sample-time fields carried no validity. A
transport-synced plug-in was therefore told a position unrelated to the song (0 on its first block,
then 512, 1024, ... whatever the project was doing) and had no flag that said the fields were
filled in.

## 1. Decision, with the code that shows it

Before this change, `plugins/Vst3Effect/Vst3Host.cpp:709-711`:

```cpp
	context.continousTimeSamples = continuousSamples;
	context.projectTimeSamples = continuousSamples;
	continuousSamples += chunk;
```

`continuousSamples` is a member of `HostedPlugin::Impl` (`plugins/Vst3Effect/Vst3HostInternals.h:173`)
set to 0 in `HostedPlugin::prepare()` (`Vst3Host.cpp:546`) and advanced only by `chunk` - it never
reads the song. The transport surface the host had was `setTempo()` (`Vst3Host.cpp:596-601`,
`kTempoValid`) and `setTransportPlaying()` (`Vst3Host.cpp:603-608`, `kPlaying`); no caller ever gave
the host a position, and nothing set a sample-time flag. The VST3 interface itself
(`plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/vst/ivstprocesscontext.h:124,127`)
documents `projectTimeSamples` as "project time in samples (always valid)" and
`continousTimeSamples` as "project time, without loop (optional)" with `kContTimeValid`
(`:107`) saying which of the two is filled in. So the defect is real and it is the host's: the
project position existed (`Song::getTimeline(Song::PlayMode::Song)`, `include/Song.h:380-382`, and
`Song::currentFrame()`, `include/Song.h:765-768`, express it in frames), and no plug-in ever saw it.

## 2. The fix

- `plugins/Vst3Effect/Vst3HostInternals.h:174-177` - `Impl` gains `projectTimeSamples` and
  `projectTimeValid`.
- `plugins/Vst3Effect/Vst3Host.h:246-260` - new audio-thread API
  `void setTransportPosition(std::int64_t projectTimeSamples)` with the contract in its doc comment
  (per-request position, dropped by the next `prepare()`, old behaviour when never called).
- `plugins/Vst3Effect/Vst3Host.cpp:543-549` - `prepare()` clears both, next to the counter it already
  cleared, so a re-prepared plug-in never reads the previous activation's transport.
- `plugins/Vst3Effect/Vst3Host.cpp:610-619` - the setter stores the position and sets
  `ProcessContext::kContTimeValid`: `continousTimeSamples` is filled from the same clock, so the flag
  that says the sample-time field is valid belongs with it.
- `plugins/Vst3Effect/Vst3Host.cpp:721-730` - `runChunk()` reports the project position of the chunk's
  first frame (`projectTimeSamples + offset`) in both sample-time fields when a position was given,
  and keeps the old counter when it was not.
- `plugins/Vst3Effect/Vst3Effect.cpp:233-246` and `plugins/Vst3Instrument/Vst3Instrument.cpp:419-432`
  - both callers (the effect and its instrument sibling, the two paths into `HostedPlugin`) report
  `ticks * Engine::framesPerTick() + frameOffset()` of `Song::PlayMode::Song`, which is the same
  expression `Song::currentFrame()` uses for the song's play position. `PlayMode::Song` and not Song's
  current mode: it is `PlayMode::None` until the transport has run (`src/core/Song.cpp:1193`) and the
  pattern's while a pattern plays (`src/core/Song.cpp:2207`), and VST3's project time is the
  project's.

Nothing is saved, so no project or preset format changed. No command, undo step or control surface
row was added; `ControlCommandsSnapshot` is untouched.

Realtime: the added audio-thread work is two reads of an `Impl` member, one `double` multiply and one
`state` bit on the context `setTempo()` already writes; no allocation, lock, log or Qt call. The
position comes from reads the same function already performed in the same place (`song->getTempo()`,
`song->isPlaying()`); `Engine::framesPerTick()` is the relaxed atomic `Song::currentFrame()` already
reads on the render path.

## 3. Test matrix and the regression test

| path | how it is covered |
| --- | --- |
| normal | `Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition` - a fresh effect at bar 21, stopped: the plug-in's first block reports that position, not 0, plus `kContTimeValid` and `kTempoValid` |
| seek | `Vst3EffectIntegrationTest::testASeekMovesTheProjectPositionBackwards` - bar 20 then bar 1 on one instance: the reported position must go DOWN (a counter cannot) |
| chunking / exhaustion | `Vst3ChunkProbeTest::testTransportPositionAdvancesPerChunk` - 1061 frames into a 512-frame block: first frame of each chunk at `Base`, `Base + 512`, `Base + 1024`, flag on every chunk |
| reconfiguration | same case, second half: `prepare()` again clears the witness and the flag; a host that reports no position keeps the old counter (0, 512, 1024) and sets no flag - the no-collateral-damage pin |
| audio thread | no new allocation/lock/log (see above); no new per-period function |
| platforms | the fixture's state blob uses fixed-width `int32`/`int64` only (no bitfields), mirrored in `tests/src/plugins/Vst3ChunkProbeState.h` with a `static_assert` on its size; no Qt 6-only API was added |

Subject: `tests/data/vst3-chunk-probe` (the in-tree MIT fixture, the repo's idiom for "a plug-in that
says what the host told it") gained a transport witness - the `ProcessContext` sample-time fields and
state flags of the first and the most recent call of an activation, saved in its state blob (version
2). The layout is mirrored once, in the new `tests/src/plugins/Vst3ChunkProbeState.h`, which
`Vst3ChunkProbeTest` now includes (its own mirror struct was replaced by the shared one) and
`Vst3EffectIntegrationTest` uses. `tests/CMakeLists.txt:6734-6740` gives the integration test the
fixture's bundle path and its build dependency.

The test drives `Vst3Effect::processImpl()` through `EffectChain::processAudioBuffer()` - the
product entry point, no command and no test hook - and reads the plug-in's own account through
`Vst3Effect::plugin()->saveState()`. Positions are injected with `Song::setPlayPos(ticks,
Song::PlayMode::Song)`; nothing is timed, slept or raced.

## 4. Commands, as run (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5458.r1/logs`)

RED - the final test set, product fix absent (`git status` showed only test files modified):

```
cmake --build build --target Vst3EffectIntegrationTest -j4     # build-5-red.log   EXIT=0
cd build/tests && ctest -R Vst3EffectIntegrationTest --output-on-failure
                                                              # test-4-red.log    EXIT=8
```

```
FAIL!  : Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition()
         'state.projectTimeFirst != 0' returned FALSE. (the plug-in was told the host's own frame
         counter, not the project's position)
FAIL!  : Vst3EffectIntegrationTest::testASeekMovesTheProjectPositionBackwards()
         Actual (before.projectTimeLast): 0   Expected (projectFrameOf(farTick)): 1512000
Totals: 10 passed, 2 failed, 0 skipped, 0 blacklisted
```

GREEN - with the fix:

```
cmake --build build --target zene vst3effect vst3instrument Vst3BusMapTest Vst3HostTest \
  Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest Vst3InstrumentTest \
  Vst3InstrumentIntegrationTest Vst3InstrumentFixtureProbe -j4   # build-6-green.log  EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure              # test-5-green.log    EXIT=0
```

`100% tests passed out of 8`: `Vst3BusMapTest`, `Vst3HostTest`, `Vst3ChunkProbeTest`,
`Vst3EffectIntegrationTest`, `Vst3EditorTest`, `Vst3InstrumentFixtureProbe`, `Vst3InstrumentTest`,
`Vst3InstrumentIntegrationTest`. The new cases, run directly:

```
build/tests/Vst3EffectIntegrationTest  # test-6-green-cases.log EXIT=0
PASS : testTheFirstBlockReportsTheProjectPosition()
PASS : testASeekMovesTheProjectPositionBackwards()
Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted

build/tests/Vst3ChunkProbeTest         # test-7-green-probe.log EXIT=0
PASS : testTransportPositionAdvancesPerChunk()
Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted
```

Step 4b - the test catches the bug:

```
git diff -- plugins/Vst3Effect/Vst3Host.h plugins/Vst3Effect/Vst3Host.cpp \
  plugins/Vst3Effect/Vst3HostInternals.h plugins/Vst3Effect/Vst3Effect.cpp \
  plugins/Vst3Instrument/Vst3Instrument.cpp > .../logs/fix.patch      # 138 lines, EXIT=0
git apply -R .../logs/fix.patch                                       # EXIT=0
cmake --build build --target Vst3EffectIntegrationTest -j4            # build-7-revert.log EXIT=0
cd build/tests && ctest -R Vst3EffectIntegrationTest --output-on-failure
                                                                      # test-8-4b-red.log  EXIT=8
git apply .../logs/fix.patch                                          # EXIT=0
cmake --build build --target zene vst3effect vst3instrument Vst3EffectIntegrationTest \
  Vst3ChunkProbeTest Vst3HostTest Vst3EditorTest Vst3InstrumentTest -j4
                                                                      # build-8-reapply.log EXIT=0
cd build/tests && ctest -R Vst3 --output-on-failure                   # test-9-4b-green.log EXIT=0
```

`test-8-4b-red.log` fails exactly the two new cases; `test-9-4b-green.log` is `100% tests passed out
of 8`. `Vst3ChunkProbeTest`'s new case calls the API the fix adds, so it builds only in the green
state - that is why 4b rebuilds and runs the integration test, the behavioural subject.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                                      # gate-3.log EXIT=0
```

The first run after the commit caught the one thing the earlier run could not see: the new test
header was untracked then, so `fork-sources` and `all-sources-reproduce` passed on 10 changed files
and failed on 12 (`gate-2.log`, EXIT=1: "tests/src/plugins/Vst3ChunkProbeState.h NOT IN
tests/fork-sources.txt ... FAIL: all-sources.txt does not match the recipe in its own header"). Its
home is `tests/all-sources.txt` - this manifest's own rule at `tests/fork-sources.txt:351-353` says a
new fork test source belongs there by default - so the entry was added in the recipe's sorted place
(between `tests/src/plugins/Vst3BusMapTest.cpp` and `tests/src/plugins/Vst3ChunkProbeTest.cpp`), and:

```
feature-check kads-5458 (base 8e48d6bd3, 12 changed files)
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
  (`plugins/Vst3Effect/Vst3Effect.cpp`) and `Vst3Instrument`
  (`plugins/Vst3Instrument/Vst3Instrument.cpp`); both now report the position. `HostedPlugin::prepare`
  has one implementation and one behavioural change (it clears a field it already cleared siblings
  of).
- Every target that includes `Vst3Host.h` was rebuilt: `zene`, `vst3effect`, `vst3instrument`,
  `Vst3BusMapTest`, `Vst3HostTest`, `Vst3ChunkProbeTest`, `Vst3EffectIntegrationTest`,
  `Vst3EditorTest`, `Vst3InstrumentTest`, `Vst3InstrumentIntegrationTest`,
  `Vst3InstrumentFixtureProbe` (`build-6-green.log`, `build-8-reapply.log`, both EXIT=0, no warnings).
- A host that never calls `setTransportPosition()` (the unit tests, and any future non-song host)
  keeps the previous numbering and no flag - asserted in `testTransportPositionAdvancesPerChunk`'s
  second half, so the old behaviour is pinned rather than assumed.
- Old projects: the fix reads project state and saves nothing; no format, limit or check was added
  that could reject existing data.

## 6. Limits of what is verified here

- This host has no loop-unwrapping clock, so `continousTimeSamples` equals `projectTimeSamples`: at a
  loop wrap the continuous clock follows the timeline back instead of counting on. That is documented
  in the `setTransportPosition()` doc comment. Unwrapping it would need the loop's length and wrap
  count from the song, a separate change; the finding asks for the song timeline and the validity
  flag.
- `Vst3Effect::processImpl()` cannot be handed a request longer than the engine period (the chain
  caps the bus at it, measured: 549 requested, 256 delivered), so the per-chunk offset arithmetic is
  pinned on the host (1061 into 512) rather than through the effect.
- I did not run TSan: it does not run on this box (AGENTS.md). The race argument is by design - the
  value is read where `getTempo()`/`isPlaying()` are already read, and the added state is a
  POD write-then-read on the render path with no cross-thread ownership.

## Self-check

Answering the pre-submit check's items one by one:

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `logs/test-4-red.log` EXIT=8 (fix absent, rebuilt: `build-5-red.log` EXIT=0) and
  `logs/test-5-green.log` EXIT=0. Repeated with the patch reversed and re-applied in step 4b:
  `git apply -R logs/fix.patch` EXIT=0, `build-7-revert.log` EXIT=0, `logs/test-8-4b-red.log`
  EXIT=8; `git apply logs/fix.patch` EXIT=0, `build-8-reapply.log` EXIT=0,
  `logs/test-9-4b-green.log` EXIT=0 (8/8 of `ctest -R Vst3`). The failing assertions are quoted in
  section 4.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values).** No sleep, no thread, no clock: the positions are injected with
  `Song::setPlayPos(<ticks>, Song::PlayMode::Song)` (bar 21 = 3840 ticks, then bar 1 = 192 ticks) and
  the engine's device is stopped by the existing `initTestCase`; the reads are the in-tree
  chunk-probe fixture's own state blob, taken synchronously after `chain.processAudioBuffer()`
  returns. The host-level case injects `Base = 1512000` through `setTransportPosition()` and its
  chunk boundaries (512/512/37) come from the block size the plug-in itself declared, not from a
  timer.
- **The fix is at the cause and complete: every caller and sibling was checked and stays
  consistent.** `HostedPlugin` has exactly two users, `Vst3Effect` and `Vst3Instrument`, and both
  report the position (`Vst3Effect.cpp:233-246`, `Vst3Instrument.cpp:419-432`); `prepare()` is the
  one place the host's transport state is reset, and it now resets the position with the counter it
  already reset; the per-chunk path (`runChunk`) reports the chunk's first frame. All eleven targets
  that compile `Vst3Host.h` were rebuilt (`build-6-green.log`, `build-8-reapply.log`, EXIT=0, no
  warnings) and the eight `Vst3*` ctests pass.
- **No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it.** Nothing is saved or loaded by
  this change: no file format, attribute, limit or check was added, and no command or undo step (so
  the `ControlCommandsSnapshot` canary is untouched). A host that never reports a position keeps the
  old numbering and no flag - asserted, not assumed, by the second half of
  `testTransportPositionAdvancesPerChunk` (`unreported` = 0, 512, 1024 and `kContTimeValid` clear).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable -
  the verdict is FIXED; the pre-fix code is `plugins/Vst3Effect/Vst3Host.cpp:709-711` (quoted in
  section 1) and the red run fails on exactly that value.
- Gates: `gate-3.log`, RESULT: PASS, EXIT=0, no new complexity or file-length item (the earlier
  `gate-2.log` FAIL and why it happened are in section 4).
- No test is skipped or weakened: no `QSKIP`/`QEXPECT_FAIL` was added; the three new cases are
  ordinary slots and appear as `PASS` in `test-6-green-cases.log` and `test-7-green-probe.log`. The
  existing `initTestCase` skips in the two test files are pre-existing and untouched.
- Reverifiable: the five product files' diff is `logs/fix.patch`; the tests are the two files named
  above plus the fixture and the shared mirror header, and the new header is registered in
  `tests/all-sources.txt`.

## Other findings

- `plugins/ClapEffect/ClapEffect.cpp:222-226` and `plugins/ClapInstrument/ClapInstrument.cpp:333-337`
  report only tempo and playing state to CLAP plug-ins; CLAP's transport event
  (`clap_event_transport`) would need the same position plumbing. Out of this finding's scope
  (VST3), not changed.
- `Song::getFrames()` / `Song::currentFrame()` use `m_playMode`, which is `PlayMode::None` until the
  transport has run (`src/core/Song.cpp:1193`), so a stopped-and-never-played song reports frame 0
  even after a seek on the `Song` timeline. Callers that mean the project should ask for
  `PlayMode::Song` explicitly, as the two VST3 callers now do. Not changed here.
- The test-harness chain caps a processed bus at the engine period, as noted above; a request larger
  than the prepared block cannot be exercised through `Vst3Effect::processImpl`.
