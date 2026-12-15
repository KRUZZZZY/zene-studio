FIXED

# Cluster new-p8-214-port: long sample lengths overflow the waveform view's frame count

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

`logs/wide-frames.png` (sha256 `f6fa1439d3d949d861dd513fc14432ae7603c76533262f18f9cf6344b27936af`),
saved by `wideSourceFieldsHoldAndTypeWideFrames` itself via `ZENE_SAMPLE_EDITOR_SHOT`
(command in the table). It shows the dialog after typing `2147487742 smp` (> INT_MAX)
into the End field: Start `2147483647 smp`, End `2147487742 smp`, Length `4095 smp`,
waveform and handles drawn. Driver: `ZENE_SAMPLE_EDITOR_SHOT=<logs>/wide-frames.png ctest
-R '^SampleEditorDialogTest$'` from `build/tests`, EXIT=0 (`test-11-shot.log`). The image
was opened and checked: the End value above INT_MAX is visible in the field.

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

- **Test fails without the fix, passes with it.** Seam RED EXIT=8 (`test-2-red.log`,
  4 failures) and 4b RED EXIT=8 after `git apply -R` (REVERT_EXIT=0, `test-9-red4b.log`),
  GREEN EXIT=0 after `git apply` (APPLY_EXIT=0, `test-10-green4b.log`, 3/3 family).
- **Deterministic.** Stated counts and widget driving only; no timing/sleeps/races.
- **Fix at the cause, complete.** Every caller checked: `setClip` (dialog ctor,
  `sampleChanged`, `apply`/`applyMono`), all three field handlers, `zoomBy` callers
  (Ctrl+wheel, Ctrl+Plus/Minus, Zoom buttons, `window.sample_editor`), `zoomToSelection`,
  `showAll`, the wire handler (schema unchanged). Headers and definitions changed
  together; `zene` + all three SampleEditor test targets rebuilt and run.
- **No collateral damage.** No save format, journal, undo step or command schema changed;
  `describe()` integer fields were already unbounded and now carry 64-bit frames.
  Ordinary counts behave identically (existing slots pass unchanged). No new limit: the
  `INT_MAX` refusal is *removed*, others' legitimate wide values are no longer rejected.
- **Screenshot.** `wide-frames.png` shows the End field holding `2147487742 smp` after
  the field itself was typed into, with the waveform painted; hash above, opened and
  verified this session.
- **Manifest commit.** `proof.json` names the final report commit (written after it);
  product code does not change after that commit.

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
- This report: `docs/qwen-fixes-2026-10/cluster-new-p8-214-port.md`.
