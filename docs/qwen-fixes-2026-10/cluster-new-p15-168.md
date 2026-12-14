FIXED

# cluster new-p15-168: track removal left dangling pointers in a multi-track / stem render

new-p15-168: FIXED (single-bug job; not batched with new-p9-386 / new-p9-387)

## Verdict: REAL

Before the fix, `include/RenderManager.h` held the render queue as raw pointers
(`std::vector<Track*> m_tracksToRender; std::vector<Track*> m_unmuted;`). Each
render is asynchronous: `RenderManager::render()` starts a `ProjectRenderer` thread
and returns, and the renderer's `finished()` signal re-enters `renderNextTrack()`
through the event loop. In the old `src/core/RenderManager.cpp:65-107`,
`renderNextTrack()` popped the next `Track*`, called `track->setMuted(...)` on
every entry of `m_unmuted` and `pathForStem/pathForTrack(renderTrack)` (which reads
`track->name()`). `restoreMutedState()` (old :243-251) called `setMuted(false)` on
every entry. None of these checked whether the track still existed. Deleting a track
from the GUI (`delete track`, see `src/core/ControlEditSupport.cpp:466-471`)
between two renders left a freed pointer in both vectors.

The RED run shows it: the new test deletes a queued track while the first stem
renders, and the process aborts inside `renderNextTrack()`:

```
pure virtual method called
Received signal 6 (SIGABRT)
#16 0x000055decf4c644a in lmms::RenderManager::renderNextTrack() ()
```
(logs/02-test-red.log; the same stack again in logs/09-test-4b-red.log)

## Fix (at the cause)

- `include/RenderManager.h`: both queues are now `std::vector<QPointer<Track>>`
  (Track is a QObject through Model). A deleted track reads back as null. Adds the
  private helper `Track* popNextLiveTrack()`.
- `src/core/RenderManager.cpp` `popNextLiveTrack()`: pops entries until it finds a
  live track. If none is left it returns nullptr, and `renderNextTrack()` takes the
  existing end-of-queue path (`restoreMutedState(); endStemExport(); emit finished();`).
  A skipped track in a stem export still increments `m_stemsRendered`, so the files
  after it keep their track-order index (the contract in the comment
  "Stems are queued in track order (see exportStems), so the counter gives each file
  the number of the track it came from"). For `renderTracks()` the number is
  `m_tracksToRender.size() + 1`, which already counts skipped entries.
- The mute loop in `renderNextTrack()` and `restoreMutedState()` skip null entries.
- `pathForStem` / `pathForTrack` only ever receive the live pointer that
  `popNextLiveTrack()` returned.

Siblings checked: `abortProcessing()` goes through `restoreMutedState()` (covered).
`updateConsoleProgress()` reads only the vector sizes (no dereference).
`collectTracksToRender()` / `renderTracks()` / `exportStems()` fill the vectors from
live `Track*` (implicit conversion to QPointer). No other code reads these private
members.

Scope, kept deliberately: mute-restore semantics are unchanged (that is
new-p9-387). A track that undo brings back during an export is a **new object**. It
is not in the queue, so it is neither rendered nor touched by
`restoreMutedState()`: the old entry for the deleted object is null and gets skipped.

Realtime: all changed code runs on the GUI/CLI thread (`renderNextTrack` is a slot of
the main-thread RenderManager, reached by a queued connection from the renderer
thread). Nothing changed on the audio thread. QPointer construction and copies happen
only when the queue is filled and popped, on the main thread. No undo or control
commands were added. Local TSan does not run on this box. The design argument is
that QPointer is read and cleared only on the thread that owns both the
RenderManager and the Track deletion (the GUI thread), so it does not race.

## Regression test

`tests/src/core/StemExportTest.cpp`, `StemExportTest::deletedQueuedTrackIsSkipped`.
It uses the existing real-render harness (Engine + RenderManager + ProjectRenderer
+ AudioFileWave, with the `QEventLoop` pattern from `StemExportTestSupport.h`). It
calls `exportStems()`, which starts the Bass stem and returns before that stem
finishes, because the renderer's `finished()` is queued to the test thread. It then
`delete`s the queued Pad track and runs the loop. It asserts that the export emits
`finished()`, that the only files are `01_Bass.wav` and `03_Lead.wav` (Lead keeps
its track-order number), that both are non-silent, and that the surviving tracks are
unmuted. Afterwards it reloads the three-track project. The order is deterministic:
`renderNextTrack()` cannot run before the event loop does. The 120 s QTimer is only
a hang guard, copied from the harness, and no assertion depends on timing.

## Commands and EXIT codes (copied from this session's logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-168.r1/logs`)

| step | command | EXIT |
|---|---|---|
| RED build (DeepSeek, test only) | `cmake --build build --target zene StemExportTest -j4` | 0 |
| RED | `cd build/tests && ctest -R '^StemExportTest$' --output-on-failure > logs/02-test-red.log` | 8 (SIGABRT in renderNextTrack) |
| GREEN build | `cmake --build build --target zene StemExportTest ExportWavWriteErrorTest MasteringTest SurroundExportTest AccessibilityWalkTest ExportChannelsTest ExportProjectDialogPresetTest ExportQualityControlsTest -j4 > logs/03-build-green.log` | 0 |
| GREEN | `ctest -R '^StemExportTest$' --output-on-failure > logs/04-test-green.log` | 0 |
| family build | `cmake --build build --target ControlStemExportTest MasteringChoicesGuiTest MasteringReleaseGuiTest MasteringSequenceTest MasteringTestSourceMix -j4 > logs/06-build-family.log` | 0 |
| family | `ctest -R 'StemExport\|ExportWavWriteError\|Mastering\|SurroundExport\|AccessibilityWalk\|ExportChannels\|ExportProjectDialogPreset\|ExportQualityControls' --output-on-failure > logs/07-test-family.log` | 8: 18/19 pass; only MasteringSequenceTest fails (environmental, see below) |
| 4b revert | `git diff -- include/RenderManager.h src/core/RenderManager.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build --target zene StemExportTest MasteringSequenceTest -j4 > logs/08-build-4b-red.log` | 0 |
| 4b red | `ctest -R '^StemExportTest$' --output-on-failure > logs/09-test-4b-red.log` | 8 (`pure virtual method called`, frame `lmms::RenderManager::renderNextTrack()`) |
| MasteringSequenceTest without the fix | `ctest -R '^MasteringSequenceTest$' --output-on-failure > logs/10-test-masteringseq-nofix.log` | 8 (same 6 failures: fails without the fix too) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build --target zene <all 14 test targets above> -j4 > logs/11-build-4b-green.log` | 0 |
| 4b green | `ctest -R '^StemExportTest$' --output-on-failure > logs/12-test-4b-green.log` | 0 |
| named test | `build/tests/StemExportTest deletedQueuedTrackIsSkipped > logs/14-test-named.log` | 0 (`PASS : StemExportTest::deletedQueuedTrackIsSkipped()`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/15-feature-check.log` | 0 (all PASS, RESULT: PASS) |

The header changed, so every test target that includes `RenderManager.h` was rebuilt
(directly: StemExportTest, ExportWavWriteErrorTest, MasteringTest, SurroundExportTest;
through ExportProjectDialog.h: AccessibilityWalkTest, ExportChannelsTest,
ExportProjectDialogPresetTest, ExportQualityControlsTest), along with zene.

## Registration

`tests/upstream-modifications.txt`: added entries for `include/RenderManager.h` and
`src/core/RenderManager.cpp` (both inherited). The test file is already in
`tests/fork-sources.txt:3023`.

## Self-check

submit_check.py: RESULT: PASS - submit, EXIT=0 (logs/16-submit-check.log). Its "?" items:

- **Fails without the fix, passes with it:** reverted with `git apply -R logs/fix.patch`
  (EXIT 0), rebuilt (EXIT 0): `ctest -R '^StemExportTest$'` EXIT=8, SIGABRT
  `pure virtual method called` in `lmms::RenderManager::renderNextTrack()`
  (logs/09-test-4b-red.log). Re-applied with `git apply logs/fix.patch` (EXIT 0), rebuilt
  (EXIT 0): EXIT=0 (logs/12-test-4b-green.log). Named run:
  `PASS : StemExportTest::deletedQueuedTrackIsSkipped()` (logs/14-test-named.log).
- **Deterministic:** the seam is the event loop itself. `exportStems()` returns while
  the first render's `finished()` is still queued to the test thread, so the
  `delete pad` always happens before the next `renderNextTrack()`. There are no sleeps
  and no timing assertions. The only timer is the harness's 120 s hang guard, and a
  timeout fails the test (`QVERIFY2(finished, ...)`) rather than passing it.
- **At the cause, complete:** both vectors changed type in the header, and the
  definition changed with it. Every dereference site was checked: renderNextTrack's
  mute loop, `pathForStem`/`pathForTrack` (live pointer only), `restoreMutedState()`
  (also reached from `abortProcessing()`). `updateConsoleProgress()` reads only the
  sizes. Both numbering paths stay consistent: the stem counter is incremented for
  skipped stems, and the per-track number is derived from the queue size. Every
  target that includes `RenderManager.h` was rebuilt, and its tests pass
  (logs/07-test-family.log; the one failure, MasteringSequenceTest, fails identically
  without the fix, logs/10-test-masteringseq-nofix.log).
- **No collateral damage:** no file format, project load or save path changed. No
  limit or check was added. When no track is deleted the behaviour is identical: the
  queue order, the mute pattern, the file names and the end-of-queue path are the same.
  The pre-existing StemExportTest cases (naming, alignment, tail, sum-to-mix,
  whole-project-unchanged) all pass (logs/04-test-green.log). Mute-restore semantics
  are unchanged (left to new-p9-387).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is REAL and FIXED.

Delegation: DeepSeek ran the RED build and test (call 1 of 5): build EXIT=0, ctest
EXIT=8 with SIGABRT in the new test. Its sandbox could not write the log folder
(read-only mount), so I reran every later build and test myself so the logs land in
the log folder. Sonnet and Haiku were unavailable this session (plan limit until
2026-11-26 20:50 UTC). I wrote the test and the fix myself; both are small
(~45 lines of test, ~40 lines of product code).

## Other findings

- `MasteringSequenceTest` fails in this environment with or without this fix:
  `the mastering template could not be written to
  /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt`
  (logs/07-test-family.log, logs/10-test-masteringseq-nofix.log). The cause is the
  home-cache write path in the sandbox; RenderManager is not involved. Not changed here.
