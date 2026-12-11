IMPLEMENTED

# Q050-495 — Extract a video's audio from the GUI

Branch `feat/050-Q050-495-oc`, cut from `050/m0-train-35`'s tip on this worktree. Commit `a903fecfdb`
(feature + tests + manual + feature record); round-2 fix `e55340829e` (test-only: the added case's `QSKIP`
guard replaced by compile-time `#ifdef ZENE_HAVE_FFMPEG` assertions in both branches — see Self-check). Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/Q050-495.r3/logs/` (round 3; rounds 1–2 logs under
`Q050-495.r1/logs/`, `Q050-495.r2/logs/`). All test runs:
`unset LMMS_PLUGIN_DIR; QT_QPA_PLATFORM=offscreen`, from `build/tests` for ctest.

## What was built

The arranger video lane's context menu gains **Extract Audio from Clip** for the clip under the pointer
(`src/gui/VideoLane.cpp`, `contextMenuEvent`): it invokes the registered `video.extract_audio` with `clip` = that
clip's id and `background: true` through `ControlRegistry` — the exact call an agent makes — so the decode runs on
its background worker, is listed in the task area (`video_audio`, progress + Cancel), and the sound lands on a new
audio (sample) track at the clip's offset as one undo step. The action declares `video.extract_audio` via the
`controlCommand` property and is shown only when `VideoDecoder::available()` — hidden in builds without FFmpeg.
The manual's video paragraph now describes it. No command, schema, reversibility or format change.

## Acceptance

| # | criterion | test | what it proves | exit |
| --- | --- | --- | --- | --- |
| 1 | A menu action in the video window or video lane runs `video.extract_audio` in its background mode and shows progress in the task area | `VideoClipsGuiTest::theContextMenuExtractsTheClipsAudioInTheBackground` (sends the lane's context-menu event, picks "Extract Audio from Clip" from the live popup, checks its `controlCommand` declaration is `video.extract_audio`, follows the `video_audio` task in `TaskCenter` to Done); `ControlVideoExtractAudioGui` (`tests/control-video-extract-audio-gui.py`) | The menu item is present, declares the registered command, is triggered as a widget (not the handler called), and the background decode is listed as a `video_audio` task | 0 (`test-5-gated.log`, `test-10-ctest.log`) |
| 2 | The extracted audio lands on a new audio track aligned to the video's offset; the action is undoable | both tests above | Clip at tick 192 → new sample track, one clip starting at 192, WAV on disk; one `control.undo` removes the track, WAV stays; transcript test redoes and screenshots the aligned clip under the video span | 0 (`test-14-harness-split.log`) |
| 3 | A GUI test runs the action on the in-tree test video fixture; builds without FFmpeg hide the action | `VideoClipsGuiTest::theContextMenuExtractsTheClipsAudioInTheBackground` (`videotest::makeClip`; `#ifdef ZENE_HAVE_FFMPEG` branch asserts the fixture exists, the `#else` branch asserts unavailability/`Requires`/hidden lane); `VideoClipsNoFfmpegCheck`, `NoFfmpegVideoClipsCompileCheck` | The GUI test runs the real menu action on the fixture clip. The item is gated on `VideoDecoder::available()` (false without FFmpeg); both shadow-config compile gates pass for the touched units, re-proving the new `#else` branch compiles and asserts without FFmpeg | 0 (`test-4-gates.log`, round 3) |

Negative control (re-run in round 3, r3 logs): product hunk (`src/gui/VideoLane.cpp`, `include/VideoLane.h`)
reversed, tests kept, rebuilt (`build-2-red.log`, exit 0) → `./VideoClipsGuiTest` exit 1, only the new case
failing (`'found' returned FALSE. (the lane's context menu offers no Extract Audio from Clip item)`,
`test-2-red.log`); restored and rebuilt (`build-3-restored.log`) → `VideoClipsGuiTest` +
`ControlVideoExtractAudioGui` pass (`test-3-restored.log`, exit 0), and `VideoTrackTest` + `VideoClipsTest` +
both no-FFmpeg shadow gates pass (`test-4-gates.log`, exit 0). Neighbours `VideoTrackTest`,
`ReversibilityContractTest`, `ControlCommandsSnapshot` also pass (round 1: `test-4-restored.log`,
`test-13-gates.log`); `python3 tests/doc-figures-gate.py` PASS, exit 0 (`doc-figures-1.log`). The prescribed snapshot script
(`research/reviews/m1-session-2026-10-12/scratch/m0/snapshot_live.py`) does not exist on this box; the in-tree
equivalent (`tools/mcp-zene-control/snapshot_commands.py` from a live dump) ran exit 0 (`snapshot-2.log`) but its
diff is the train's pre-existing description staleness (21 descriptions), unrelated to this unit — no command
metadata changed here, so the committed snapshot is kept as is and that staleness is reported, not imported.

Screenshot: `video-extract-audio-lane.png` (sha256 in the proof manifest) — the arranger with the video lane's
red/blue tiles and, aligned under them on the new "fixture (video a…" track, the extracted clip with its waveform,
after undo+redo of the landing step. Driven by `tests/control-video-extract-audio-gui.py` via
`window.screenshot` in the real app; the menu trigger itself is proved in-process by `VideoClipsGuiTest`.

## Self-check

- **Each new test FAILS with the product change reverted, then PASSES restored.** Reversed
  `src/gui/VideoLane.cpp`+`include/VideoLane.h` (patch saved as `revert-product.patch`), rebuilt
  `VideoClipsGuiTest` (`build-2-red.log`, exit 0), ran it directly: exit 1, exactly
  `theContextMenuExtractsTheClipsAudioInTheBackground` failing with `'found' returned FALSE. (the lane's context
  menu offers no Extract Audio from Clip item)` (`test-2-red.log`); the other five cases passed (Totals: 5 passed,
  1 failed, **0 skipped**). Restored and rebuilt (`build-3-restored.log`, exit 0): `VideoClipsGuiTest` +
  `ControlVideoExtractAudioGui` exit 0 (`test-3-restored.log`); the same control in round 1 agreed (exit 8 under
  ctest, `test-3-red.log` there). The round-2 test-only fix (`e55340829e`) changed no product code, so the red
  control is unchanged in kind; the case now takes the `#ifdef ZENE_HAVE_FFMPEG` branch on this box and asserts
  the fixture exists instead of skipping.
- **Every acceptance criterion proven by a test I ran.** Criterion 1: `VideoClipsGuiTest::
  theContextMenuExtractsTheClipsAudioInTheBackground` exit 0 (`test-1-green.log`, `test-3-restored.log`; menu
  item found in the live popup, declared `video.extract_audio`, `video_audio` task listed and Done) plus
  `ControlVideoExtractAudioGui` exit 0 (`test-3-restored.log`, `test-5-harness.log`). Criterion 2: same GUI test
  (new sample track, clip start 192, one undo removes it, WAV kept) and the transcript test (track count,
  `clip.list` start 192, undo/redo, screenshot) exit 0 (`test-5-harness.log`). Criterion 3: fixture-driven GUI
  test exit 0; hiding is the `VideoDecoder::available()` gate, the `#else` branch asserts
  `!VideoDecoder::available()`, `video.get_state` answering `Requires` and the lane staying hidden, and
  `VideoClipsNoFfmpegCheck`/`NoFfmpegVideoClipsCompileCheck` exit 0 against the new branch (`test-4-gates.log`).
- **No weakened test (round-1 review).** The external check flagged the `QSKIP` guard I added in round 1.
  `e55340829e` removes it: compile-time selection with assertions in both branches, exactly the neighbouring
  pattern. A scan of the full diff vs base `be86a89e2f` for added `QSKIP`/`QEXPECT_FAIL`/`GTEST_SKIP`/
  `pytest.skip`/`xfail`/`@skip` tokens finds **zero added lines** (459 added lines scanned; the pre-existing
  `QSKIP` guards of neighbouring cases are untouched pre-existing code, not part of this diff). No existing test,
  assertion, gate or ratchet was weakened or deleted.
- **One undo step; honest reversibility.** No new or changed command: `video.extract_audio` keeps its declared
  `true_inverse` class (one undo removes the landed track, the WAV stays on disk, as its description already
  says); both tests prove exactly one undo step and `ReversibilityContractTest` passes unchanged
  (`test-13-gates.log`). No metadata change, so no snapshot/A16 update (live regeneration differs only in the
  train's pre-existing stale descriptions — reported above, `snapshot-2.log`).
- **Nothing on the audio thread.** The change is one menu action on the interface thread invoking the registered
  command; decoding stays on the existing `video.extract_audio` background worker and `TaskCenter` task — no
  allocation, lock, wait, I/O or signal added to any audio-path function (the submit check's realtime line
  PASSes). Local TSan does not run on this box; this is design reading, not a sanitizer run.
- **Old projects load/render as before; new data round-trips.** No format change at all (the landed track is an
  ordinary sample track holding a WAV, created by the pre-existing command); `VideoTrackTest` (attach/extract/
  undo/save-load of the single-video track) passes unchanged (`test-4-restored.log`). Save/load of the landed
  track is the ordinary sample-track path, proven in-process by the undo assertions; no new persisted field
  exists to round-trip.
- **Completeness (real user path, agent path, edges).** User: right-click a clip in the arranger video lane →
  Extract Audio from Clip → task-area progress → aligned track (GUI test + live screenshot). Agent: the same
  `video.extract_audio {clip, background:true}` over the socket (transcript test; MCP `zene_video_extract_audio`
  is generated from the unchanged registry entry). Edges tried: clip at a non-zero offset (192, alignment
  asserted, not 0); undo/redo around the landing; WAV kept after undo; right-click on a clip only (off-clip the
  menu has no extraction item, by construction of the surrounding branch); no-FFmpeg builds (item hidden by the
  `available()` gate, compile gates green); a clip with no audio stream is refused by the command and shown via
  the lane's existing `invokeOrWarn` warning. Not re-proven here (pre-existing command behaviour, covered by
  `VideoTrackTest`): cancelled/failed background extraction, output-path refusals.
- **GUI test drives the visible control and the same command ran.** The GUI test sends a real
  `QContextMenuEvent` to the lane, picks the item from the popup menu widget, and `trigger()`s that `QAction`;
  it asserts the action's `controlCommand` property is `video.extract_audio` and then observes the command's own
  effects (task of kind `video_audio`, new track, one undo step). It never calls the handler or the registry to
  start the extraction.
- **Portability (Qt 5.15/MSVC/macOS <10.15).** Only long-standing APIs are used (`QMenu::addAction`,
  `QAction::setProperty`, `VideoDecoder::available()` — all present since Qt 5); no identifier named `small`,
  `near`, `far`, `interface`, `min` or `max`; no `std::filesystem`, no POSIX-only call; the new test code follows
  the existing `VideoClipsGuiTest` include/guard patterns, and both no-FFmpeg shadow-compile gates pass against
  the new `#else` branch (`test-4-gates.log`). This box builds Qt 6 only, so the MSVC/Qt5 compile itself is
  by-reading, as on every neighbouring lane.
