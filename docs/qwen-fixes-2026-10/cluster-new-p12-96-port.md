FIXED

# cluster new-p12-96-port: filter setup allocated on the first audio-processing period

## Verdict and evidence

REAL. The note's filter state was created lazily inside the audio path, so the first
filtered period of the first filtered note called `operator new` on the render thread.
Before the fix:

- `src/core/InstrumentSoundShaping.cpp:140-144` (pre-fix): `if( n->m_filter == nullptr )`
  built the note filter with `std::make_unique<BasicFilters<>>(...)`.
- `include/NotePlayHandle.h:58` (pre-fix) held it as
  `std::unique_ptr<BasicFilters<>> m_filter;`.
- `include/BasicFilters.h:286-291` (pre-fix): for `DoubleLowPass`/`DoubleMoog`,
  `setFilterType` created a second stage with `std::make_unique`; the render path calls
  `setFilterType` on every period, including the first.

The same fix exists on `bugs/qwen-new-p12-96` as commit `638f35a0bf`; this branch had the
old code, so this report ports that change and proves it independently here.

## Fix (both allocation sites)

- `include/NotePlayHandle.h:59-65`: the filter and its double-filter second stage are
  in-place `std::optional<BasicFilters<>>` members (`m_filter`, `m_filterSubFilter`).
  Building them in the already-allocated note-handle storage adds no `new`/`free`.
- `src/core/InstrumentSoundShaping.cpp:140-149`: the first filtered period `emplace`s
  both stages with the current output sample rate and passes the second stage to
  `setFilterType`. No allocation, free, lock, wait or log is added to the render path.
- `include/BasicFilters.h:272-307`: `setFilterType(type)` keeps its exact old behaviour
  by delegating to a new overload that accepts caller-owned second-stage storage.
  `include/BasicFilters.h:968-971` keeps the owned stage in `m_ownedSubFilter`, so the
  existing single-argument callers (DualFilter, LOMM, tests) still allocate and own
  their stage exactly as before. Only the note path supplies preallocated storage.

`clearHistory()`, `setSampleRate()` and `update()` still use the same `m_subFilter`
pointer, and the header's unique ownership of `m_ownedSubFilter` keeps `BasicFilters`
non-copyable as before.

## Regression test

`tests/src/tracks/InstrumentTrackRenderPathTest.cpp:325` -
`theFirstFilteredPeriodAllocatesNothing`. It drives the real `InstrumentTrack`, the real
Dummy instrument and a real `NotePlayHandle`, enables the filter through the saved
sound-shaping `<eldata>` path, and counts allocations/frees in the first filtered render
period with the existing allocation probe. It covers `LowPass`, `HiPass`,
`DoubleLowPass` and `DoubleMoog`. A dry reference renders the same signal with the filter
off, and the test requires the filtered output to differ, so it cannot pass vacuously.
The seam is the existing thread-local `AllocationProbe` global `operator new`/`delete`
counters; frames (64), note, filter type and signal are fixed inputs. No sleeps,
wall-clock timing, threads or races are used.

### Test matrix

| Path | Covered by |
| --- | --- |
| Normal path: first filtered period, plain type | `LowPass`, `HiPass` |
| Sibling path: double filter's second stage | `DoubleLowPass`, `DoubleMoog` |
| Failure path: allocation or free on the render path | probe allocation and free counts must both be 0 |
| Non-vacuous path: filter actually applied | filtered buffer must differ from dry |
| Reconfiguration/existing filter behaviour | `BasicFiltersSampleRateTest`, `PluginPortsMigrationTest::doubleFilterClearHistoryClearsSubfilter`, `PluginPortsMigrationTest::basicFiltersCannotBeCopied` |
| Existing note render path | `NotePlaybackTest`, `InstrumentTrackRenderPathTest` |
| Audio-thread constraints | in-place construction only; no new lock/log/command/undo step |
| Supported-platform build | changed headers rebuilt through `lmmsobjs`; `zene` links |

## Commands and EXIT codes (from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-96-port.r2/logs`

| Step | Command | Log | EXIT |
| --- | --- | --- | ---: |
| RED build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-1-red.log` | 0 |
| RED test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-1-red.log` | 8 |
| GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-2-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-2-green.log` | 0 |
| Step 4b: save product patch | `git diff -- include/NotePlayHandle.h include/BasicFilters.h src/core/InstrumentSoundShaping.cpp > .../logs/fix.patch` | - | 0 |
| Step 4b: reverse apply | `git apply -R .../logs/fix.patch` | - | 0 |
| Step 4b: RED build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-3-red-revert.log` | 0 |
| Step 4b: RED test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-3-red-revert.log` | 8 |
| Step 4b: restore apply | `git apply .../logs/fix.patch` | - | 0 |
| Step 4b: GREEN build | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | `build-4-green-reapply.log` | 0 |
| Step 4b: GREEN test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | `test-4-green-reapply.log` | 0 |
| Full affected build | `cmake --build build --target zene BasicFiltersSampleRateTest NotePlaybackTest PluginPortsMigrationTest AllocationProbeTest -j4` | `build-5-family-zene.log` | 0 |
| Clean related family | `cd build/tests && ctest -R "InstrumentTrackRenderPathTest|BasicFiltersSampleRateTest|NotePlaybackTest|AllocationProbeTest" --output-on-failure` | `test-6-family-clean.log` | 0 (4/4 passed) |
| Relevant plugin slots | `cd build/tests && ./PluginPortsMigrationTest doubleFilterClearHistoryClearsSubfilter basicFiltersCannotBeCopied` | `test-7-subfilter-slots.log` | 0 (4 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 (`RESULT: PASS`) |

The RED failure in both `test-1-red.log` and `test-3-red-revert.log` is:
`FAIL! : InstrumentTrackRenderPathTest::theFirstFilteredPeriodAllocatesNothing()
'test::tlAllocationCount == 0' returned FALSE. (the first filtered period of filter type
0 allocated 1 times)`.

`PluginPortsMigrationTest` as a whole also reports four failures caused by missing local
fixtures (`thirdparty/stk-rawwaves` is absent; the SWH Decimator fixture is not loaded).
Those are pre-existing environment failures, unrelated to this change; the two
`BasicFilters` slots in that binary pass. The clean family run above is green.

## Registration

`tests/upstream-modifications.txt` gained one line each for
`include/NotePlayHandle.h`, `include/BasicFilters.h`,
`src/core/InstrumentSoundShaping.cpp` and
`tests/src/tracks/InstrumentTrackRenderPathTest.cpp`, naming the reason and the
regression. No new product file was added; the test source is already in
`tests/fork-sources.txt`. The list file ends with a newline.

## Realtime, undo and commands

- The audio path now constructs both filter stages in preallocated storage; it does not
  allocate, free, lock, wait or log.
- No control command and no undo step is added. No GUI code changed.
- Old projects load as before: `InstrumentSoundShaping::loadSettings` is untouched and
  existing `BasicFilters` callers keep the allocating single-argument path.

## Self-check

- Decision with evidence: REAL, cited at the pre-fix `InstrumentSoundShaping.cpp:140-144`,
  `NotePlayHandle.h:58` and `BasicFilters.h:286-291`.
- The regression test FAILS with the product change reverted and PASSES with it:
  `test-1-red.log` and `test-3-red-revert.log` EXIT=8; `test-2-green.log` and
  `test-4-green-reapply.log` EXIT=0. All four runs execute
  `theFirstFilteredPeriodAllocatesNothing`, and the red failure is the recorded
  `filter type 0 allocated 1 times` assertion.
- The test is deterministic: it uses the existing thread-local allocation probe
  (`AllocationProbe.h`) around the real render call with fixed 64-frame periods and a
  fixed signal. There are no sleeps, clocks, timers or second threads; the dry output is
  a fixed-reference comparison made in the same test.
- Every caller checked: `n->m_filter` is only used by
  `InstrumentSoundShaping::processAudioBuffer`; `setFilterType`'s other callers
  (`DualFilter`, `LOMM`, tests) use the unchanged one-argument overload, and the
  `clearHistory`/`setSampleRate`/`update` readers still use the same active stage.
- No collateral damage: `InstrumentSoundShaping::loadSettings` is untouched, so old
  projects load as before; the single-argument `setFilterType` still allocates and owns
  its stage exactly as before, so no other caller is rejected or changed. The clean
  related family is 4/4 (`test-6-family-clean.log`, EXIT=0) and both `BasicFilters`
  plugin slots pass (`test-7-subfilter-slots.log`, EXIT=0).
- The verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE; the pre-fix allocation sites
  above and the RED runs are the evidence.
- Sibling commands: this commit changes no `ControlCommands*`, `ControlRegistry*`,
  `ControlReversibilityTable*` or `commands_snapshot.json` file, so the command family
  is unaffected and no canary moved.
- Realtime/undo/commands: no new audio-thread allocation, no command, no undo step.
- Registration and gates: `feature-check-1.log` EXIT=0, `RESULT: PASS`.

## Other findings

- `src/core/NotePlayHandle.cpp:92` still allocates `BaseDetuning` with `new` in the
  `NotePlayHandle` constructor. Clip notes are acquired on the audio thread, so that is
  another pre-existing audio-thread allocation, outside this finding; it is not changed
  here.
- `PluginPortsMigrationTest` needs local `thirdparty/stk-rawwaves` data and the SWH
  Decimator LADSPA fixture, which are absent in this worktree. That is why its full run
  reports four unrelated failures.
