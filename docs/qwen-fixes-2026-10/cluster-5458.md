FIXED

# Cluster 5458 · VST3 project sample position

## Decision and fix

The finding was real. At `8e48d6bd35`, `plugins/Vst3Effect/Vst3Host.cpp:709`–`:711` gave both sample fields the host activation's frame counter. At `1a5add2971`, the effect at `plugins/Vst3Effect/Vst3Effect.cpp:242`–`:245` and instrument at `plugins/Vst3Instrument/Vst3Instrument.cpp:428`–`:431` read the already-advanced song cursor and converted its entire tick history at the current rate. That revision also advertised the same looping value as continuous time at `plugins/Vst3Effect/Vst3Host.cpp:618` and `:727`–`:729`.

The round-2 snapshot at `89e1c1de4b:src/core/AudioEngine.cpp:1061`–`:1077` happened before Song normalized the first frame. In this run both plug-ins received sample 2646 at the boundary of the loop [2, 6), where the first sample was 882. The effect also received 3528 after a seek that playback corrected to 882. See `test-03-red.log`.

- `src/core/Song.cpp:585` resolves seeks into the active loop. `:604`–`:645` normalizes elapsed ticks and handles wraps. `:653`–`:659` publishes the resolved first sample before scheduling frames. The stopped and Link-hold branches at `:504`–`:518` publish the arrangement cursor.
- `src/core/AudioEngine.cpp:1113`–`:1121` uses `TempoMap::framesAtTick()` with the song's global tempo, adds the resolved within-tick offset, and rounds to the nearest project sample. `src/core/TempoMap.cpp:248`–`:274` integrates the earlier segments. The nearest-sample decision also removes the one-sample truncation seen at a half-sample mapped seek.
- `plugins/Vst3Effect/Vst3Effect.cpp:238`–`:242` and `plugins/Vst3Instrument/Vst3Instrument.cpp:424`–`:428` read the same value. `plugins/Vst3Effect/Vst3Host.cpp:610`–`:621` keeps `kContTimeValid` clear, and `:724`–`:736` supplies the first sample plus the chunk offset. The SDK marks `projectTimeSamples` always valid and defines optional `continousTimeSamples` as project time without the loop at `plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/vst/ivstprocesscontext.h:124`–`:127`.

## Regression matrix

The test device is stopped. The effect runs as a master mixer insert and the instrument runs through its registered `InstrumentPlayHandle`. Both cases call `AudioEngine::renderNextPeriod()`. Each test reads its plug-in's saved witness after the render jobs finish. The tests set ticks, within-tick offsets and tempo events explicitly and calculate expected samples from the fixture's sample rate and authored tempo segments. There are no timer waits, sleeps or races in the regression.

| Path | Case |
| --- | --- |
| Stopped seek and reseek on the same effect | `Vst3EffectIntegrationTest::testTheFirstBlockReportsTheProjectPosition` |
| Consecutive rolling blocks | `Vst3EffectIntegrationTest::testEachBlockOfPlaybackReportsItsStartPosition` |
| Mapped change and rolling and stopped seeks after it | `Vst3EffectIntegrationTest::testATempoChangeIsIntegralToTheProjectPosition` |
| Loop entry correction, first-sample wrap, interior wrap and optional validity | `Vst3EffectIntegrationTest::testALoopWrapMovesThePositionBackAndLeavesContinuousInvalid` |
| Instrument stopped seek, boundary wrap and next rolling block | `Vst3InstrumentIntegrationTest::testEnginePlaybackReportsProjectPosition` |
| Oversized request, chunk offsets, reprepare and unreported-position fallback | `Vst3ChunkProbeTest::testTransportPositionAdvancesPerChunk` |
| Realtime | Fixed-capacity tempo snapshot, bounded integration and one lock-free atomic publication before the render jobs |
| Platform | Linux build and tests. Qt 5, MSVC and macOS builds were outside this session. |

The pre-edit matrix and the configured test inventory are in `matrix-01.txt` and `test-01-inventory.log`.

## Observed samples

The first green run at 44,100 Hz and 256 samples per block recorded the sequences below in `test-04-green.log`. All probe observations had `kContTimeValid` clear.

| Path | Project sample sequence |
| --- | --- |
| Effect stopped seek and reseek | 1693440 → 84672 |
| Effect rolling | 42336 → 42592 → 42848 → 43104 |
| Effect tempo change | 185 before → 441 at change → 697 → 953 → 84893 rolling seek → 84893 stopped seek |
| Effect loop | 882 corrected entry → 2390 before boundary → 882 at boundary → 2518 at the start of the interior-wrap block → 1010 in the next block |
| Instrument | 42336 stopped seek → 2390 before boundary → 882 at boundary → 1138 in the next block |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5458.r3/logs`.

```text
test-01-inventory.log  EXIT=0
cd build/tests && ctest -N -R 'Vst3|TempoMap|Loop|AudioEngine'
build-01-red.log  EXIT=2
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest Vst3ChunkProbeTest
test-02-red-effect.log  EXIT=8
cd build/tests && ctest -R ^Vst3EffectIntegrationTest$ --output-on-failure
build-02-red.log  EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest Vst3ChunkProbeTest
test-03-red.log  EXIT=8
cd build/tests && ctest -R 'Vst3(Effect|Instrument)IntegrationTest' --output-on-failure
build-03-green.log  EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3BusMapTest Vst3HostTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest Vst3InstrumentFixtureProbe Vst3InstrumentTest Vst3InstrumentIntegrationTest TempoMapTest SongEmptyLoopRangeTest
test-04-green.log  EXIT=0
cd build/tests && ctest -R 'Vst3|^TempoMapTest$|^SongEmptyLoopRangeTest$' -V --output-on-failure
patch-01-save.log  EXIT=0
git diff -- include/AudioEngine.h src/core/AudioEngine.cpp src/core/Song.cpp plugins/Vst3Effect/Vst3Effect.cpp plugins/Vst3Instrument/Vst3Instrument.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5458.r3/logs/fix.patch
patch-02-reverse.log  EXIT=0
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5458.r3/logs/fix.patch
build-04-reversed.log  EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest
test-05-reversed.log  EXIT=8
cd build/tests && ctest -R 'Vst3(Effect|Instrument)IntegrationTest' -V --output-on-failure
patch-03-restore.log  EXIT=0
git apply /home/kruzzzzy/.config/kads/zene/state/runs/5458.r3/logs/fix.patch
build-05-restored.log  EXIT=0
cmake --build build -j4 --target zene vst3effect vst3instrument Vst3BusMapTest Vst3HostTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest Vst3InstrumentFixtureProbe Vst3InstrumentTest Vst3InstrumentIntegrationTest TempoMapTest SongEmptyLoopRangeTest
test-06-restored.log  EXIT=0
cd build/tests && ctest -R 'Vst3|^TempoMapTest$|^SongEmptyLoopRangeTest$' -V --output-on-failure
gate-01.log  EXIT=0
env FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/5458.r3/logs/gate-01-detail python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5458
```

The first build attempted to link the instrument integration executable against a typeinfo symbol that the loadable module does not export. It failed with `undefined reference to typeinfo for lmms::Vst3Instrument`. The regression now checks the factory descriptor and uses the established downcast for that module. The next build succeeded.

The red rollback reported 2646 instead of 882 in both wrappers at the boundary, 3528 instead of 882 at effect loop entry, and 84892 instead of 84893 at the mapped seek. The first green and restored runs both passed 10 of 10 CTest targets. The gate table in `gate-01.log` has eight PASS rows. The completion command is `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5458 5458`, with its unpiped result in `submit-01.log`.

## Self-check

- **Red and green.** The two integration targets both fail in `test-05-reversed.log` (EXIT 8) with the five product files reversed. `test-06-restored.log` (EXIT 0) passes both targets, the rest of the VST3 family, `TempoMapTest` and `SongEmptyLoopRangeTest`. Both stopped-seek probes and the chunk, reprepare and fallback cases pass.
- **Determinism.** The regression stops the audio device, injects the project cursor, offsets and map, drives one render per observation, and reads the actual plug-in context after each render. A test assertion checks the samples and the transport flags. The loop case also checks the wrap count.
- **Cause, callers and realtime.** Song resolves the cursor once before the stage that dispatches work. The only product consumers of `periodStartProjectFrame()` are the effect and instrument paths cited above. The audio publisher copies one fixed 128-event snapshot (`include/TempoMap.h:339`–`:346`), uses bounded integration and stores a lock-free scalar. The worker queue publishes each job through an atomic pointer and waits for completion (`src/core/AudioEngineWorkerThread.cpp:279`–`:330`). The new path adds no allocation, free, lock, wait, signal or logging. Local TSan was unavailable.
- **Collateral and undo.** The original fractional timeline and the capture, punch and frozen-bus inputs follow their existing paths. The fix adds no saved fields, limits, control commands or undo edits. The integration family includes plug-in state round-trips. The instrument witness appends bytes only on the opt-in test instance. There is no GUI change. The tree had no root `Testing/` entry when this run began.
- **Verdict.** The code and red observations above establish a real timing defect. The `ALREADY-FIXED` and `FALSE-POSITIVE` evidence paths do not apply.
