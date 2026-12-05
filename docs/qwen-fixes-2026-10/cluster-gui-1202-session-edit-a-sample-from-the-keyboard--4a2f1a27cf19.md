FIXED

# gui-1202: Undo restores the sample but leaves the open Sample Editor waveform stale

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-edit-a-sample-from-the-keyboard--4a2f1a27cf19.r1/logs` (below, `$L`).

## Verdict: REAL

Two causes, both seen this session:

1. `src/gui/SampleEditorDialog.cpp` (constructor, was only `m_view->setClip(clip)` at :128) never listened to the clip.
   `SampleSelectionView::setClip` (`src/gui/SampleSelectionView.cpp:59-77`) rebuilds its thumbnail snapshot (`:74`) only when called, and the dialog called it only after its own `apply()` (`SampleEditorDialog.cpp:359`) / `applyMono()`.
   Any other change to the clip (Ctrl+Z, `sample.edit_range` over the socket) left the snapshot stale.
2. `SampleClip::loadSettings` (`src/core/SampleClip.cpp`, the `data` branch, ~:1136), which an undo (journal restore) runs, replaced `m_sample` without announcing it:
   only the `src` branch announces (through `setSampleFile`, `:519`). After an edit the clip holds an in-memory buffer, so the checkpoint restore goes through the `data` branch and `sampleChanged` never fired.
   First attempt (dialog connect only) left the delete test failing (`test-green-1.log`: frames 40100, wanted 44100), which is how cause 2 was found.

## Fix

- `src/core/SampleClip.cpp`: `loadSettings` emits `sampleChanged()` once, at the end (clip finished: length, window, playback settings), when its embedded-`data` branch replaced the source. Nothing else in `loadSettings` changes.
- `src/gui/SampleEditorDialog.cpp`: the constructor connects `SampleClip::sampleChanged` to `m_view->setClip(m_clip)`. Same clip and same length keeps the selection and zoom (`SampleSelectionView.cpp:66`), so a fade/gain keeps the range; a length change resets it as `setClip` already did for `apply()`.
- Siblings checked: `applyMono()` / `apply()` call `setClip` themselves (now a second, idempotent refresh); `SampleClipView` already listens to `sampleChanged` (`src/gui/clips/SampleClipView.cpp:87`) and benefits too; `refreshTransients` is already connected to `sampleChanged` (`SampleClip.cpp:93`).
- Nothing on the audio thread changes, no control command added, one undo step unchanged.

## Regression tests (`tests/src/gui/SampleEditorDialogTest.cpp`)

- `undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength`: Delete button, `Engine::projectJournal()->undo()`, the view's `frames()` must be the restored length.
- `undoOfAFadeRedrawsTheOpenWaveform`: same-length case from the finding (Fade In, undo): the view's pixels after the undo differ from the faded ones and equal an explicit redraw of the restored clip.
Both use only code that exists on the base (journal undo, buttons, `grab()`); no timing.

## Commands and exit codes

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene SampleEditorDialogTest -j4 > $L/build-red-1.log` | 0 |
| RED test (first version of the tests, no fix) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > $L/test-red-1.log` (from build/tests) | 8 (both new tests FAIL: frames 40100 vs 44100; image compare) |
| 4b: reverse the product diff | `git diff -- src/core/SampleClip.cpp src/gui/SampleEditorDialog.cpp > $L/fix.patch; git apply -R $L/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene SampleEditorDialogTest -j4 > $L/build-red-proof.log` | 0 |
| 4b test, fix reversed | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > $L/test-red-proof.log` | **8**: `undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength` (Loc :233) and `undoOfAFadeRedrawsTheOpenWaveform` (`afterUndo != faded` FALSE, Loc :248); Totals 29 passed, 2 failed |
| 4b re-apply | `git apply $L/fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest ClipSerialisationTest ClipEditsTest SampleClipWarpTest -j4 > $L/build-green-5.log` | 0 |
| GREEN tests | `ctest -R '^(SampleEditorDialogTest\|ClipSerialisationTest\|ClipEditsTest\|SampleClipWarpTest)$' --output-on-failure > $L/test-green-5.log` | 0 (4/4 passed) |
| GUI driver | `cd tests && python3 control-sample-editor-undo.py ../build/zene $L/shots > $L/gui-driver-1.log` | 0 (7 checks ok) |
| Gates | `python3 .../feature_check.py <worktree> > $L/feature-check-1.log` | 0 (RESULT: PASS, all 8 rows) |

The first RED run used the first version of the fade test (pixel compare against a pre-fade image); that comparison also failed after the fix, because it compared against a different image, so the test was rewritten to compare against an explicit redraw (`test-green-3.log` failure, `test-green-4.log` pass). The proof above (4b) is for the final tests.

## GUI harness (round 2: visible, non-silent waveform)

Round 1's capture was a flat waveform from silent bounced audio and showed nothing. `tests/control-sample-editor-undo.py` now:
starts the real binary headless, makes a clip with `sample.generate` (kind tone, embedded audio, full-height waveform), opens it with `window.sample_editor` over the whole range, takes `window.screenshot` (`window: "active"`, the open editor) as `1-original.png`, runs `sample.edit_range` `fade_in` over the whole range (the Fade In button's command) and captures `2-faded.png`, runs `control.undo` and captures `3-restored.png`. It asserts the faded PNG differs from the original and the restored PNG is byte-identical to the original.
I viewed the captures: original and restored are a full-height solid waveform, faded is a triangle growing from zero; selection handles and fields (0 to 75600 smp) are visible in all three.

| Run | Command (from `tests/`) | EXIT |
|---|---|---|
| Fixed build | `python3 control-sample-editor-undo.py ../build/zene $L/shots-green > $L/gui-driver-green.log` | 0 (7 checks ok; sha256 original = restored = 58b2885a..., faded = b9ce4b07...) |
| Product diff reversed (`git apply -R $L/fix.patch`, `cmake --build build --target zene`, EXIT 0) | `python3 control-sample-editor-undo.py ../build/zene $L/shots-red > $L/gui-driver-red.log` | **1**: faded == original == restored (all 58b2885a...): the open editor never redrew, not even for the fade |
| Fix re-applied (`git apply $L/fix.patch`), rebuilt `zene SampleEditorDialogTest` (EXIT 0) | `ctest -R '^SampleEditorDialogTest$'` in build/tests | 0 |
| Fix re-applied | driver again, `$L/gui-driver-green-2.log` | 0 |

`$L` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-edit-a-sample-from-the-keyboard--4a2f1a27cf19.r2/logs`. The driver cannot press Ctrl+Z or click the button (no socket command); the unit tests click the real buttons and call the journal's undo. Keyboard cursor/selection/zoom keys from the finding were not changed or re-tested.

## Self-check

- Verdict has evidence: yes (red proof above, `test-red-proof.log`).
- Test fails without the fix, passes with it: yes (EXIT 8 then 0, above).
- Deterministic: the tests call `Engine::projectJournal()->undo()` synchronously and read `frames()` / `grab()` right after; no sleeps, timers or waits (signals are direct connections).
- Cause and siblings: both causes fixed (see Fix); callers `apply`, `applyMono`, `SampleClipView` and `refreshTransients` checked.
- Collateral: `loadSettings` now also announces `sampleChanged` for embedded-data clips on project load/paste; `SampleClip` family tests ClipSerialisationTest, ClipEditsTest, SampleClipWarpTest pass. The wider `ctest -R 'Sample|Clip'` run was mostly "Not Run" (targets not built here) so it is not evidence; unverified for the unbuilt tests.
- No new control command, no audio-thread change, no new skip.

## Other findings

- `SampleClip::loadSettings` assigns `m_sample` in the `data` branch without the audio engine's changes guard that `setSampleBuffer`/`replaceSample` take (`SampleClip.cpp`, `m_sample = Sample(std::move(buffer))`). Not touched.
- `NoFfmpegVideoClipsCompileCheck` failed in the family run: `VideoClipsTest.moc: No such file or directory` (stale build tree; unrelated).

Delegation (round 1): Haiku ran the RED build/test, the first GREEN build/test and the two later dialog-test builds (reporting exit codes and FAIL lines, which I cross-checked against the logs); its fifth start was refused as spent, so I ran the 4b revert/rebuild and the family run myself.

Delegation (round 2): none. The work was one driver rewrite and a revert/rebuild/run loop on a single build tree, smaller than a request, so I ran it myself.
