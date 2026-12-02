FIXED

# gui-1202: Export Tracks renders each file only to its own track length

## Cause (file:line, pre-fix)
- src/gui/modals/ExportProjectDialog.cpp:560 -- the Export Tracks dialog calls RenderManager::renderTracks().
- src/core/RenderManager.cpp:158 renderTracks() started the queue without freezing the song length; renderNextTrack() (:90-94) mutes every other track, and Song::updateLength() during export ignores muted tracks, so each file got its own track's length. exportStems() already froze the length (setExportLengthOverrideBars) but the GUI/CLI --render-tracks path did not.

## Fix
- renderTracks() now calls the new freezeProjectLength() (shared with exportStems()) before the first mute, pinning the whole-song length via Song::setExportLengthOverrideBars; endStemExport() (new `m_lengthFrozen` flag) puts the override and tail back at finish/abort. File naming (N_name.wav) and the default 1-bar tail are unchanged; exportStems(alignToProjectLength=false) still renders the legacy trimmed lengths.
- Not changed (by design / out of scope): every unmuted instrument/sample track is still exported, so an empty track still yields a silent file.
- No src/gui, Song*, audio-thread or command change.

## Regression test
tests/src/core/StemExportTest.cpp::perTrackExportFilesShareTheSongLength (renderTracks on the 3-track demo project; every file must match the mix's frame count; override/tail restored). Existing product API only.

## Commands (EXIT codes from the logs in /home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-export-stems-per-track-or-bus-6df5d524a1d5.r1/logs)
- GREEN build: cmake --build build --target StemExportTest -j4 > build-green-1.log -> EXIT=0
- GREEN test: cd build/tests && ctest -R StemExport --output-on-failure > test-green-1.log -> StemExportTest Passed (EXIT=8 only because ControlStemExportTest was not yet built)
- 4b: git diff -- include/RenderManager.h src/core/RenderManager.cpp > fix.patch && git apply -R fix.patch -> EXIT=0; rebuild (build-red-1.log) EXIT=0; ctest -R StemExport > test-red-1.log -> EXIT=8, StemExportTest FAILED: "perTrackExportFilesShareTheSongLength() 'allStemsAligned(files, m_mix, &why)' returned FALSE. (stem 264448 frames/2 vs the mix 617216/2)" (test-red-1-detail.log)
- git apply fix.patch -> EXIT=0; rebuild (build-green-2.log) EXIT=0; ctest (test-green-2.log) StemExportTest Passed
- Family: build ControlStemExportTest EXIT=0 (build-ctl-1.log), build zene EXIT=0 (build-zene-1.log); cd build/tests && ctest -R StemExport > test-family-1.log -> EXIT=0, StemExportTest, ControlStemExportTest, ControlStemExportVerb all Passed (100%).
- Gates: python3 feature_check.py <worktree> > gates-1.log -> EXIT=0, RESULT: PASS (all 8 gates PASS).

## Self-check
- Red/green: reverted product diff -> test FAILS (ctest EXIT=8, 264448 vs 617216 frames); with fix -> PASSES (EXIT=0 for the family run).
- Deterministic: no timing or sleeps in the assertion; it compares frame counts of files rendered offline to the mix's frame count, waiting on the manager's finished() signal (the 120 s timer is only a hang guard, as in the neighbouring tests).
- Complete/consistent: callers of renderTracks() are ExportProjectDialog.cpp:560 (GUI) and main.cpp:1640 (CLI --render-tracks); both go through the fix. exportStems() was changed to use the same freezeProjectLength() and keeps its behaviour (StemExportTest + ControlStemExportTest pass, including the unaligned trimmed case). BounceInPlace::renderTracks is a separate, unrelated function.
- Collateral: no saved-data or format change; the override is a transient Song export setting reset to 0 (tail 1) on finish/abort, as exportStems already did. CLI --render-tracks files now also match the song length (intended).
- Thread/realtime: all changes run on the GUI/CLI thread in RenderManager; nothing on the audio thread.
- Registration: RenderManager.h/.cpp and StemExportTest.cpp are existing, already-registered files (feature_check fork-sources / no-upstream-regression PASS).
- Skips in test: none added.
- Unverified: the live GUI flow (gui.py seed basic / Export Tracks) was not driven; the test exercises the same RenderManager::renderTracks() the dialog calls (ExportProjectDialog.cpp:560). Local TSan not available.

## Other findings
- Export Tracks still writes a (silent) file for an unmuted track with no clips.

Delegation: Haiku ran the red/green build+ctest sequence (including the 4b patch revert/reapply) and the ControlStemExportTest/zene builds plus family ctest; I read the logs and diff myself.
