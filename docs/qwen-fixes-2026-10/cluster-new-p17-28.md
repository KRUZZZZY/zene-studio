FIXED

# Cluster new-p17-28: "Temporary stem snapshots may break relative media paths"

new-p17-28: FIXED (round 2; round 1's FALSE-POSITIVE was wrong for rack zones)

## What was wrong

`render.stems` saves the session to `QDir::tempPath()/zene-stems-<pid>-<ms>.mmp` and the `exportstems`
child opens that copy (`src/core/ControlCommandsRenderStems.cpp:392-414`). A `local:` reference resolves
against the directory of the project file being read (`src/core/PathUtil.cpp:49-60`).

Round 1 showed that sample clips, AudioFileProcessor, SlicerT, Sf2, Gig, Patman, Sfz and Vestige store
their media through `PathUtil::toShortestRelative`, which never yields `local:`. Rack zones are the
exception. `RackZones::loadSettings` and `addZone` keep `zone.sample` exactly as given
(`src/core/RackZones.cpp:256`, `:116-118`). `loadRackZoneSample` resolves that reference only to decode
the sample (`src/core/RackZones.cpp:84-87`), and `RackZones::saveSettings` used to write `zone.sample`
unchanged. A zone added with `local:media/tone.wav` plays in the open project, because `local:` resolves
against that project's folder. The snapshot, though, carried `sample="local:media/tone.wav"`.

The result is worse than the finding predicted. `DataFile::hasLocalPlugins`
(`src/core/DataFile.cpp:1216`) refuses any document with a `local:` attribute outside the sample-clip and
AudioFileProcessor elements. The child therefore refuses the whole snapshot ("Project file contains local
paths to plugins, which could be used to run malicious code."), and the stem export fails. The RED run
below shows exactly that refusal.

## Fix (src/core/RackZones.cpp, `RackZones::saveSettings`)

When a zone's sample has loaded, the zone is written with the reference the engine stores for it,
`zone.loaded->audioFile()`. That value is `PathUtil::toShortestRelative(zone.sample)`, set in
`loadRackZoneSample` at `src/core/RackZones.cpp:87`, and it is the same rule every other sample owner
uses. It is an absolute or config-based path, never `local:`. A reference that did not load is still
saved exactly as it was read, which is the documented contract in `include/RackZones.h` ("A reference
that does not load ... is KEPT - it saves back unchanged").

The change is at the cause, so every path that writes rack zones gets it:
- **Owners of a `RackZones`:** the mixer channel's rack, instrument layers
  (`src/core/ControlCommandsRackLayers.cpp`) and MIDI parts (`src/core/ControlCommandsPluginParts.cpp`).
  All three serialise through `RackZones::saveSettings`.
- **Temporary-render siblings:** render.render (`src/core/ControlCommandsProject.cpp:457-460`), the render
  queue (`src/core/ControlCommandsRenderQueue.cpp:100-103`), the mastering run
  (`src/core/ControlCommandsMasteringRun.cpp:215`) and bounce-in-place (`src/core/BounceInPlace.cpp:202`).
  Each one goes through `Song::saveProjectFile`, which calls the same writer, so each is fixed the same way.

Nothing runs on the audio thread. `saveSettings` runs on the control/main thread and reads a
`shared_ptr` that the zone already holds, so it adds no allocation in render code. Loading is unchanged,
so old projects load exactly as before. In-memory `zone.sample`, and the `sample` field the listing
returns (`src/core/ControlRackSupport.cpp:148`), are unchanged.

Registration: `tests/upstream-modifications.txt` has a new line for `src/core/RackZones.cpp`. The file is
already listed in `tests/fork-sources.txt`.

## Regression test

`tests/src/core/ControlStemExportTest.cpp`, `aSnapshotKeepsAProjectRelativeRackZoneSample`:
1. Writes `project/media/tone.wav`, then saves and opens `project/song.mmp` as the original project.
2. Adds a rack zone with sample `local:media/tone.wav` and checks the precondition that it loads.
3. Runs `render.stems` through the existing fake child. A new seam, `ZENE_FAKE_STEM_KEEP_PROJECT`, copies
   the snapshot the child receives to `elsewhere/snapshot.mmp`, a folder with no `media/` beside it.
4. Opens that snapshot, checks the load was not refused, and checks that the zone's sample loaded.

The test is deterministic: no timing and no sleeps, and the seam is an environment variable. It has no
skips.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-28.r2/logs)

- `cmake --build build --target zene ControlStemExportTest -j4 > logs/build-2.log 2>&1` gave EXIT=0. `ctest -R ControlStemExportTest --output-on-failure > logs/test-2.log` gave EXIT=0. test-1.log (EXIT=8) is from an earlier fixture that could not load at all, for the same `local:` refusal; it was replaced.
- RED: `git diff -- src/core/RackZones.cpp > logs/fix.patch && git apply -R logs/fix.patch` gave EXIT=0. Then a rebuild (build-3.log, EXIT=0) and `ctest -R ControlStemExportTest --output-on-failure > logs/test-3.log` gave **EXIT=8**:
  `FAIL!  : ControlStemExportTest::aSnapshotKeepsAProjectRelativeRackZoneSample() 'Engine::getSong()->loadRefusal().isEmpty()' returned FALSE. (refused .../elsewhere/snapshot.mmp: Project file contains local paths to ...`, followed by `Totals: 8 passed, 1 failed, 0 skipped`.
- GREEN: `git apply logs/fix.patch` gave EXIT=0. Then a rebuild (build-4.log, EXIT=0) and `ctest -R ControlStemExportTest --output-on-failure > logs/test-4.log` gave **EXIT=0** (`100% tests passed out of 1`).
- Rack-zone family: `cmake --build build --target RackZonesTest RackZoneFeedRunTest RackZoneRoutingTest -j4` (build-5.log, EXIT=0) and `ctest -R RackZone` (test-5.log) gave EXIT=0, 3/3 passed.
- Wider family: `ctest -R 'InstrumentLayer|RackZone|ControlStemExport|PluginParts' --output-on-failure > logs/test-6.log` gave EXIT=8, 6/7 passed. The one failure is InstrumentLayerZonePublishTest, at its precondition `'!m_device.isEmpty()' ... (no loadable instrument: build the instrument plugins (e.g. the audiofileprocessor target))`: this build tree had no instrument plugin built. After `cmake --build build --target audiofileprocessor -j4` (build-7.log, EXIT=0), `ctest -R InstrumentLayerZonePublishTest --output-on-failure > logs/test-7.log` gave EXIT=0 (`100% tests passed out of 1`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` gave EXIT=0, `RESULT: PASS` (all 8 gates PASS, complexity and file-length included).

## Self-check

- **RED without the fix, GREEN with it:** test-3.log EXIT=8 failing in the new slot, and test-4.log EXIT=0. Commands above.
- **Deterministic:** the seam is the `ZENE_FAKE_STEM_KEEP_PROJECT` environment variable read by the test binary's own fake `exportstems` child. There is no wall clock, no sleep and no race. The child has finished before `render.stems` returns (`waitForFinished`).
- **At the cause and complete:** the fix is in the one writer of rack zones (`RackZones::saveSettings`), shared by the mixer rack, instrument layers and MIDI parts. The temporary-render siblings were checked and all reach it through `Song::saveProjectFile` (listed above). The tests that cover those owners pass: test-5 and test-7.
- **No collateral damage:** load code is unchanged, so old projects load as before. A zone whose reference did not load is still saved verbatim, so missing-media references are preserved. A loaded zone now saves the path every other sample owner saves. For a `local:` zone, that path used to make the saved document unloadable (`DataFile::hasLocalPlugins`). No limit or check was added.
- **Realtime / undo / commands:** no audio-thread code changed, no control command was added, and undo is untouched.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is FIXED.

Delegation: Sonnet wrote the regression test I designed and ran the RED/GREEN cycle (build-1..5, test-1..5). It found that a `local:` zone cannot be loaded from a file at all, so it changed the fixture to add the zone at runtime. I reviewed the diff and the logs. DeepSeek ran the wider ctest family and the gates, but its log folder was read-only in its sandbox and the logs were lost, so I reran those steps myself (test-6, build-7, test-7, gates-1). Haiku was unavailable this session.

## Other findings

- A rack zone added at runtime with a `local:` reference that does NOT load is still written as `local:`, as the "kept unchanged" contract requires. `DataFile::hasLocalPlugins` (`src/core/DataFile.cpp:1216`) then refuses any document containing it, both a normal save and a render snapshot. Deciding whether `rack.zone_add` should refuse or normalise a `local:` argument is a contract question that I left alone here.
- InstrumentLayerZonePublishTest asserts, rather than skips, when no instrument plugin is built (`tests/src/core/InstrumentLayerZonePublishTest.cpp:391`, `:459`). On a tree without plugins it fails for an unrelated reason.
