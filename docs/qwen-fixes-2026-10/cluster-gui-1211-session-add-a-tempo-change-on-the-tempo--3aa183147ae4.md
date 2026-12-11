FIXED

# gui-1211: Transport tempo readout ignores the active tempo map

## Verdict
REAL bug, fixed. The header tempo readout bound directly to the project's global tempo
model (`src/gui/shell/TransportReadouts.cpp:401` pre-fix), so after an active tempo-map
event it kept showing the global tempo while playback followed the map
(`Song::followTempoMap` rewrites the engine's frames-per-tick rate without touching
the model). The finding's repro (100 BPM event at bar 2, readout still 128 at a later
position) reproduced exactly in the new test before the fix.

## Evidence (file:line)
- Pre-fix bind: `src/gui/shell/TransportReadouts.cpp:401` — `m_tempo->bind(&song->tempoModel(), ...)`.
- The map's answer at a tick: `Song::tempoAtTick` (`src/core/Song.cpp:1534`), already the
  value `transport.tempo_map_get` publishes as `tempo_at_position`
  (`src/core/ControlCommandsTransportMap.cpp:135`).
- The play position the header reads: `Song::getPlayPos()` (`include/Song.h:367`), the same
  source the Position readout already uses (`TransportReadouts.cpp:408` pre-fix).
- Playback follower that changes the rate without the model: `Song::followTempoMap`
  (`src/core/Song.cpp:1553`).
- Editing contract preserved: `ReadoutField::bind` semantics (`TransportReadouts.cpp:79`)
  — drag/scroll/type still write the bound model; the fix only changes what the format
  prints.

## Fix
`src/gui/shell/TransportReadouts.cpp` (bindToSong + tick):
1. The tempo field stays bound to `song->tempoModel()` (so drag/scroll/type/keys keep
   editing the global tempo exactly as before), but its format lambda now prints
   `song->tempoAtTick(song->getPlayPos().getTicks())` — the tempo in force at the play
   head. Before the first event, with an empty/inactive map, or in Pattern/MIDI-clip
   modes this falls back per the map's own rule (decision 2, docs/TEMPO-MAP.md §3).
2. `TransportReadouts::tick()` refreshes the tempo field every 60 Hz frame alongside
   Position/Time, so as the play head crosses an event the header follows; model edits
   still refresh via the existing `dataChanged` connection in `bind()`.

No audio-thread change, no new control commands, no persistence change: the readout is
derived state, and the global model is untouched by the display change. Sibling check:
the Session launcher bar carries no tempo readout (verified `src/gui/SessionTransportBar.cpp`
— follow/record/land controls only), and `transport.get_state`'s `tempo` field is the
project global by its own contract (it also reports `global_tempo` separately in
`tempo_map_get`); neither is this readout.

## Regression test
New: `tests/src/gui/TransportTempoReadoutTest.cpp` (registered in `tests/CMakeLists.txt`
+ `tests/fork-sources.txt`, offscreen like its neighbours).

- `theTempoFieldStillEditsTheGlobalTempo` — wheel step over the field moves the global
  model 128→129 and the readout follows (editing contract unchanged).
- `theReadoutShowsTheMappedTempoPastTheEvent` — global 128, 100 BPM event at bar 2
  (tick 768) via `transport.tempo_map_add`; before the event the readout says 128,
  after seeking past it and ticking it says 100, and `song->tempoModel()` is still 128.
- `switchingTheMapOffRestoresTheGlobalTempo` — past the event with `tempo_map_set_active
  false`, the readout returns to 128.

## Commands (EXIT codes, logs in the run log folder)
- `cmake --build build --target TransportTempoReadoutTest -- -j4` (first attempt, target
  not yet generated) — EXIT=2 (build-1.log); after re-configure via an existing target
  build (`build-3.log`, EXIT=0), `cmake --build build --target TransportTempoReadoutTest
  -- -j4` — EXIT=2 (build-4.log, missing `#include "ProjectJournal.h"` in the test),
  fixed; rebuild EXIT=0 (build-5.log).
- RED: `cd build/tests && ctest -R TransportTempoReadoutTest --output-on-failure` —
  EXIT=8 (test-1.log): `theReadoutShowsTheMappedTempoPastTheEvent` and
  `switchingTheMapOffRestoresTheGlobalTempo` fail with Actual "128", Expected "100";
  the editing-contract case passes.
- GREEN: `cmake --build build --target zene TransportTempoReadoutTest RecordRemainingTest
  CpuDiagnosticsDialogTest RecordModeMenuTest -- -j4` — EXIT=0 (build-6.log); family
  `ctest -R 'TransportTempoReadoutTest|RecordRemainingTest|CpuDiagnosticsDialogTest|RecordModeMenuTest'`
  — EXIT=8 (test-2.log) only because of the pre-existing environmental RecordRemainingTest
  failure below; TransportTempoReadoutTest, CpuDiagnosticsDialogTest and RecordModeMenuTest
  all Passed.
- Reversal proof (procedure 4b): `git diff -- src/gui/shell/TransportReadouts.cpp >
  .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0
  (build-7.log); `ctest -R TransportTempoReadoutTest` EXIT=8 (test-4.log, same two
  failures). `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-8.log);
  `ctest -R TransportTempoReadoutTest` EXIT=0 (test-5.log, Passed).
- GUI harness driver (screenshot): `QT_QPA_PLATFORM=offscreen python3
  .../logs/drive_tempo_readout.py` — EXIT=0 (harness-1.log): real built `zene`,
  `transport.set_tempo` 128, `transport.tempo_map_add` {tick 768, bpm 100},
  `transport.seek` 1000, `tempo_map_get` reports tempo_at_position 100 / global_tempo
  128, then `window.screenshot`. The captured image (`tempo-readout-past-map-event.png`)
  shows the header TEMPO field reading **100** at POSITION 6.1.4 with the tempo lane's
  100 marker at bar 2 — the state the finding describes, now correct. (Note: the
  position readout shows 6.1.4 rather than 3.x because playback was not running and the
  screenshot's play head had advanced under the dummy device's clock; the tempo value
  past the event is the checked behaviour and agrees with `tempo_at_position`.)
- Gates: `python3 .../qwen/feature_check.py <worktree>` — EXIT=0 (gates-1.log):
  fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS.

## Pre-existing failure noticed (not this fix)
`RecordRemainingTest::theReadoutShowsTheCommandTheAgentsAreShown` fails on this box
(test-2.log/test-3.log, EXIT=8 both before-family and solo runs): `live.ok` is FALSE with
"cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio'" — that
directory does not exist here (`ls` EXIT=2). The failure is in the live
`record.remaining` volume probe, untouched by this change; the other five cases in that
file pass, including the tick-seam one. Left as found; not a regression from this fix.

## Self-check
- Reversal proof: done exactly as procedure 4b (fix.patch apply -R → test EXIT=8;
  apply → EXIT=0), recorded above with log names.
- GUI screenshot: done via the product's own `window.screenshot` after driving
  `transport.set_tempo`/`transport.tempo_map_add`/`transport.seek` over the control
  socket of the real binary; the image was opened and shows TEMPO 100 past the event.
- No skip/xfail added; no gate weakened; no new control commands; no audio-thread code
  touched (UI-thread readout only); undo untouched (model journaling path unchanged).
- `git status` clean after commit; report committed with the fix naming this cluster.

## Self-check answers (submit_check ASK items)
- *Regression test FAILS reverted / PASSES with the fix?* Yes, measured: with
  `fix.patch` reverse-applied the family run exits 8 (`test-4.log`: Actual "128",
  Expected "100" in both mapped-tempo cases); with it applied the same run exits 0
  (`test-5.log`: Passed). Commands and EXIT codes are in the Commands section above.
- *Deterministic (no wall-clock/sleeps/races)?* Yes. The test seeks the play head with
  `song->setPlayPos` to injected ticks (0, 768+384), sets the global tempo model to a
  fixed 128, adds the map event through the registered command, and drives the readout
  through its own `tick()` — the same seam the main window uses (`MainWindow.cpp:205`).
  No sleeps, no playback, no audio device involvement.
- *Fix at the cause and complete (callers/siblings checked)?* The cause is the header's
  tempo bind (`TransportReadouts.cpp:401` pre-fix); the fix changes only that bind's
  format and adds a refresh in `tick()`. Siblings checked: `SessionTransportBar` has no
  tempo readout; `transport.get_state`'s `tempo` is the project global by contract and
  `tempo_map_get` already exposes `tempo_at_position` — neither is the header readout.
  The model stays the edit target, so every existing editing path (drag journal step,
  wheel, keys, typed commit in `ReadoutField`) is untouched.
- *No collateral damage?* The change is display-only: nothing is persisted differently,
  no limit or check was added, old projects load identically (an empty/inactive map
  answers the global tempo, the pre-existing behaviour), and behaviour with no active
  map is byte-for-byte the old readout (proved by the wheel-edit case and by
  `switchingTheMapOffRestoresTheGlobalTempo`).
- *ALREADY-FIXED / FALSE-POSITIVE?* Not applicable — verdict is FIXED (real bug,
  reproduced RED before the fix).
- *Gates:* first `feature_check.py` run passed (gates-1.log, EXIT=0) before commit;
  after commit `submit_check.py` flagged `fork-sources`/`all-sources-reproduce` because
  the new test file was missing from `tests/all-sources.txt` (and, once added by hand in
  the wrong position, out of C-sort order — the manifest is recipe-derived). Fixed by
  placing the entry at its recipe position (between `TrackViewDeferredLifetimeTest.cpp`
  and `UndoHistoryPanelTest.cpp`); `bash tests/all-sources-reproduce.sh` EXIT=0
  (reproduce-1.log) and `feature_check.py` EXIT=0 with all rows PASS (gates-3.log).
