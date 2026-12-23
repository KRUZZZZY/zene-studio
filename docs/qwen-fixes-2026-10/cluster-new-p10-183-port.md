FIXED

Cluster new-p10-183-port: "Port: Live layer notes bypass the parent track's key range"
(port of `bugs/qwen-new-p10-183` onto HEAD `6eb5ab5b31`, branch
`bugs/qwen-new-p10-183-port-port`).

## Verdict: REAL, not already fixed on this base

The live input path forwards to the layer rack before the owner's own key-range gate:

- `InstrumentTrack::processInEvent` calls `m_layers.forwardInEvent(event, time, offset)` at
  `src/tracks/InstrumentTrack.cpp:598` (and once more for the MPE-consumed branch at `:593`).
  Only afterwards, in its `MidiNoteOn` case, it gates the track's own instrument with
  `event.key() >= firstKey() && event.key() <= lastKey()` at `src/tracks/InstrumentTrack.cpp:611`.
- `InstrumentLayers::forwardInEvent` (`src/core/InstrumentLayers.cpp:601-605`) forwards whatever
  `liveLayersFor` returns. `liveLayersFor` (`src/core/InstrumentLayers.cpp:501-516`) filters only
  by key validity (`validKey`) and by the rack's zones (`layerMask` at `:514`); it never read the
  owner's `firstKey()`/`lastKey()`.
- Layers are separate `InstrumentTrack`s in a private container; `newLayerTrack`/`adopt` do not
  copy `firstKey`/`lastKey`, so the layer's bounds stay 0..127 while the owner's may be 60..72.
  The layer's own note-on gate therefore lets through a key the parent track refuses.
- Before the change, searching `src/core/InstrumentLayers.cpp` for `firstKey`/`lastKey` found no
  use; the only `baseTakesNoteOn` gate is for the track's own (base) instrument, called from
  `src/tracks/InstrumentTrackNotes.cpp:381`.

The regression `tests/src/core/InstrumentLayerLiveKeyRangeTest.cpp` reproduced the bug on this
base: ctest EXIT=8 with failures at test lines 156 and 231 (see `test-1-red.log` and
`test-5-red-revert.log`).

## The fix

`src/core/InstrumentLayers.cpp:518-534` (`InstrumentLayers::admitLiveNoteOn`), single added gate
at `:527`:

```cpp
if (key < m_owner->firstKey() || key > m_owner->lastKey()) { layers = 0; }
```

The refused note-on still admits a route, but an **empty** one (mask 0). That preserves the
per-key route FIFO documented at `src/core/InstrumentLayers.cpp:513` ("Remember even an empty
route so a later off cannot consume another note's zone"): the refused note's own note-off takes
its empty route and stops nothing, and a note accepted later at the same key keeps sounding until
its own release. `forwardInEvent` is unchanged from the base code.

Completeness / siblings checked:

- `admitLiveNoteOn` has one caller, the note-on branch of `liveLayersFor`
  (`src/core/InstrumentLayers.cpp:515`). Note-offs, velocity-0 note-ons, key pressure and
  channel-wide messages do not enter this gate, so notes started before a range change still get
  their releases.
- `firstKey()`/`lastKey()` are the exact pair `InstrumentTrack::processInEvent` gates the
  instrument with (`src/tracks/InstrumentTrack.cpp:611`), so keymap-import bounds are honoured the
  same way as for the track's own notes.
- Empty-route path: `takeOldestLiveLayers` returns 0, `liveLayersFor` returns 0 layers,
  `sendToLayers(0, ...)` reaches no layer; `activeLiveLayers` ORs 0; overflow/clear paths are
  untouched.
- Full-range default (0..127) refuses nothing, so old projects and other callers keep their
  behaviour. No header changed, no save/load change, no new command, no allocation or logging on
  the audio thread; `admitLiveNoteOn` uses only stack/atomic state.

## Regression test and matrix

New file `tests/src/core/InstrumentLayerLiveKeyRangeTest.cpp`, registered at the end of
`LMMS_TESTS` (`tests/CMakeLists.txt:2168`) with its own offscreen `set_tests_properties` block
after the `RackAddChainUndoTest` block (`tests/CMakeLists.txt:4851-4854`), and listed in
`tests/all-sources.txt` (`:3157`) and `tests/fork-sources.txt` (`:3044-3045`). The train-82 rack
property list including `LayerRoutedBusMixTest` and the `RackAddChainUndoTest` block were kept
unchanged. Verified by inspecting the resulting `tests/CMakeLists.txt` diff and by the
`fork-sources` / `all-sources-reproduce` gates.

Cases (all deterministic, synchronous; no sleeps, timers, threads or wall clock; notes injected
through `InstrumentTrack::processInEvent(event, TimePos(0), 0)` and measured through
`InstrumentTrack::playingNote`):

1. `aLiveNoteOutsideTheTrackRangeReachesNoLayer` (`:149`) - normal reported failure: range
   60..72, live notes 40 and 80 reach neither the owner nor the whole-keyboard layer. Fails
   without the fix.
2. `aLiveNoteInsideTheTrackRangeStillReachesTheLayer` (`:164`) - normal path preserved: keys 60
   and 72 start on the layer and their releases end them.
3. `aNoteStartedBeforeTheRangeNarrowedStillGetsItsRelease` (`:182`) - reconfiguration: notes 40
   and 41 started at 0..127 keep their release after narrowing to 60..72, for both note-off and
   velocity-0 note-on spellings.
4. `aRefusedKeyPlaysAndReleasesOnceTheTrackPlaysIt` (`:199`) - exhaustion/refusal and recovery:
   refused key 40 starts nothing, its release leaves a sounding note 72 alone, and key 40 plays
   and releases after widening the range.
5. `aRefusedNoteKeepsItsReleaseOffALaterAcceptedNote` (`:225`) - FIFO pairing: refused note-on at
   key 40, range widened, same key accepted while the refused note is still down; the refused
   note's release must not stop the accepted note, which ends only on its own release. Fails on
   the pre-fix base (and on the earlier round-1 fix that skipped recording the empty route).

The test loads its layer from an empty track XML element rather than a plug-in module, so it needs
no instrument plug-in scan. CMake/registration and platform build are covered by the gates below.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-183-port.r3/logs`.

| Step | Command | Log | EXIT |
|---|---|---|---|
| Reconfigure via a named target after CMake edit | `cmake --build build --target zene -j4` | `build-2-reconfigure.log` | 0 |
| RED build | `cmake --build build --target InstrumentLayerLiveKeyRangeTest -j4` | `build-3-red.log` | 0 |
| RED test | `cd build/tests && ctest -R '^InstrumentLayerLiveKeyRangeTest$' --output-on-failure` | `test-1-red.log` | 8 (2 failures at `:156` and `:231`) |
| GREEN build | `cmake --build build --target zene InstrumentLayerLiveKeyRangeTest -j4` | `build-4-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R '^InstrumentLayerLiveKeyRangeTest$' --output-on-failure` | `test-2-green.log` | 0 |
| Family build | `cmake --build build --target InstrumentLayersCommandsTest InstrumentLayerZonePublishTest MidiInputTransformTest MpePlaybackTest ArticulationPlaybackTest InstrumentTrackRenderPathTest -j4` | `build-5-family.log` | 0 |
| Family test (first run) | `cd build/tests && ctest -R '^(InstrumentLayerLiveKeyRangeTest\|InstrumentLayersCommandsTest\|InstrumentLayerZonePublishTest\|MidiInputTransformTest\|MpePlaybackTest\|ArticulationPlaybackTest\|InstrumentTrackRenderPathTest)$' --output-on-failure` | `test-3-family.log` | 8 (only `InstrumentLayerZonePublishTest` failed: the fresh build tree had no `audiofileprocessor` plug-in module yet; 4 skips "this build exposes no loadable instrument") |
| Build missing test-fixture module | `cmake --build build --target audiofileprocessor -j4` | `build-6-audiofileprocessor.log` | 0 |
| Family test again | same `ctest` family command | `test-4-family.log` | 0 |
| Patch export | `git diff -- src/core/InstrumentLayers.cpp > logs/fix.patch` | `fix.patch` | 0 |
| Reverse patch | `git apply -R logs/fix.patch` | - | 0 |
| RED-on-revert build | `cmake --build build --target zene InstrumentLayerLiveKeyRangeTest -j4` | `build-7-red-revert.log` | 0 |
| RED-on-revert test | `cd build/tests && ctest -R '^InstrumentLayerLiveKeyRangeTest$' --output-on-failure` | `test-5-red-revert.log` | 8 (same 2 failures at `:156` and `:231`) |
| Re-apply patch | `git apply logs/fix.patch` | - | 0 |
| GREEN-restore build | `cmake --build build --target zene InstrumentLayerLiveKeyRangeTest -j4` | `build-8-green-restore.log` | 0 |
| GREEN-restore test | `cd build/tests && ctest -R '^InstrumentLayerLiveKeyRangeTest$' --output-on-failure` | `test-6-green-restore.log` | 0 |
| Family final build | `cmake --build build --target InstrumentLayersCommandsTest InstrumentLayerZonePublishTest MidiInputTransformTest MpePlaybackTest ArticulationPlaybackTest InstrumentTrackRenderPathTest -j4` | `build-9-family-final.log` | 0 |
| Family final test | `cd build/tests && ctest -R '^(InstrumentLayerLiveKeyRangeTest\|InstrumentLayersCommandsTest\|InstrumentLayerZonePublishTest\|MidiInputTransformTest\|MpePlaybackTest\|ArticulationPlaybackTest\|InstrumentTrackRenderPathTest)$' --output-on-failure` | `test-7-family-final.log` | 0 (7/7 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-183-port` | `gates-1.log` then `gates-2.log` | 1 then 0. `gates-1.log` failed only `fork-sources` / `all-sources-reproduce` because the new test file was untracked (`git ls-files` recipe could not see it); after `git add` of the five explicit paths, `gates-2.log` is PASS on every row. |

The initial attempt `cmake --build build --target InstrumentLayerLiveKeyRangeTest -j4` returned
EXIT=2 with `No rule to make target` because the existing Makefile target list predated the CMake
edit; building `zene` ran CMake's `cmake_check_build_system` and regenerated the build tree
(`build-2-reconfigure.log`, EXIT=0). The configure shim itself refuses direct configure
(`configure-1.log`, EXIT=97), as expected for lane trees.

## Note on commit and manifest

The product fix is only `src/core/InstrumentLayers.cpp` (+7 lines); the regression test is
`tests/src/core/InstrumentLayerLiveKeyRangeTest.cpp`. Logs and the proof manifest live outside the
worktree in the run log folder.

## Self-check

Submit-check ASK items:

- **Regression test fails with product change reverted and passes with it (exit codes).**
  After `git diff -- src/core/InstrumentLayers.cpp > logs/fix.patch` (EXIT=0) and
  `git apply -R logs/fix.patch` (EXIT=0), rebuilding `zene InstrumentLayerLiveKeyRangeTest`
  (EXIT=0) and running `ctest -R '^InstrumentLayerLiveKeyRangeTest$' --output-on-failure`
  gave **EXIT=8**, `test-5-red-revert.log`: failures at
  `InstrumentLayerLiveKeyRangeTest.cpp:156` and `:231`. After `git apply logs/fix.patch`
  (EXIT=0), rebuilding (EXIT=0), and rerunning the same ctest gave **EXIT=0**,
  `test-6-green-restore.log`: `100% tests passed out of 1`. The original pre-fix run
  `test-1-red.log` also gave EXIT=8 with the same two failures.
- **Deterministic test (name seam or injected values).** No sleep, wall clock, timer or thread is
  used: live MIDI events are injected synchronously via
  `InstrumentTrack::processInEvent(event, TimePos(0), 0)` with fixed keys 40/41/60/72/80 and
  fixed velocities 100/0, the range is set through the real `firstKeyModel()`/`lastKeyModel()`
  values 0..127 or 60..72, and state is read back via `InstrumentTrack::playingNote()`
  (`tests/src/core/InstrumentLayerLiveKeyRangeTest.cpp:107-125,149-239`). The same two cases
  failed deterministically in `test-1-red.log` (before fix) and `test-5-red-revert.log`
  (reverted fix), and passed in `test-2-green.log` and `test-6-green-restore.log`.
- **Fix at the cause and complete: every caller and sibling checked.** The gate is at the route
  admission `InstrumentLayers::admitLiveNoteOn` (`src/core/InstrumentLayers.cpp:518-534`), whose
  only caller is `liveLayersFor`'s note-on branch (`:515`). `forwardInEvent` (`:601-605`) still
  forwards note-offs, velocity-0 note-ons, key pressure and controllers unchanged so releases pair
  with their original routes. `firstKey()`/`lastKey()` match the gate
  `InstrumentTrack::processInEvent` uses at `src/tracks/InstrumentTrack.cpp:611`; the base
  instrument's own `baseTakesNoteOn` path (`src/tracks/InstrumentTrackNotes.cpp:381`) is untouched.
  Empty-route consumers `takeOldestLiveLayers`/`sendToLayers`/`activeLiveLayers` handle mask 0 as
  designed. Family tests all passed 7/7 (`test-7-family-final.log`, EXIT=0).
- **No collateral damage; old projects/data load as before; added limit does not reject legitimate
  callers.** No save/load code or header changed; default range 0..127 leaves every key admitted;
  only notes outside the owner's configured First/Last note get mask 0, and their note-off still
  consumes their own route so later accepted notes of the same key still sound
  (`aRefusedNoteKeepsItsReleaseOffALaterAcceptedNote`, `:225-239`). The described refusal limit is
  the owner track's own existing gate, not a new global limit.
- **ALREADY-FIXED/FALSE-POSITIVE item.** Not applicable: verdict is FIXED because the base code
  lacked the gate (`src/core/InstrumentLayers.cpp:514-515` before this change, no
  `firstKey`/`lastKey` use) and the regression failed on that base (`test-1-red.log`, EXIT=8).

Gate rows:

- `fork-sources` / `all-sources-reproduce`: PASS after staging the explicit paths; `gates-2.log`
  shows `RESULT: PASS`.
- `no-upstream-regression`: PASS (`src/tracks/InstrumentTrack.cpp` etc. unchanged; only the
  InstrumentLayers product file changed and the new test is fork-NEW).
- `complexity`: PASS, no new item (`admitLiveNoteOn` keeps trivial added branch; no new function).
- `file-length`: PASS, no new item.
- `no-tautology`, `check-namespace`, `doc-figures`: PASS (`gates-2.log`).
- Realtime: `admitLiveNoteOn` only compares two ints from the owner track and stores an existing
  atomic; no allocation, mutex, logging or waiting added.
- Undo/commands: no control command added, snapshot untouched.
- CMake diagnostic-checkpoint items: train-82 rack property list including `LayerRoutedBusMixTest`
  and `RackAddChainUndoTest` block kept; `src/core/InstrumentLayerLiveKeyRangeTest.cpp` appended at
  end of `LMMS_TESTS` before the closing parenthesis; separate offscreen
  `set_tests_properties(InstrumentLayerLiveKeyRangeTest ...)` block added after
  `RackAddChainUndoTest`; `LayerRoutedBusMixTest` still registered in `tests/CMakeLists.txt:851`,
  rack property list at `:4846-4848`, `RackAddChainUndoTest` property at `:4850`, new registration
  and offscreen block at `:2168` and `:4851-4854`. All target tests plus the new test registration
  are present.
- `submit_check.py`: `submit-1.log` PASS (the followed-up report/commit change only adds these
  self-check answers, no product code change).

## Other findings

- Fresh build tree needed `audiofileprocessor` built for `InstrumentLayerZonePublishTest`'s
  loadable-instrument cases; unrelated to this fix and built locally without source changes.
- No other siblings of the live note-on forwarding path were found that bypass the key range:
  note-offs, key pressure, controllers and MPE expression intentionally still forward (release
  pairing and expression), and `baseTakesNoteOn` already gates the base instrument.
