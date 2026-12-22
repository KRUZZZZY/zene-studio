FIXED

# Cluster gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port - Sample Editor waveform stays stale after Ctrl+Z

Logs: round 3 `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port.r3/logs` (`$L`),
round 2 `...port.r2/logs` (`$L2`).

## Decision: REAL, and fixed here at the keyboard

Round 2 found the redraw path already present on this branch (`SampleEditorDialog` follows
`SampleClip::sampleChanged`, `src/gui/SampleEditorDialog.cpp:133`; `loadSettings` announces the
embedded-`data` restore, `src/core/SampleClip.cpp:1230`). Review round 2 sent that back with the
remaining defect, and it reproduces: **the key never arrives.**

Edit > Undo / Redo are application shortcuts ( `QKeySequence::Undo` / `Redo`, `Qt::ApplicationShortcut`,
`src/gui/MainWindow.cpp:418-427`). A key press is offered to the focus widget as a `ShortcutOverride`
first, and the Sample Editor's three range fields are `QSpinBox`es (`SampleFrameField`,
`include/SampleRangeFields.h:81`). A spin box hands that override to its internal `QLineEdit`, which
claims Ctrl+Z and Ctrl+Y for its own text history - the same mechanism the chord panel had already
worked around for its octave box (`src/gui/ChordProgressionPanel.cpp:91-108`, "those keys therefore
never reached Edit > Undo / Redo"). Nothing declined it for the range fields, so with the focus in
Start, End or Length the undo never ran: the journal step stayed, the clip kept the edit and the editor
kept the edited waveform - the finding.

Red-first evidence with the real widgets: `$L/test-1-red.log` and the final `$L/test-6-red.log`
(EXIT=2). With the real Fade In button clicked, the focus in the editor's "Range start" field and the
real Undo shortcut sent to `QApplication::focusWidget()`, the clip's audio still differs from the
original (`'sameSamples(...)' returned FALSE`) and the Delete case still reads 40100 frames where
44100 is expected.

## Fix

- `include/SampleRangeFields.h:90` - `SampleFrameField` declares `bool event(QEvent*) override`.
- `src/gui/SampleRangeFields.cpp:296-313` - that override declines Qt's `ShortcutOverride` for
  `QKeySequence::Undo` / `QKeySequence::Redo` (`event->ignore(); return true;`), so the application
  shortcut takes the key. Everything else is untouched: typing, Up/Down, Ctrl+A, copy and paste in the
  field still go to the line edit, and no other widget or shortcut changes.
- Callers and siblings: the three range fields are all built as `SampleFrameField`
  (`SampleEditorDialog::buildFields`, Start / End / Length), so one class-level override covers all of
  them; `SampleFrameField` has no other instantiation or subclass in the tree. The chord panel's spin
  box keeps its own `UndoShortcutPassthrough` filter, unchanged.

No header/definition drift: the declaration and definition are changed together and every target that
includes the header was rebuilt (`SampleEditorUndoKeyTest`, `SampleEditorDialogTest`, `zene`).

## Regression test

`tests/src/gui/SampleEditorUndoKeyTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/all-sources.txt` and `tests/fork-sources.txt`):

| case | drives | asserts |
|---|---|---|
| `ctrlZFromTheRangeStartFieldUndoesAFade` (`:199`) | the real Fade In button, then the editor's own "Range start" field, then the real Edit > Undo shortcut | the audio is the original again, `view()->frames()` is 44100, and the drawn view equals an explicit `setClip` redraw of the restored source |
| `ctrlZFromTheRangeStartFieldRestoresADeletedRange` (`:221`) | the real Delete button, then the same field and shortcut | the clip is back at 44100 frames, `view()->frames()` matches, and the view equals the explicit redraw |

Deterministic: no sleeps, timers or wall-clock checks. The journal undo is synchronous; the only waits
are `QTest::qWaitForWindowExposed` for the real windows; the images are `QWidget::grab()` of the open
view and are compared with an explicit redraw, not with a previous frame. The audio comparison is on
the sample buffers (exact float equality of a restored buffer, which the diagnostic at
`$L/test-3-diag.log` shows is byte-identical: `differing=0`).

## Commands and exit codes

`$L` is the round-3 log folder above.

| what | command | EXIT |
|---|---|---|
| configure the new target | `cmake --build build --target rebuild_cache > $L/build-2.log 2>&1` | 0 |
| build the new test | `cmake --build build --target SampleEditorUndoKeyTest -j4 > $L/build-2.log 2>&1` | 0 |
| RED, before any product change | `cd build/tests && ./SampleEditorUndoKeyTest > $L/test-1-red.log 2>&1` | **2** (`Totals: 2 passed, 2 failed`) |
| fix (header + source), rebuild | `cmake --build build --target SampleEditorUndoKeyTest SampleEditorDialogTest zene -j4 > $L/build-3.log 2>&1` | 0 |
| GREEN | `cd build/tests && ./SampleEditorUndoKeyTest > $L/test-4-green.log 2>&1` | 0 (`Totals: 4 passed, 0 failed`) |
| 4b: product diff of the fix | `git diff -- include/SampleRangeFields.h src/gui/SampleRangeFields.cpp > $L/fix.patch` (51 lines) | 0 |
| 4b: reverse it | `git apply -R $L/fix.patch` | 0 |
| 4b: rebuild without the fix | `cmake --build build --target SampleEditorUndoKeyTest -j4 > $L/build-7-red.log 2>&1` | 0 |
| 4b: the test must fail | `cd build/tests && ./SampleEditorUndoKeyTest > $L/test-6-red.log 2>&1` | **2** (both cases fail) |
| 4b: restore it | `git apply $L/fix.patch` | 0 |
| 4b: rebuild with the fix | `cmake --build build --target SampleEditorUndoKeyTest SampleEditorDialogTest zene -j4 > $L/build-8-green.log 2>&1` | 0 |
| 4b: the test must pass | `cd build/tests && ZENE_SAMPLE_EDITOR_UNDO_SHOT=$L/after-undo-range-start.png ./SampleEditorUndoKeyTest > $L/test-7-green.log 2>&1` | 0 (`Totals: 4 passed, 0 failed`) |
| family | `cd build/tests && ctest -R "^(SampleEditorDialogTest\|SampleEditorDocsTest\|SampleEditorUndoKeyTest)$" --output-on-failure > $L/test-8-family.log 2>&1` | 0 (3/3 passed) |
| the app's own undo driver, still green | `cd tests && python3 control-sample-editor-undo.py ../build/zene $L/shots-driver > $L/gui-driver-1.log 2>&1` | 0 (7/7 checks; restored `58b2885a...` = original, faded `b9ce4b07...`) |
| gates, first run (new test file not yet in the index, so the manifests did not derive it) | `python3 .../feature_check.py <worktree> > $L/gates-1.log 2>&1` | **1** (`fork-sources` and `all-sources-reproduce` exit 1 - see Other findings) |
| gates, after `git add` of the new test and the manifests | `python3 .../feature_check.py <worktree> > $L/gates-2.log 2>&1` | 0 |

Gates (`$L/gates-2.log`, base `8e48d6bd3`, 7 changed files):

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

`$L/after-undo-range-start.png` (sha256 `19a66b9ef3e5a70e9359fa5be77c8b38fc5c1ea051e5dd381f0d4065c9dd5f27`)
is the Sample Editor as the test left it right after Ctrl+Z in the focused "Range start" field (its
border is the focus ring): the waveform is the full tone again, no fade ramp, Start 0 smp / Length
44100 smp, with the status line still reading the fade's own message. It was captured by the same run
that asserted the audio and the redraw, with `ZENE_SAMPLE_EDITOR_UNDO_SHOT` naming the file.

The control socket has no key-injection command (`tools/mcp-zene-control/zene_control/commands_snapshot.json`
lists none) and adding one for a bug fix is not allowed, so the GUI harness for this entry point is the
Qt test that drives the real widgets, and the image comes from that run.

## Round 4: the Qt 5 guard, and the regression re-proved with it

Review round 4 was right that the new test used `QKeyCombination` unguarded: that type arrived in Qt 6
and the hosted CI also builds with Qt 5. The branch now carries the QA repair
`60b44ac4e7` ("support Qt 5 shortcut decoding", `tests/src/gui/SampleEditorUndoKeyTest.cpp` only, +9/-1):
`QKeyCombination` is used inside `#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)`
(`tests/src/gui/SampleEditorUndoKeyTest.cpp:144-147`) and the Qt 5 branch decodes the stored combination
with the integer pattern this tree already uses (`const int combined = action->shortcut()[0];` with
`~Qt::KeyboardModifierMask`, `:148-151`), the same shape as
`tests/src/gui/AutomationLaneUndoOrderGuiTest.cpp:145-158`. That commit changes nothing else in the test.

Checked this session, on top of that commit:

| what | command | EXIT |
|---|---|---|
| `QKeyCombination` is only inside the guard | `grep` of the file: the single hit is `:145`, guard at `:144` (no `position()` or other Qt-6-only call in the file) | - |
| rebuild | `cmake --build build --target SampleEditorUndoKeyTest SampleEditorDialogTest -j4 > $L4/build-1.log 2>&1` | 0 |
| the focused test, green with the guard | `cd build/tests && ZENE_SAMPLE_EDITOR_UNDO_SHOT=$L4/after-undo-range-start.png ./SampleEditorUndoKeyTest > $L4/test-1-green.log 2>&1` | 0 (`Totals: 4 passed, 0 failed`; screenshot sha256 `19a66b9e...`, the same image as round 3) |
| family | `cd build/tests && ctest -R "^(SampleEditorDialogTest\|SampleEditorDocsTest\|SampleEditorUndoKeyTest)$" --output-on-failure > $L4/test-2-family.log 2>&1` | 0 (3/3 passed) |
| product diff of the fix, from its commit | `git show 544a645d30 -- include/SampleRangeFields.h src/gui/SampleRangeFields.cpp > $L4/fix.patch` (67 lines) | 0 |
| reverse it (checked first) | `git apply -R --check $L4/fix.patch` then `git apply -R $L4/fix.patch` | 0, 0 |
| rebuild without the fix | `cmake --build build --target SampleEditorUndoKeyTest -j4 > $L4/build-2-red.log 2>&1` | 0 |
| the guarded test must fail | `cd build/tests && ./SampleEditorUndoKeyTest > $L4/test-3-red.log 2>&1` | **2** (`sameSamples(...)` FALSE at `:212`; Delete `:229` 40100 vs 44100) |
| restore it | `git apply $L4/fix.patch` | 0 |
| rebuild with the fix | `cmake --build build --target SampleEditorUndoKeyTest -j4 > $L4/build-3-green.log 2>&1` | 0 |
| the guarded test must pass | `cd build/tests && ./SampleEditorUndoKeyTest > $L4/test-4-green.log 2>&1` | 0 |
| gates | `python3 .../feature_check.py <worktree> > $L4/gates-1.log 2>&1` | 0 |
| completion check | `python3 .../submit_check.py <worktree> gui-1202-...-port > $L4/submit-1.log 2>&1` | 0 (`RESULT: PASS - submit`) |

`$L4` is the round-4 log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port.r4/logs`.

The reviewer also mentioned an untracked `Testing/` directory: this worktree has none (`ls -d Testing`
-> "No such file or directory") and `git status --short` was empty before this round's work. CTest is
run from `build/tests` here, which is why it stays absent.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted with `git apply -R $L/fix.patch`, rebuilt (`$L/build-7-red.log`, EXIT=0) and ran:
  `$L/test-6-red.log`, **EXIT=2** - `FAIL! ...ctrlZFromTheRangeStartFieldUndoesAFade()
  'sameSamples(samplesOf(m_clip), original)' returned FALSE` and `FAIL! ...
  ctrlZFromTheRangeStartFieldRestoresADeletedRange()` (40100 vs 44100). Restored with
  `git apply $L/fix.patch`, rebuilt (`$L/build-8-green.log`, EXIT=0) and ran: `$L/test-7-green.log`,
  EXIT=0, `Totals: 4 passed, 0 failed`. Re-proved in round 4 with the Qt 5 guard in place (see the
  round-4 section): reversed build `$L4/build-2-red.log` EXIT=0 then the test `$L4/test-3-red.log`
  **EXIT=2**; restored build `$L4/build-3-green.log` EXIT=0 then the test `$L4/test-4-green.log`
  EXIT=0, `Totals: 4 passed, 0 failed`.
- **The test is deterministic.** No wall-clock timing, sleeps or races: it clicks the real buttons
  with `QTest::mouseClick`, focuses the real field, sends the action's own key combination with
  `QTest::keyClick` to `QApplication::focusWidget()` (so Qt runs its ShortcutOverride phase exactly as
  for a typed key), and then calls `Engine::projectJournal()`-driven state through the action. Every
  assertion is read synchronously after the send; the image comparison is against an explicit
  `setClip` redraw of the same widget, and the audio comparison is exact buffer equality. The only
  waits are the pre-existing `QTest::qWaitForWindowExposed` calls.
- **The fix is at the cause and complete.** The cause is the spin box's line edit claiming Undo/Redo;
  the fix is one override on `SampleFrameField` (`include/SampleRangeFields.h:90`,
  `src/gui/SampleRangeFields.cpp:296`), which is the class of all three range fields
  (`SampleEditorDialog::buildFields`), so Start, End and Length all get it. Checked:
  `SampleFrameField` has no other users or subclasses; the chord panel's spin box has its own filter
  and is unchanged; the dialog's other widgets (the Units combo, the buttons) do not claim the key;
  the round-2 redraw path (`SampleEditorDialog.cpp:133`, `SampleClip.cpp:1230`) is untouched and
  still passes its own tests in `$L/test-8-family.log`.
- **No collateral damage.** Only `SampleFrameField::event` is added; every other key and shortcut in
  the field and the dialog behaves as before, and no state, format or limit changed - old projects and
  saved data load exactly as before (the code path is a key event, not serialization). The application
  undo is still one honest step: the test asserts the clip and the view after a single Ctrl+Z, and the
  app driver still shows one undo restoring the source (`$L/gui-driver-1.log`). Nothing new runs on the
  audio thread: the change is GUI-thread event handling, no allocation, lock or I/O added.
  `SampleEditorDialogTest`, `SampleEditorDocsTest` and the new test all pass (`$L/test-8-family.log`,
  EXIT=0); `ClipSerialisationTest` and `ClipEditsTest` passed in round 2 with the same redraw path
  (`$L2/test-9-collateral.log`, EXIT=0).
- **Verdict evidence (REAL).** `src/gui/MainWindow.cpp:418-427` (application-wide Undo/Redo shortcut),
  `src/gui/ChordProgressionPanel.cpp:91-108` (the same claim documented for a spin box, with the
  workaround), and the field class had no `ShortcutOverride` handling at all before this fix - now
  `src/gui/SampleRangeFields.cpp:296-313`; the red runs above show the key doing nothing without it.
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> gui-1202-session-b-sample-editor-keyboard-wavefor-4a2f1a27cf19-port > $L/submit-1.log 2>&1`
  - EXIT=0, `RESULT: PASS - submit`, no FAIL rows: commits on the branch, working tree clean, the report,
  `tests added or changed - tests/src/gui/SampleEditorUndoKeyTest.cpp`, `new test files registered in
  tests/CMakeLists.txt`, and the gates. The five ASK items are the five bullets above.

## Other findings

- The scope manifests are derived from a recipe that reads tracked paths, so a brand-new test file has
  to be `git add`-ed before `fork-sources` and `all-sources-reproduce` can pass (`$L/gates-1.log`,
  EXIT=1: "a scope manifest does not reproduce from its own header recipe"). Registering the file in
  `tests/all-sources.txt` / `tests/fork-sources.txt` and staging it made both green (`$L/gates-2.log`,
  EXIT=0). Nothing was hand-edited beyond adding the entries in their alphabetical place.
- A first version of the new test also compared the post-undo image with the image captured *before*
  the fade and failed even with the fix in place, while the restored buffer was byte-identical
  (`$L/test-3-diag.log`: `DIAG differing=0 biggest=0 size=44100 view=44100 from=0 to=44100`) - the
  first `grab()` of a freshly shown view is not pixel-stable, so the test now asserts the restored
  buffer exactly and compares the view with an explicit redraw of the same widget instead. That is the
  assertion the finding is about and it fails on the reverted build (`$L/test-6-red.log`).
- `SampleEditorDialog`'s status line keeps saying "Fade In applied ... Undo (Ctrl+Z) reverts it." after
  an undo (visible in `$L/after-undo-range-start.png`); the dialog does not hear about an undo that
  did not come from its own buttons. Cosmetic, not part of this finding.
