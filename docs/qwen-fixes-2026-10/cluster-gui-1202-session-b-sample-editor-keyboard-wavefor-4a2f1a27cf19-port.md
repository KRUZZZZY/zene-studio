ALREADY-FIXED

# Cluster gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port - Sample Editor waveform stays stale after Ctrl+Z

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port.r2/logs` (below, `$L`).

## Decision: ALREADY-FIXED on this branch

The finding is the bug the sibling cluster `gui-1202-session-edit-a-sample-from-the-keyboard--4a2f1a27cf19`
fixed and this branch already carries that fix, unmodified:

- `src/gui/SampleEditorDialog.cpp:131-135` - the constructor connects the clip to the view, so a source change
  made anywhere (Ctrl+Z, `sample.edit_range` over the socket) redraws the open editor:
  `connect(clip, &SampleClip::sampleChanged, this, [this] { if (!m_clip.isNull()) { m_view->setClip(m_clip); } });`
  (`:133`). Before the fix the dialog refreshed only after its own `apply()` / `applyMono()`.
- `src/core/SampleClip.cpp:1142` marks the branch that replaces the source without `setSampleFile()`'s
  announcement: `const bool embedded = sampleFile().isEmpty() && _this.hasAttribute("data");`, and
  `src/core/SampleClip.cpp:1229-1230` announces it once at the end of `loadSettings`:
  `// Last, so a listener reads the finished clip (length, window and playback settings restored).`
  `if (embedded) { emit sampleChanged(); }`. An undo is a journal restore, and the clip holds an in-memory
  buffer after an edit, so that restore goes through the `data` branch.
- `src/gui/SampleSelectionView.cpp:59-77` is the consumer: `setClip` rebuilds the thumbnail snapshot
  (`:74`, `m_thumbnail = ... SampleThumbnail(clip->sample())`) and re-draws (`:75 update()`), while the same
  clip at the same length keeps its selection and zoom (`:66`), so a fade/gain keeps the range and a length
  change resets it - the two behaviours the two regression tests check.

Proof that the fix is in this history and in this tree, not just in the report of the sibling cluster:

- `git merge-base --is-ancestor a1177bd452 HEAD` -> EXIT=0. `a1177bd452` is "fix(gui-1202): redraw the open
  Sample Editor when the clip's audio changes, so undo shows the restored waveform".
- `git show a1177bd452 -- src/core/SampleClip.cpp src/gui/SampleEditorDialog.cpp > $L/fix.patch` (52 lines)
  then `git apply -R --check $L/fix.patch` -> EXIT=0: both product hunks reverse-apply exactly to the current
  tree, so nothing has moved, reverted or conflicted since.

The bug is nevertheless real on the pre-fix tree, and it is reproduced here by reversing exactly those hunks:
the regression tests fail (delete test: `m_dialog->view()->frames()` 40100, expected 44100; fade test:
`afterUndo != faded` returned FALSE) and the real binary leaves every capture of the open editor identical
(`$L/gui-driver-red.log`). Restored, both pass.

## Cause (for the record)

`SampleSelectionView` draws a `SampleThumbnail` snapshot taken when `setClip` runs
(`src/gui/SampleSelectionView.cpp:74`). Before the fix the dialog called `setClip` only after its own
buttons (`SampleEditorDialog.cpp` `apply()`, `applyMono()`), and `SampleClip::loadSettings`' `data` branch
replaced `m_sample` without announcing it, so Ctrl+Z left the snapshot - the drawn waveform and the frame
count - on the edited source.

## Test matrix and what I ran

| path | test | evidence |
|---|---|---|
| normal (length changes): Delete over a range, then journal undo | `SampleEditorDialogTest::undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength` | `$L/test-2.log`, `$L/test-4-green.log`, `$L/test-7-green.log` all EXIT=0; `$L/test-3-red.log` EXIT=2 with `Actual 40100 / Expected 44100` |
| same length (pixels change): Fade In, then journal undo; the view must equal an explicit redraw of the restored clip | `SampleEditorDialogTest::undoOfAFadeRedrawsTheOpenWaveform` | same logs; red run: `'afterUndo != faded' returned FALSE` |
| real user path (whole app, real Ctrl+Z command, real screenshots) | `tests/control-sample-editor-undo.py` against `build/zene` | `$L/gui-driver-green.log` EXIT=0 (7/7 checks), `$L/gui-driver-green-2.log` EXIT=0, `$L/gui-driver-red.log` EXIT=1 |
| undo of an edit made over the socket (not by the dialog's own button) | the driver's `sample.edit_range` + `control.undo` pair | included in the driver runs above |
| failure/refusal paths of the undo itself | not exercised by this finding: nothing in the fix adds a refusal, and `ProjectJournal::undo()` on an empty journal is untouched (`Engine::projectJournal()->undo()` in the tests does a real undo) | code read, not run - stated as unverified |
| exhaustion (sample too long for a frame count) | untouched by the fix: `SampleSelectionView::setClip` keeps `m_unsupportedFrameCount` (`SampleSelectionView.cpp:73`) and the dialog still reports it (`SampleEditorDialog.cpp:137-139`) | pre-existing `SampleEditorDialogTest` functions pass in `$L/test-1.log` |
| reconfiguration (file-backed source) | the `src` branch already announced through `setSampleFile` (`src/core/SampleClip.cpp:523`); the new emit is additive and the extra `setClip` is idempotent | code read; `ClipSerialisationTest`, `ClipEditsTest` pass (`$L/test-9-collateral.log`) |
| audio thread | no change: `loadSettings` runs on the GUI thread from a journal restore; the emit and `setClip` are not on the render path | code read; no diff in this branch, `$L/gates-1.log` PASS |
| supported platforms | plain `QObject::connect` and `QImage`/`QWidget::grab`; no Qt-6-only API, no POSIX path, no `windows.h` | code read of the three hunks |

## Commands and exit codes

`$L` is the log folder above.

| what | command | EXIT |
|---|---|---|
| fix is in this history | `git merge-base --is-ancestor a1177bd452 HEAD` | 0 |
| the fix's product hunks are in this tree byte-for-byte | `git show a1177bd452 -- src/core/SampleClip.cpp src/gui/SampleEditorDialog.cpp > $L/fix.patch` (52 lines) | 0 |
| ... checked in reverse | `git apply -R --check $L/fix.patch` | 0 |
| build the regression target | `cmake --build build --target SampleEditorDialogTest -j4 > $L/build-1.log 2>&1` | 0 |
| GREEN baseline (whole test, ctest) | `cd build/tests && ctest -R SampleEditorDialogTest --output-on-failure > $L/test-1.log 2>&1` | 0 (1/1 passed) |
| GREEN baseline (the two tests, direct) | `cd build/tests && ./SampleEditorDialogTest undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength undoOfAFadeRedrawsTheOpenWaveform > $L/test-2.log 2>&1` | 0 (Totals: 4 passed, 0 failed) |
| RED: revert the fix's product hunks | `git apply -R $L/fix.patch` | 0 |
| rebuild | `cmake --build build --target SampleEditorDialogTest -j4 > $L/build-2.log 2>&1` | 0 |
| RED: the two tests must fail | `cd build/tests && ./SampleEditorDialogTest undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength undoOfAFadeRedrawsTheOpenWaveform > $L/test-3-red.log 2>&1` | **2** (`Totals: 2 passed, 2 failed`) |
| restore the fix | `git apply $L/fix.patch` | 0 |
| rebuild test + app | `cmake --build build --target SampleEditorDialogTest zene -j4 > $L/build-3.log 2>&1` | 0 |
| GREEN again | `cd build/tests && ./SampleEditorDialogTest undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength undoOfAFadeRedrawsTheOpenWaveform > $L/test-4-green.log 2>&1` | 0 |
| family, first attempt | `cd build/tests && ctest -R SampleEditor --output-on-failure > $L/test-5-family.log 2>&1` | 8 - `SampleEditorDocsTest (Not Run)`: its binary was not built in this tree |
| build it | `cmake --build build --target SampleEditorDocsTest -j4 > $L/build-4.log 2>&1` | 0 |
| family, again | `cd build/tests && ctest -R SampleEditor --output-on-failure > $L/test-6-family.log 2>&1` | 0 (2/2 passed) |
| real app, fix present | `cd tests && python3 control-sample-editor-undo.py ../build/zene $L/shots-green > $L/gui-driver-green.log 2>&1` | 0 (7/7 checks) |
| RED: revert the fix, rebuild the app | `git apply -R $L/fix.patch` then `cmake --build build --target zene SampleEditorDialogTest -j4 > $L/build-5.log 2>&1` | 0 |
| RED: real app | `cd tests && python3 control-sample-editor-undo.py ../build/zene $L/shots-red > $L/gui-driver-red.log 2>&1` | **1** (all three captures identical: `original=faded=restored=58b2885a...`) |
| restore, rebuild | `git apply $L/fix.patch` then `cmake --build build --target zene SampleEditorDialogTest -j4 > $L/build-6.log 2>&1` | 0 |
| GREEN: the two tests, after the final restore | `cd build/tests && ./SampleEditorDialogTest undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength undoOfAFadeRedrawsTheOpenWaveform > $L/test-7-green.log 2>&1` | 0 |
| GREEN: real app, after the final restore | `cd tests && python3 control-sample-editor-undo.py ../build/zene $L/shots-green2 > $L/gui-driver-green-2.log 2>&1` | 0 (7/7 checks) |
| collateral tests | `cmake --build build --target ClipSerialisationTest ClipEditsTest -j4 > $L/build-7.log 2>&1` | 0 |
| collateral run, first attempt (my regex also matched the unbuilt `LinkedClipEditsTest`) | `cd build/tests && ctest -R "ClipSerialisationTest\|ClipEditsTest\|SampleEditor" --output-on-failure > $L/test-8-collateral.log 2>&1` | 8 (`LinkedClipEditsTest (Not Run)`), not a product failure - see `## Other findings` |
| collateral run, anchored | `cd build/tests && ctest -R "^(ClipSerialisationTest\|ClipEditsTest\|SampleEditorDialogTest\|SampleEditorDocsTest)$" --output-on-failure > $L/test-9-collateral.log 2>&1` | 0 (4/4 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` | 0 |

Gates table (`$L/gates-1.log`, base `8e48d6bd3`, 0 changed files at the time of the run; `$L/gates-2.log`
is the same run on the committed tree, 1 changed file - this report - and the same eight PASS rows, EXIT=0):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## The picture

`$L/shots-green2/2-faded.png` (sha256 `b9ce4b0725446c6782fafce40915e8fe6684361724b17bd1f91542c145c6a75e`)
shows the open Sample Editor with a linear fade ramp after the Fade operation;
`$L/shots-green2/3-restored.png` (sha256 `58b2885af7d7d71eedaf828319bfdd6c79d525fed2e8182587a451dc3590771c`)
shows the same editor after Ctrl+Z with the full-amplitude source back - the same bytes as
`$L/shots-green2/1-original.png`. In the RED run (`$L/shots-red/`, all three
`58b2885af7d7d71eedaf828319bfdd6c79d525fed2e8182587a451dc3590771c`) the editor never changes at all.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted `a1177bd452`'s product hunks (this branch's fix) with `git apply -R $L/fix.patch`, rebuilt, ran
  the two tests: `$L/test-3-red.log`, EXIT=2, `FAIL! ... undoOfADeleteRedrawsTheOpenEditorAtTheRestoredLength`
  (`Actual 40100`, `Expected 44100`) and `FAIL! ... undoOfAFadeRedrawsTheOpenWaveform`
  (`'afterUndo != faded' returned FALSE`). Restored, rebuilt, same command: `$L/test-4-green.log` and
  `$L/test-7-green.log`, both EXIT=0, `Totals: 4 passed, 0 failed`. The same pair through the real binary:
  `$L/gui-driver-red.log` EXIT=1 vs `$L/gui-driver-green-2.log` EXIT=0. No test was changed by this report.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both tests drive the real widgets
  (`QTest::mouseClick` on the "Delete" and "Fade In" buttons found by text) and then call
  `Engine::projectJournal()->undo()`, which restores synchronously on the same thread; the assertions read
  `m_dialog->view()->frames()`, `m_clip->sample().sampleSize()` and `QWidget::grab()` images immediately after
  the undo returns. No `qWait`, no sleeps, no timers; the only wait is the pre-existing
  `QTest::qWaitForWindowExposed` in `init()` of the test class, which is not part of any assertion.
- **The fix is at the cause and complete: every caller and sibling checked.** Two paths into
  `SampleSelectionView::setClip`: the dialog's own `apply()`/`applyMono()` (now a second, idempotent refresh -
  same clip and same length keeps the selection, `SampleSelectionView.cpp:66`) and the new `sampleChanged`
  connection (`SampleEditorDialog.cpp:133`). The announcer: the `data` branch of `loadSettings`
  (`SampleClip.cpp:1142`, `:1230`); the `src` branch already announced through `setSampleFile`
  (`SampleClip.cpp:523`). Other listeners of the same signal stay consistent: `SampleClipView`
  (`src/gui/clips/SampleClipView.cpp:87`) and `refreshTransients` (`SampleClip.cpp:95`, `:153`) - both are
  idempotent repaints/recomputations. The control path the buttons use, `sample.edit_range`
  (`ControlCommandsSampleEdit.cpp`), is the same one the driver calls, and it now repaints the open editor.
  `window.sample_editor`'s zoom handlers (`src/gui/ControlCommandsSampleEditor.cpp`) only view, never sample.
- **No collateral damage.** The added `emit sampleChanged()` changes no stored state: it fires only when the
  embedded-`data` branch ran, after the clip is fully restored, and its only effect is the repaint/recompute
  listed above. Old projects still load the same way: `ClipSerialisationTest` and `ClipEditsTest` pass
  (`$L/test-9-collateral.log`, EXIT=0, 4/4), and `loadSettings` reads every attribute in the same order with
  the same values. No limit or check was added.
- **Verdict evidence (ALREADY-FIXED).** `src/gui/SampleEditorDialog.cpp:133` (the connection),
  `src/core/SampleClip.cpp:1142` and `:1229-1230` (the announcement), consumer
  `src/gui/SampleSelectionView.cpp:59-77` (snapshot rebuild at `:74`); `git merge-base --is-ancestor
  a1177bd452 HEAD` EXIT=0 and `git apply -R --check $L/fix.patch` EXIT=0 (the fix is in this tree
  byte-for-byte), with the reverted tree failing the regression runs above.
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port > $L/submit-1.log 2>&1` -> EXIT=0,
  `RESULT: PASS - submit`, no FAIL rows: commits on the branch, working tree clean, report present,
  tests/claim-only closure (`claim-only closure: independent QA must verify its cited code/contract`),
  gates PASS. The five ASK items of that check are the five bullets above.

## Other findings

- `ctest -R SampleEditor` first failed with `SampleEditorDocsTest (Not Run)` because the `zene` target does
  not build the test binaries, and my regex `ClipEditsTest` also matched the unbuilt `LinkedClipEditsTest`
  (`$L/test-5-family.log` EXIT=8, `$L/test-8-collateral.log` EXIT=8). Both are build-tree coverage, not
  product defects; anchoring the regex and building the target makes them green
  (`$L/test-6-family.log`, `$L/test-9-collateral.log`, both EXIT=0).
- In the RED state the open editor did not redraw even the fade that `sample.edit_range` applied over the
  socket (`$L/gui-driver-red.log`), which is the same cause the fix addresses; no separate defect.
