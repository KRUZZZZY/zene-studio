FIXED

# Cluster new-p8-214-port: long sample lengths overflow the waveform view's frame count

## Round 6: close-zoom window path kept off the float ratios

Round 5's windowed paint existed on this branch, but its `visualize()` still read the
float `sampleStart`/`sampleEnd` for the early `sampleRange` check, target thumbnail width
and column bounds; at a small widget width or a source far beyond 2.1e9 frames those floats
round to an equal pair and the early return disables the very windowed path that now holds
the wide offset. `include/SampleThumbnail.h:75-84` now has plain additive `qint64
frameOffset = 0` and `frameSpan = 0` fields (`frameSpan > 0` engages the windowed path), and
`src/gui/SampleSelectionView.cpp:197-212` sets only those wide fields on the window (no float
ratio). `src/gui/SampleThumbnail.cpp:150-263` computes the windowed path's target thumbnail
width, column bounds and `qint64` flat-buffer index from `frameSpan`/`frameOffset` alone,
skipping the float `sampleRange` check; the non-windowed call at
`src/gui/SampleSelectionView.cpp:214-218` still uses the whole-source rectangle whenever it
fits, and every other caller of `VisualizeParameters` keeps the default 0 fields.

RED/GREEN re-proven in this session (r6 logs): reversing the product patch
(`fix.patch`, 3 product files vs `4a39f38b15`) and rebuilding makes
`wideSourceCloseZoomAtEndPaintsItsWaveform` fail with
`'waveformInkColumns(atEnd) > 10' returned FALSE` (EXIT=8, `test-7-red.log`);
restoring it rebuilds cleanly and the three-target `^SampleEditor` family passes
(EXIT=0, `test-9-green.log`). The screenshots `close-zoom-end.png` and
`close-zoom-start.png` were regenerated and opened this session: the end close zoom
shows the loud sine across the selection band, the start close zoom shows only the flat
silence line; hashes match round 5's (`c50a3666…`, `025df644…`).

### Round-6 commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-214-port.r6/logs`.
Builds ran in the worktree, tests from `build/tests`; nothing was piped.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4 > <logs>/build-1-baseline.log 2>&1` | 0 | build-1-baseline.log |
| Baseline family | `ctest -R '^SampleEditor' --output-on-failure > <logs>/test-1-baseline.log 2>&1` | 0 | test-1-baseline.log, 3/3 passed |
| Round-6 patch save+reverse | `git diff 4a39f38b15 -- include/SampleThumbnail.h src/gui/SampleThumbnail.cpp src/gui/SampleSelectionView.cpp > <logs>/fix.patch; echo DIFF_EXIT=$?` then `git apply -R <logs>/fix.patch; echo REVERT_EXIT=$?` | 0 / 0 | fix.patch (sha256 `342bdceb…`) |
| 4b RED build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4 > <logs>/build-6-red.log 2>&1` | 0 | build-6-red.log |
| 4b RED test | `ctest -R '^SampleEditor' --output-on-failure > <logs>/test-7-red.log 2>&1` | 8 | test-7-red.log: `waveformInkColumns(atEnd) > 10` FALSE |
| 4b restore | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | 0 | working tree restored |
| 4b GREEN build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4 > <logs>/build-8-green.log 2>&1` | 0 | build-8-green.log |
| 4b GREEN test | `ctest -R '^SampleEditor' --output-on-failure > <logs>/test-9-green.log 2>&1` | 0 | test-9-green.log, 3/3 passed |
| Screenshots | `ZENE_CLOSE_ZOOM_END_SHOT=<logs>/close-zoom-end.png ZENE_CLOSE_ZOOM_START_SHOT=<logs>/close-zoom-start.png ./SampleEditorDialogTest wideSourceCloseZoomAtEndPaintsItsWaveform > <logs>/test-10-shot.log 2>&1` | 0 | test-10-shot.log, images opened |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-2.log 2>&1` | 0 | gates-2.log: all PASS |

## Round 5: close zoom at a wide source's end painted nothing

The round-4 review found the ported fix incomplete: at close zoom near the end of a
>INT_MAX-frame source, `SampleSelectionView::paintEvent` built the whole-source pixel
rectangle by clamping origin and width independently to ±1e9 (`pixelOf`), placing the
visible window entirely off screen; `SampleThumbnail::visualize` intersected it away and
returned, so the waveform disappeared. Round 5 (`755f0f4977`) fixes that at the cause,
following the checkpoint design: when the whole-source rectangle would exceed
±`kOffCanvas`, `paintEvent` passes the visible window (`rect()` at
`viewFrom..viewFrom+viewFrames()`) with the window's left edge and span as wide offsets
into the buffer (`VisualizeParameters::frameOffset`/`frameSpan`, `qint64`, additive,
default disengaged so every other caller is unchanged), and `visualize()` indexes the
flat thumbnail buffer with those offsets in `qint64` arithmetic (scaled by
`DEFAULT_CHANNELS`, since thumbnails are built over interleaved floats). The float
`sampleStart`/`sampleEnd` are *not* used for the offset (they collapse at 2.1e9 scale),
`kOffCanvas` is not raised, and the kept whole-rectangle call serves every window that
fits. Regression: `wideSourceCloseZoomAtEndPaintsItsWaveform` drives the close zoom
itself (zoom-to-selection over the last width frames of an `INT_MAX+4096` source over a
position-marked buffer - loud second half, silent first) and asserts waveform ink at the
end but not at the start; RED/GREEN proven in the table below (logs are round-5's).

## Verdict and provenance

**FIXED by port.** Luna's finding (historical line: `SampleSelectionView.cpp:53` stored
`static_cast<int>(clip->sample().sampleSize())`) is **REAL on this branch**: the sample
editor's waveform refused every source longer than `INT_MAX` frames (`m_frames = 0`,
"too long to select") instead of showing it whole. A complete 64-bit fix already exists
on the old lane branch `bugs/qwen-new-p8-214` (`99562f074c` "carry sample frame counts
above INT_MAX in the waveform view and range fields", its parent being the
`new-p10-355` refusal `4788cbc634`, an ancestor of this HEAD, while `99562f074c` itself is
**not** an ancestor of this HEAD). This job ports that fix onto `050/m0-train-79`,
preserving the intervening HEAD work (the `new-p14-280` zoom helpers, the `new-p10-351`
length-endpoint clamp, the `gui-1202` Ctrl+Z `event()` override in `SampleRangeFields`,
and `SampleEditorUndoKeyTest`).

Two commits on this branch do it, mirroring new-p14-280's own two-step method:

- `19628b09fc` (seam): counts frames as `qint64` (`FrameCount`) behind the old refusal,
  so the wide-source tests compile and fail for the refusal reason alone.
- `4a39f38b15` (fix): removes the refusal; wide sources are shown, selected and painted
  whole. The port's `zoomedSpan` clamp gains its third argument here only in the sense
  below (see "Port adaptations").

## Evidence the bug was real (this branch, before the port)

- `include/SampleEditorDialog.h:66-70` (pre-port): `representableFrameCount()` returned
  `nullopt` above `INT_MAX`.
- `src/gui/SampleSelectionView.cpp:60-78` (pre-port): `setClip` stored
  `frameCount.value_or(0)`, set `m_unsupportedFrameCount`, and built no thumbnail; the
  readout said "This sample is too long to select" and `src/gui/SampleEditorDialog.cpp`
  reported "This sample is too long for the sample editor…". A >INT_MAX-frame source
  (12.4 h at 48 kHz) was unusable in the editor.
- `include/Sample.h:126` `sampleSize()` returns `size_t`, so such counts exist.

## The fix (file:line at the fix commit `4a39f38b15`)

- `include/SampleEditorDialog.h:62` `using FrameCount = qint64;` - the editor's frame type.
  `:107` `setClip(SampleClip*, FrameCount = -1)`; `from()/to()/frames()/viewFrom()/
  viewFrames()/setRange()` and the members are `FrameCount`. The refusal API
  (`representableFrameCount`, `m_unsupportedFrameCount`, `hasUnsupportedFrameCount`,
  `setSourceFrames`) is gone.
- `src/gui/SampleSelectionView.cpp:81-100` - `setClip` takes the source length (negative:
  the clip's `sampleSize()`, exact for every buffer that can exist); `:51` `pixelOf` and
  `:57` `framesOf` keep pixel/double conversions off `int` overflow; `:153` `zoomBy` and
  `:161` `zoomToSelection` compute in `FrameCount`; `paintEvent`/`readout`/keys/wheel all
  widened the same way.
- `include/SampleRangeFields.h:28,93-95` - `SampleFrameField` now derives from
  `QDoubleSpinBox` (a `QSpinBox` value cannot pass `INT_MAX`) with `frame()/setFrame()/
  setFrameRange()` as the 64-bit face; `src/gui/SampleRangeFields.cpp:286,297,324` -
  constructor, the preserved gui-1202 `event()` override (now returning
  `QDoubleSpinBox::event`), and the conversions.
- `src/gui/SampleEditorDialog.cpp:68` `endOfLength` (retyped, saturating add), `:192`
  the three field handlers on `qOverload<double>`, `:297` `syncFields` via
  `setFrameRange/setFrame`, `describe()` reporting 64-bit frames. The two "too long"
  strings are gone.
- `src/gui/ControlCommandsSampleEditor.cpp:77` - `window.sample_editor` keeps absent
  `from`/`to` unnarrowed (`toVariant().toLongLong()`); its wire schema stays
  `0..2147483647` (`:100`), so the ControlCommandsSnapshot canary does not move. No control
  command was added.

## Port adaptations (where HEAD had moved past the old fix's base)

1. **Zoom helpers kept, retyped.** HEAD's `sampleeditor::detail::zoomedSpan/
   selectionPad/selectionViewSpan` (new-p14-280) survive with `FrameCount` parameters;
   `zoomedSpan` takes the source length as its clamp `limit` (HEAD clamped to `INT_MAX`,
   which is wrong for a wide source). The seam commit passes
   `min(m_frames, INT_MAX)` there, identical for every admitted source; the fix passes
   `m_frames`.
2. **Length endpoint kept.** HEAD's `endOfLength` (new-p10-351) survives retyped to
   `FrameCount` with the saturating form, instead of the old fix's inline lambda.
3. **`event()` override kept.** The gui-1202 Ctrl+Z passthrough is re-based onto
   `QDoubleSpinBox`; `SampleEditorUndoKeyTest`'s field finder follows the base-class
   change (`findChildren<QDoubleSpinBox*>`), same adaptation the port test needed.
4. **Fixture seam replaced.** HEAD's `setSourceFrames(int)` (new-p14-280) is replaced by
   the port's `setClip(clip, frames)`; the two HEAD GUI slots that used it now pass the
   real clip with a stated length (an empty thumbnail crashes `visualize`, which the old
   `setSourceFrames` avoided by keeping `setClip`'s thumbnail).

## Regression tests

`tests/src/gui/SampleEditorDialogTest.cpp` (already registered; new reason line appended
to `tests/upstream-modifications.txt` this job):

- `wideSourceFramesSurviveTheView` (`:583`) - `INT_MAX + 4096` frames survive the view,
  the selection and `describe()`; a range past the end clamps at the wide source.
- `intMaxFramesStillWork` - the `INT_MAX` boundary still works; the End field holds it.
- `wideSourceFieldsHoldAndTypeWideFrames` (`:612`) - fields hold/type frames above
  `INT_MAX` through the widgets themselves; screenshot below.
- `wideSourceWaveformPaintsItsSelection` - the painted selection band differs.
- `wideSourceZoomStaysInsideTheSource` (`:644`) - zoom-to-selection, show-all and
  Ctrl+A on the wide source.
- HEAD's `zoomSpansOfTheLargestSourceStayInsideIt` (`:730`), `zoomingOutPastTheSource…`,
  `zoomToSelectionPadsInAWiderType`, the three largest-source GUI slots and
  `aLengthThatWouldOverflowTheEndClampsToTheSource` kept, retyped.

## Screenshot (GUI proof)

Round 4: `logs/wide-frames.png` (sha256 `f6fa1439d3d949d861dd513fc14432ae7603c76533262f18f9cf6344b27936af`),
saved by `wideSourceFieldsHoldAndTypeWideFrames` itself via `ZENE_SAMPLE_EDITOR_SHOT`
(command in the round-4 table in git history). It shows the dialog after typing
`2147487742 smp` (> INT_MAX) into the End field.

Round 5 close zoom (both opened and verified this session):
`close-zoom-end-final.png` (sha256 `c50a3666298b5e23706b70eb65dfcb3a45b32a9b32cc5802e9b808c9bcb253c2`)
shows the loud sine painted at close zoom over the wide source's last frames
(Start `811:35.848`, End `811:35.867`); `close-zoom-start16.png` (sha256
`025df644a25896e2f17be52b6e0126cc712512561b79d34705e097f8bb542a19`) shows the same close
zoom at the start over silence - flat centre line, handles only. Before the round-5 fix
the end-zoom grab was the flat tint with no waveform (`close-zoom-end.png` in the round-5
logs, the reviewer's symptom reproduced). Driver: the test slot itself via
`ZENE_CLOSE_ZOOM_END_SHOT`/`ZENE_CLOSE_ZOOM_START_SHOT` + `grab().save()`, EXIT=0
(`test-48-shot16.log`, `test-52-shotfinal.log`).

## Round-5 commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-214-port.r5/logs`.
Builds ran in the worktree, tests from `build/tests`; nothing producing a reported exit
code was piped. (Several intermediate RED iterations - wrong-cwd builds, a float-ratio
collapse, a 2x unit error, handle-ink discrimination - are in `build-7`..`build-32` /
`test-7`..`test-48`; the decisive runs are:)

| Step | Command | EXIT | Log |
|---|---|---:|---|
| RED (new slot, pre-fix) | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-1-red.log 2>&1; echo EXIT=$?` then `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-5-red5.log 2>&1; echo EXIT=$?` | 0 / 8 | test-5-red5.log: `wideSourceCloseZoomAtEndPaintsItsWaveform` fails, 42 passed |
| GREEN (fix) | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-32-counter2.log 2>&1; echo EXIT=$?` then `ctest -R 'SampleEditor' --output-on-failure > <logs>/test-47-counter2.log 2>&1; echo EXIT=$?` | 0 / 0 | test-47-counter2.log, 3/3 passed |
| 4b save+reverse | `git diff d4b74a5a13 755f0f4977 -- include/SampleThumbnail.h src/gui/SampleThumbnail.cpp src/gui/SampleSelectionView.cpp > <logs>/fix.patch; echo DIFF_EXIT=$?` then `git apply -R <logs>/fix.patch; echo REVERT_EXIT=$?` | 0 / 0 | 154-line patch |
| 4b RED build | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-34-red4b.log 2>&1; echo EXIT=$?` | 0 | build-34-red4b.log |
| 4b RED test | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-50-red4b.log 2>&1; echo EXIT=$?` | 8 | test-50-red4b.log: `waveformInkColumns(atEnd) > 10` FALSE |
| 4b restore | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | 0 | worktree clean afterwards |
| 4b GREEN build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4 > <logs>/build-35-green4b.log 2>&1; echo EXIT=$?` | 0 | build-35-green4b.log |
| 4b GREEN test | `ctest -R 'SampleEditor' --output-on-failure > <logs>/test-51-green4b.log 2>&1; echo EXIT=$?` | 0 | test-51-green4b.log, 3/3 passed |
| Screenshots | `ZENE_CLOSE_ZOOM_END_SHOT=<logs>/close-zoom-end-final.png ./SampleEditorDialogTest wideSourceCloseZoomAtEndPaintsItsWaveform > <logs>/test-52-shotfinal.log 2>&1; echo EXIT=$?` | 0 | test-52-shotfinal.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1.log 2>&1; echo EXIT=$?` | 0 | gates-1.log: all PASS |

Round-4 commands remain in git history (`d4b74a5a13`); its logs are under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-214-port.r4/logs`.

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-214-port.r4/logs`.
Builds ran in the worktree, tests from `build/tests`; nothing was piped.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-0-baseline.log 2>&1; echo EXIT=$?` | 0 | build-0-baseline.log |
| Baseline test | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-0-baseline.log 2>&1; echo EXIT=$?` | 0 | test-0-baseline.log |
| Seam build | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-2-seam-fix.log 2>&1; echo EXIT=$?` | 0 | build-2-seam-fix.log |
| Seam RED | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-2-red.log 2>&1; echo EXIT=$?` | 8 | test-2-red.log (4 wide slots fail; `frames(): 0 vs 2147487743`) |
| Seam commit | `git add <6 product + 1 test>; git commit` | 0 | commit-seam.log (`387233d1d2`, later amended to `19628b09fc`) |
| Fix build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest -j4 > <logs>/build-3-green.log 2>&1; echo EXIT=$?` | 0 | build-3-green.log |
| Fix test | `ctest -R 'SampleEditor' --output-on-failure > <logs>/test-5-green.log 2>&1; echo EXIT=$?` (after building SampleEditorUndoKeyTest) | 0 | test-5-green.log, 3/3 passed |
| 4b save+reverse | `git diff HEAD~1 HEAD -- include/SampleEditorDialog.h src/gui/SampleSelectionView.cpp src/gui/SampleEditorDialog.cpp > <logs>/fix.patch; echo DIFF_EXIT=$?` then `git apply -R <logs>/fix.patch; echo REVERT_EXIT=$?` | 0 / 0 | 125-line patch |
| 4b RED build | `cmake --build build --target zene SampleEditorDialogTest -j4 > <logs>/build-11-red4b.log 2>&1; echo EXIT=$?` | 0 | build-11-red4b.log |
| 4b RED test | `ctest -R SampleEditorDialogTest --output-on-failure > <logs>/test-9-red4b.log 2>&1; echo EXIT=$?` | 8 | test-9-red4b.log (same 4 failures) |
| 4b restore | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | 0 | worktree clean afterwards |
| 4b GREEN build | `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4 > <logs>/build-12-green4b.log 2>&1; echo EXIT=$?` | 0 | build-12-green4b.log |
| 4b GREEN test | `ctest -R 'SampleEditor' --output-on-failure > <logs>/test-10-green4b.log 2>&1; echo EXIT=$?` | 0 | test-10-green4b.log, 3/3 passed |
| Screenshot | `ZENE_SAMPLE_EDITOR_SHOT=<logs>/wide-frames.png ctest -R '^SampleEditorDialogTest$' --output-on-failure > <logs>/test-11-shot.log 2>&1; echo EXIT=$?` | 0 | test-11-shot.log |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1.log 2>&1; echo EXIT=$?` | 0 | gates-1.log: all PASS, "no new item in your files" for complexity/file-length |

Notes on intermediate attempts (all in the logs): `test-1-red.log` (EXIT=8, SEGFAULT)
caught two seam mistakes - a `zoomedSpan` clamp that broke ordinary zoom-out, and a
fixture passing a null clip (empty thumbnail crashes `visualize`); both were fixed in the
seam before the clean RED above. `build-6-red4b.log` (EXIT=2) was an earlier 4b attempt
whose patch removed the 3-arg helper the test calls; the seam/fix split was restructured
(3-arg helper into the seam) so the proof above compiles. `test-3-green.log` /
`test-7-green.log` failures were the unbuilt `SampleEditorUndoKeyTest` binary and its
`QSpinBox` field finder, respectively - test-only adaptations, fixed and green in
`test-5-green.log`/`test-8-green.log`/`test-10-green4b.log`.

## Test matrix

| Path | Case | Covering test |
|---|---|---|
| normal | ordinary 1 s source: fields, zoom, handles, edits, undo | existing 30+ slots (`typedValuesSetTheRange`, `theWaveformZoomsAndItsEdgesDrag`, UndoKey) still pass |
| failure | source > INT_MAX frames refused before the fix | seam/4b RED: `frames(): 0` vs `2147487743` |
| exhaustion | `INT_MAX` exactly; `INT_MAX + 4096`; range past the end; zoom out past the source; whole-source selection pad | `intMaxFramesStillWork`, `wideSource*`, `zoomSpansOfTheLargestSourceStayInsideIt` |
| reconfiguration | same clip/new length keeps selection (`setClip`); new stated length resets | existing `setClip` behaviour, unchanged; dialog construction/sampleChanged/apply paths re-evaluate |
| audio thread | GUI thread only; no process/render path touched; no new allocation/lock/log on audio thread | diff touches `src/gui/` + two headers only |
| platform | `qint64`, `QDoubleSpinBox` (Qt 5 and 6), `std::llround`; no Qt-6-only API | builds here (Qt 6.12); same code builds Qt 5.15/MSVC |

Determinism: no wall clock, sleeps or threads in the new slots - a stated frame count
(`setClip(clip, kWideFrames)`), widget typing, key clicks and pixel reads.

Local TSan does not run on this box; the change is GUI-thread arithmetic with no new
shared state, so there is no race to reason about beyond the pre-existing thumbnail
snapshot (unchanged).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Round 6 (this session): `git diff 4a39f38b15 -- include/SampleThumbnail.h
  src/gui/SampleThumbnail.cpp src/gui/SampleSelectionView.cpp > <logs>/fix.patch`
  DIFF_EXIT=0, `git apply -R <logs>/fix.patch` REVERT_EXIT=0, `cmake --build build
  --target zene SampleEditorDialogTest SampleEditorDocsTest SampleEditorUndoKeyTest -j4`
  EXIT=0 (`build-6-red.log`), `ctest -R '^SampleEditor' --output-on-failure` EXIT=8
  (`test-7-red.log`: `wideSourceCloseZoomAtEndPaintsItsWaveform` fails,
  `waveformInkColumns(atEnd) > 10` FALSE, 42 other slots pass); `git apply <logs>/fix.patch`
  APPLY_EXIT=0, rebuild EXIT=0 (`build-8-green.log`), ctest EXIT=0 (`test-9-green.log`,
  3/3 tests passed). Round 4/5 evidence is in the tables above.
- **Deterministic.** No wall-clock timing, sleeps, or races: the test states
  `setClip(clip, kWideFrames)` (`INT_MAX + 4096` frames) over a fixed position-marked
  buffer (silent first half, loud sine second), drives `setRange`/`zoomToSelection` and
  `grab()` pixel reads only; no async, threads, or injected timestamps are needed.
- **Fix at the cause, complete.** Every caller and sibling checked: `setClip` (dialog ctor,
  `sampleChanged`, `apply`/`applyMono`), all three field handlers, `zoomBy` callers
  (Ctrl+wheel, Ctrl+Plus/Minus, Zoom buttons, `window.sample_editor`), `zoomToSelection`,
  `showAll`, the wire handler (schema unchanged). `VisualizeParameters`' new `qint64
  frameOffset`/`frameSpan` default to 0, so every other caller (TakeWaveform, SampleClipView,
  AutomationEditor, AudioFileProcessorWaveView, SlicerTWaveform) stays on the unchanged
  whole-rectangle path; the windowed path never reads float `sampleStart`/`sampleEnd`, and
  the full rect still uses the old call whenever it fits. Headers and definitions changed
  together; `zene` + all three SampleEditor test targets rebuilt and run.
- **No collateral damage.** No save format, journal, undo step or command schema changed;
  `describe()` integer fields were already unbounded and now carry 64-bit frames.
  Ordinary counts behave identically (existing slots pass unchanged). No new limit: the
  `INT_MAX` refusal is *removed*, others' legitimate wide values are no longer rejected;
  ordinary widgets keep the classic `visualize` path bit for bit. Audio thread untouched
  (diff is `src/gui/` + `include/SampleThumbnail.h` only). Old projects load/render
  unchanged; no data format was touched.
- **Screenshot.** Round 4 `wide-frames.png` shows the End field holding `2147487742 smp`.
  Round 5 `close-zoom-end-final.png` shows the loud sine at close zoom over the wide
  source's end and `close-zoom-start16.png` shows silence at the same zoom at its start;
  both opened and verified this session, hashes above.
- **Manifest commit.** `proof.json` names the final report/product commit; product code
  does not change after that commit. Its `red_command` records the actual `git diff
  4a39f38b15 -- <three product files>` patch reversal and build/test commands from r6
  (not a `HEAD~1..HEAD` range over a report-only commit).

## Other findings

- Not fixed here (separate findings, same shape): `AudioFileProcessorWaveView` stores
  frame counts in `int` (`m_from/m_to`, `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:57,81`),
  `AutomationEditor`'s ghost waveform narrows `sampleSize()` to `int`
  (`src/gui/editors/AutomationEditor.cpp:1229`), and `ShellCommandMenus` narrows it for
  the mono action (`src/gui/shell/ShellCommandMenus.cpp:214`). Each needs its own unit.
- `Sample` itself stores start/end/loop frames as `int` (`include/Sample.h:164-167`), so
  a >INT_MAX-frame buffer's markers are already clamped by its own storage; the editor
  now displays such a source whole, but playback markers remain int-ranged. Out of scope.

## Files in this branch's commits

- Seam `19628b09fc`: `include/SampleEditorDialog.h`, `include/SampleRangeFields.h`,
  `src/gui/SampleSelectionView.cpp`, `src/gui/SampleEditorDialog.cpp`,
  `src/gui/SampleRangeFields.cpp`, `src/gui/ControlCommandsSampleEditor.cpp`,
  `tests/src/gui/SampleEditorDialogTest.cpp` (all already in `tests/fork-sources.txt`).
- Fix `4a39f38b15`: `include/SampleEditorDialog.h`, `src/gui/SampleSelectionView.cpp`,
  `src/gui/SampleEditorDialog.cpp`, `tests/src/gui/SampleEditorUndoKeyTest.cpp`.
- Registration: two reason lines appended to `tests/upstream-modifications.txt`
  (test files only; all six product files were already fork-registered).
- Round 6: `include/SampleThumbnail.h`, `src/gui/SampleThumbnail.cpp`,
  `src/gui/SampleSelectionView.cpp` (plain qint64 frameOffset/frameSpan default 0; windowed
  path never reads float sampleStart/sampleEnd), `tests/upstream-modifications.txt` reason
  lines, and this report.
- This report: `docs/qwen-fixes-2026-10/cluster-new-p8-214-port.md`.
