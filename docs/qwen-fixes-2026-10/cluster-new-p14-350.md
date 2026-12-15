FALSE-POSITIVE

# Cluster new-p14-350: file drops and the track edit lock

Finding (Luna's patrol, BUG 10): "The file-drop path calls `dropFileAndReport()` without checking
`EditLocks`; the lock check only covers clip-selection paste and mouse-created clips. Lock a track and drop a
WAV file onto its lane. The file can still create a clip there."

## Verdict: FALSE-POSITIVE - the drop is refused, one layer below the GUI

The GUI helper does not check `EditLocks` itself, and it does not need to: it does not create a clip. It runs
the registered command `clip.import_file`, and that command refuses a locked track twice over - in the
registry's pre-flight and in its own handler. A locked lane therefore takes no clip from a file drop, which is
exactly what the finding says it does. No product code was changed in this job; the change is a regression test
that pins the behaviour, and it was proven to catch this defect by removing the guard (below).

Final run evidence (logs in `~/.config/kads/zene/state/runs/new-p14-350.r1/logs/`):

| Run | Log | Exit |
| --- | --- | --- |
| build of the test target, final layout | `build-5-parts.log` | 0 |
| new tests, shipped tree | `test-6-parts-green.log` | 0, "Totals: 4 passed, 0 failed, 0 skipped" |
| guard removed (the finding's defect injected) | `test-7-parts-red.log` | **2**, "Totals: 2 passed, 2 failed" |
| guard restored, `zene` rebuilt | `test-8-parts-restored.log` | 0, "Totals: 4 passed, 0 failed, 0 skipped" |
| sibling family (6 tests) | `test-9-family-final.log` | 0, "100% tests passed out of 6" |
| gates | `gates-2.log` | 0, "RESULT: PASS" |

The red run's own words, from `test-7-parts-red.log`:

```
FAIL!  : ArrangerFileDropTest::anAudioFileDroppedOnALockedLaneMakesNoClip() '!refused.dropOn(lane, QPoint(2 * PixelsPerBar, 10))' returned FALSE. (a locked lane took a file drop and made a clip)
FAIL!  : ArrangerFileDropTest::aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip() '!onClip.dropOn(clipView, QPoint(0, 5))' returned FALSE. (a locked track's clip took a file drop and made a clip)
```

## Evidence that the guard is there (file:line)

The drop never touches the model. Every route ends in `clip.import_file`:

- `src/gui/tracks/TrackContentWidget.cpp:559-567` - the lane: `dropFile()` -> `arrangerdrop::dropFileAndReport(mime, getTrack(), tick, modifiers)`.
- `src/gui/clips/ClipView.cpp:468-473` - a file dropped on a clip is forwarded to its lane's `dropFile()`.
- `src/gui/tracks/TrackView.cpp:418-423` - the track header: `dropFileAndReport(..., m_track, ...)`.
- `src/gui/tracks/SampleTrackView.cpp:240-243` - the browser's sample drag: `arrangerdrop::importFileAndReport(..., getTrack(), ...)`.
- `src/gui/editors/TrackContainerView.cpp:567-573` - below the tracks: no track, so a new track is made; there is no lock to respect.
- `src/gui/ArrangerFileDrop.cpp:113-127` - `importPath()` puts the track id in the arguments (`:118`) and runs
  `clip.import_file` (`:120`); `:177-183` is `dropFileAndReport()`, which only adds the status-bar notice.

`clip.import_file` refuses a locked track in both of its gates:

- `src/core/EditLocks.cpp:197-207` - `EditLocks::refuses()`: a mutating command that names a locked track or a
  locked clip is refused with a reason (`trackRefused`, `src/core/EditLocks.cpp:121-127`).
- `src/core/ControlRegistry.cpp:368-371` and `:448` - the registry asks `lockedOut()` before the handler runs
  and returns `ControlErrorKind::Refused` with that reason.
- `src/core/ControlCommandsClipImportFile.cpp:281-285` - the handler's own check, in `targetTrack()`: a locked
  track is refused before anything is created, independently of the registry's pre-flight.

The contract is written down at the paste path too: `src/gui/tracks/TrackContentWidget.cpp:418-420`,
"0.5.0 L12 (WF-044): a locked track takes no new clips - not by a click, a drop or a paste". The command-level
refusal is already pinned by `tests/src/core/ClipImportFileTest.cpp:579-586` (a locked track refuses
`clip.import_file` and the project state is unchanged).

The guard is not a late arrival: `git blame` shows `src/core/ControlCommandsClipImportFile.cpp:281` comes from
`53c2e07b87` (2026-10-09), the same commit that added `src/gui/ArrangerFileDrop.cpp`,
`TrackContentWidget::dropFile` and `ClipView`'s file-drop branch. The GUI drop path never existed on this branch
without the refusal behind it, so the reported defect - a WAV drop making a clip on a locked track - has never
been present here.

## The regression test

Slots are declared in `tests/src/gui/ArrangerFileDropTest.cpp:572-577` and their bodies live in the new
`tests/src/gui/ArrangerFileDropTestParts1.h:26-77`, included at `ArrangerFileDropTest.cpp:587` - the same
part-header layout `ArrangerTimelineTest` uses. They drive the real widgets with real
`QDragEnterEvent`/`QDropEvent`s of `text/uri-list` file URLs (the `PluginDrag` harness already in the file),
against a track locked through the registered `track.set_locked` command:

- `anAudioFileDroppedOnALockedLaneMakesNoClip` - the drop on a locked lane is not accepted, no clip is made,
  `stateOf()` (every track's clip count plus the undo depth) is untouched, the status bar says the track is
  locked; then the same drop on the same lane after `track.set_locked {locked:false}` does make the clip. The
  second half is what makes the refusal the lock's and not a broken drop.
- `aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip` - the other two routes into a locked track: onto one of
  its clips, and onto its header. Both refused, state untouched, the one pre-existing clip stays.

Why a part header: Gate 7 counts *code* lines (comments and blank lines excluded) and
`ArrangerFileDropTest.cpp` stood at 476 of the 500 limit at the base commit; the two slots are 46 code lines, so
keeping them inline would have pushed an old file to 522 and tripped the ratchet. The bodies therefore move to
their own header, the main file adds 3 code lines (479) and the new header measures 46. The header is a
fork-NEW test source, so it is registered in `tests/all-sources.txt` and `tests/fork-sources.txt` (both lists
still end with a newline, and `all-sources-reproduce` passes).

## Test matrix

| Path | Covered by |
| --- | --- |
| normal: a file drop on an unlocked lane still makes a clip | `aMidiFileDroppedOnAnInstrumentLaneBecomesAClipAtTheDropTick`, `anAudioFileDroppedOnASampleLaneBecomesASampleClipAndSurvivesItsDeletion` (existing), and the second half of the new lane test |
| failure: a locked lane / clip / header takes no clip | the two new tests, run both with the guard and with it removed |
| reconfiguration: unlocking lets the very same drop land | second half of `anAudioFileDroppedOnALockedLaneMakesNoClip` |
| exhaustion / resource limits | not applicable: no new limit, buffer or pool in this job (no product line changed) |
| audio thread | not touched: no per-period code, no `Song*`/`AudioEngine*`/transport/undo file changed |
| supported platforms | the test uses only Qt 5.15 API already used in this file (`QDragEnterEvent`, `QDropEvent`, `QCoreApplication::sendEvent`, `QTEST_MAIN`); no Qt-6-only call, no `windows.h` name |

## Commands and exit codes (copied from the logs)

Build and run of the new tests against the shipped tree:

```
cmake --build build --target ArrangerFileDropTest -j4          > logs/build-5-parts.log        EXIT=0
cd build/tests && ./ArrangerFileDropTest anAudioFileDroppedOnALockedLaneMakesNoClip \
    aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip          > logs/test-6-parts-green.log   EXIT=0
```

The defect injected - `logs/experiment-guard-removed.patch` deletes the lock block at
`ControlCommandsClipImportFile.cpp:281-285` and lets `clip.import_file` past `EditLocks::refuses`:

```
git apply logs/experiment-guard-removed.patch                   APPLY_EXIT=0
cmake --build build --target ArrangerFileDropTest -j4          > logs/build-6-parts-red.log     BUILD_EXIT=0
cd build/tests && ./ArrangerFileDropTest anAudioFileDroppedOnALockedLaneMakesNoClip \
    aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip          > logs/test-7-parts-red.log     EXIT=2
```

The guard restored, and `zene` rebuilt before believing the green run:

```
git apply -R logs/experiment-guard-removed.patch                REVERSE_EXIT=0
git status --short   -> only the test files and the two manifests; no product file left modified
cmake --build build --target ArrangerFileDropTest zene -j4     > logs/build-7-parts-restored.log BUILD_EXIT=0
cd build/tests && ./ArrangerFileDropTest anAudioFileDroppedOnALockedLaneMakesNoClip \
    aFileDroppedOnALockedTracksClipOrHeaderMakesNoClip          > logs/test-8-parts-restored.log EXIT=0
```

The family (six tests around the area):

```
cd build/tests && ctest -R '^(ArrangerFileDropTest|ClipImportFileTest|ProjectStateTest|ArrangerTimelineTest|LoopDropWarpTest|ArrangementModesTest)$' \
    --output-on-failure                                        > logs/test-9-family-final.log   EXIT=0
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log  EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology /
        doc-figures / complexity / file-length      RESULT: PASS   (5 changed files)
```

Earlier runs of the same experiment with the two slots inline in `ArrangerFileDropTest.cpp` are in
`build-1.log`/`test-1.log`/`build-2.log`/`test-3.log`/`build-3.log`/`test-4.log`/`build-4-family.log`/
`test-5-family.log` and `gates-1.log`: same outcomes (0, 2, 0, family 0, gates PASS). They are superseded by the
part-header layout above, which is what is committed, and the layout change is what moved the file-length gate
from FAIL to PASS.

Three logs were written more than once and the versions quoted here are the final ones: `test-2.log` first held
a run launched from the wrong directory (`cd build/tests/Development` failed, so nothing ran);
`test-5-family.log` first held a run that failed with EXIT=8 only because four sibling test binaries had not been
built yet ("Could not find executable .../ClipImportFileTest"); `gates-1.log` is the pre-split run.

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it.** There is no product change
in this job - the guard is existing code - so the honest equivalent is the inverse experiment, and it is in the
log folder: remove the two guard sites (`experiment-guard-removed.patch`), rebuild (`build-6-parts-red.log`,
BUILD_EXIT=0), run the new tests (`test-7-parts-red.log`, **EXIT=2**, both slots fail with "a locked lane/clip
took a file drop and made a clip"), restore (`git apply -R`, REVERSE_EXIT=0), rebuild `zene`
(`build-7-parts-restored.log`, BUILD_EXIT=0), run again (`test-8-parts-restored.log`, **EXIT=0**, 4 passed, 0
skipped). The tests therefore detect the defect the finding describes.

**2. The test is deterministic.** No wall clock, no `sleep`, no timers, no threads, no injected failure
schedule: the drag and drop are `QCoreApplication::sendEvent()` calls delivered synchronously to the real lane,
clip view and track view; positions are constants (`Bar = 192`, `PixelsPerBar = 40` set through
`arrangement.zoom` + `arrangement.scroll` in `init()`); the lock is set through the registered
`track.set_locked` command; the assertions are clip counts, `stateOf()` (track clip counts plus the undo depth)
and the status-bar text. The only event-loop interaction is one `QCoreApplication::processEvents()` after
`clip.add` so the clip's view exists before it is dropped on - the same call the existing tests in this file
already make.

**3. Completeness: every caller and sibling was checked.** All five GUI entry points of a file drop were walked
in the code: lane (`TrackContentWidget.cpp:559-567`), clip (`ClipView.cpp:468-473`), track header
(`TrackView.cpp:418-423`), the browser's sample drag (`SampleTrackView.cpp:240-243`) and below the tracks
(`TrackContainerView.cpp:567-573`, which has no track to lock and must keep working - covered by the existing
`aFileDroppedBelowTheTracksGetsANewTrackAndOneUndoRemovesBoth`). Three of them are driven by the new tests; the
fourth (`SampleTrackView`, the browser drag) runs the same `arrangerdrop::importPath()` -> `clip.import_file`
call with the same `track` argument as the header route, so the same two gates refuse it. The two gates
themselves were read end to end (`EditLocks.cpp:197-207`, `ControlRegistry.cpp:368-371` and `:448`,
`ControlCommandsClipImportFile.cpp:281-285`).

**4. No collateral damage.** Not one product line changed: the committed diff is the test declarations
(`ArrangerFileDropTest.cpp:572-577`, `:587`), the new `ArrangerFileDropTestParts1.h`, and one line in each of
`tests/all-sources.txt` and `tests/fork-sources.txt`. No saved format, project loader, undo record, command list
or limit was touched, so old projects load and render exactly as before and no other caller can be rejected by a
check that did not exist before this job. The six-test family passed (`test-9-family-final.log`, EXIT=0), and the
registration gates pass with the new header in place (`gates-2.log`: fork-sources, all-sources-reproduce PASS).

**5. FALSE-POSITIVE evidence.** `src/gui/ArrangerFileDrop.cpp:120` runs `clip.import_file` with the track id;
`src/core/ControlCommandsClipImportFile.cpp:281-285` refuses a locked track in the handler;
`src/core/EditLocks.cpp:205-206` refuses it in the registry's pre-flight, reached from
`src/core/ControlRegistry.cpp:448`. The behaviour is pinned by the existing
`tests/src/core/ClipImportFileTest.cpp:579-586` and now by `tests/src/gui/ArrangerFileDropTestParts1.h:26-77`
through the real widgets. The `git blame` on `ControlCommandsClipImportFile.cpp:281` (`53c2e07b87`, the commit
that introduced the drop path) shows the refusal has been behind the drop from the start.

Realtime, undo and commands: no audio-thread code, no undo record and no control command was added or changed -
the diff is tests and two manifest lines.

## Other findings

- Cosmetic residue of the same area, not fixed: `TrackContentWidget::dragEnterEvent`
  (`src/gui/tracks/TrackContentWidget.cpp:305-310`) accepts a file drag on *any* lane, locked or not, so the
  cursor shows a copy over a locked track and the drop is then refused with the "locked" notice. The clip is
  never made, so this is not the reported defect; it is a hover-feedback inconsistency.
