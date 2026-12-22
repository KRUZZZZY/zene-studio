FIXED

# new-p17-116 — Long clip names can be elided to a width larger than the label

## Verdict evidence

REAL, now fixed. Before the fix, `showClipTitle` (`src/gui/noteeditor/NoteEditor.cpp:82`
at the branch point) elided the clip name to `label->maximumWidth()`:

```cpp
label->setText(label->fontMetrics().elidedText(name, Qt::ElideMiddle, label->maximumWidth()));
```

The label itself is bounded `setMinimumWidth(120)` / `setMaximumWidth(240)` in
`src/gui/noteeditor/NoteEditorToolbar.cpp:171-172`, so in a narrow editor the toolbar
layout gives it less than 240 px and the 240 px-elided text is clipped by the label
with no ellipsis. The RED test measured it directly: 228 px of text
(`A very long cli…oing 0123456789`) in a 180 px label (`test-10-red4b.log`).

The fix, at the cause:

- `src/gui/noteeditor/NoteEditorToolbar.cpp:160` — new `ClipTitleLabel` (a `QLabel`)
  that stores the whole name, elides it in the middle to its current contents width
  (`NoteEditorToolbar.cpp:192`, falling back to the maximum only before first layout),
  and re-elides in its own `resizeEvent`, so every toolbar resize recalculates it.
  Its `sizeHint()` comes from the whole name capped at the 240 px maximum, not from
  the elided text on display, so widening the editor can widen the label again
  instead of the narrow elision pinning it at its narrowest width.
- `src/gui/noteeditor/NoteEditorToolbar.cpp:201` — `NoteEditor::showClipTitle()` now
  hands the whole name (or `No clip` / `Untitled clip`) to that label and keeps the
  whole name plus track in the tooltip, exactly as before.
- `src/gui/noteeditor/NoteEditor.cpp:267` — `refresh()` calls the member; the old
  free function is gone (its only caller was `refresh()`, checked by search).
- `include/NoteEditor.h:261` — declaration of `showClipTitle()`.

Sibling check: the only other elision-by-width in the note editor header is the lane
chooser, which already sizes itself to its whole name (`laneChooserWidth`,
gui-1201); no other caller sets the clip label's text. No control commands added, no
audio-thread code touched (GUI thread only), no saved-data change.

## Regression test

`tests/src/gui/NoteEditorTest.cpp:781` `aLongClipNameIsElidedToTheLabelsCurrentWidth`
(label found by its existing 120/240 px bounds, helper at `NoteEditorTest.cpp:94`):

- wide editor: long name is elided, its advance fits the label, tooltip keeps the
  whole name;
- editor shrunk (5 px steps, no waits — `processEvents` delivers each resize) until
  the label is ≤180 px: the displayed text must contain the ellipsis and fit the
  label's contents width;
- widened back to 1200 px: more of the name shows than at the narrow width;
- short name `Lead` stays whole.

RED (product patch reversed, the 4b run below): fails with
`228 px of text (A very long cli…oing 0123456789) in a 180 px label`.
GREEN: passes, and the whole `NoteEditorTest` binary passes (68 tests).

Test matrix: normal path (wide + short name), failure path (narrow label),
reconfiguration path (narrow → wide shows more), exhaustion (no worse case: width 0
before layout falls back to the maximum, then the first real resize elides to the
real width), audio thread (untouched), platforms (offscreen Qt test, no
Qt-6-only API).

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-116.r1/logs/`.
Builds run from the worktree root, ctest from `build/tests`, `-j4`.

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `cmake --build build --target NoteEditorTest -j4` | 0 | build-1.log |
| 2 | `ctest -R '^NoteEditorTest$' --output-on-failure` (first test draft) | 8 | test-1-red.log |
| 3 | `cmake --build build --target NoteEditorTest -j4` | 0 | build-2.log |
| 4 | `ctest -R '^NoteEditorTest$' --output-on-failure` (RED at the cause) | 8 | test-2-red.log |
| 5 | `cmake --build build --target NoteEditorTest -j4` (first fix draft) | 2 | build-3.log — `Track` incomplete in NoteEditorToolbar.cpp; fixed by `#include "Track.h"` |
| 6 | `cmake --build build --target NoteEditorTest -j4` | 0 | build-4.log |
| 7 | `ctest -R '^NoteEditorTest$' --output-on-failure` (GREEN) | 0 | test-3-green.log |
| 8 | `cmake --build build --target zene NoteEditorFlTest NoteEditorStepInputTest -j4` | 0 | build-5-zene.log |
| 9 | `ctest -R 'NoteEditor' --output-on-failure` | 8 | test-4-family.log — see below |
| 10 | `cmake --build build --target NoteEditorLaneChooserCaptureTest NoteEditorAccessibleSchemaTest -j4` | 0 | build-6-family-build.log |
| 11 | `ctest -R '^NoteEditor(LaneChooserCapture\|AccessibleSchema)Test$' --output-on-failure` | 0 | test-5-family-rest.log |
| 12 | 4b patch-out (below) | 0 | fix.patch |
| 13 | `cmake --build build --target NoteEditorTest -j4` (fix reversed) | 0 | build-10-red4b.log |
| 14 | `ctest -R '^NoteEditorTest$' --output-on-failure` (no fix) | 8 | test-10-red4b.log — `228 px of text … in a 180 px label` |
| 15 | `git apply …/logs/fix.patch` | 0 | — |
| 16 | `cmake --build build --target NoteEditorTest zene -j4` (fix restored) | 0 | build-11-green4b.log |
| 17 | `ctest -R '^NoteEditorTest$' --output-on-failure` (with fix) | 0 | test-11-green4b.log |
| 18 | `QT_QPA_PLATFORM=offscreen PYTHONPATH=$PWD/tests python3 …/logs/drive-title-shot.py $PWD/build/zene …/logs/shots` (socket harness) | 0 | harness-1.log, harness-2.log |
| 19 | `ZENE_TITLE_SHOT=…/logs/shots/title-narrow.png ./NoteEditorTest aLongClipNameIsElidedToTheLabelsCurrentWidth` | 0 | test-8-shot.log |
| 20 | `python3 …/qwen/feature_check.py <worktree>` | 0 | feature-check-1.log — table below |

Row 9 detail: `NoteEditorTest`, `NoteEditorFlTest`, `NoteEditorStepInputTest` passed;
the two capture/schema tests were Not Run (unbuilt, then built and passed in rows
10–11); `ControlNoteEditor` failed one check — “a real instrument is available for
the conversion FAILED `devices=[]`” — an audio-device availability check in this
environment (`test-4-family.log:116`), with every note-editor check in the same run
passing. It does not touch the clip title and is listed under Other findings.

4b commands (final test code), exactly as run:

```
git diff -- include/NoteEditor.h src/gui/noteeditor/NoteEditor.cpp src/gui/noteeditor/NoteEditorToolbar.cpp > …/logs/fix.patch && git apply -R …/logs/fix.patch   # EXIT=0
cmake --build build --target NoteEditorTest -j4        # EXIT=0  (build-10-red4b.log)
ctest -R '^NoteEditorTest$' --output-on-failure        # EXIT=8  (test-10-red4b.log, RED)
git apply …/logs/fix.patch                             # EXIT=0
cmake --build build --target NoteEditorTest zene -j4   # EXIT=0  (build-11-green4b.log)
ctest -R '^NoteEditorTest$' --output-on-failure        # EXIT=0  (test-11-green4b.log, GREEN)
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
EXIT=0 (`feature-check-1.log`):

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

No new product files (all four changed files are already in `tests/fork-sources.txt`),
so no registration change was needed; the registration gate passes as shown.

## Screenshot evidence

- Socket harness (`drive-title-shot.py`, harness-2.log EXIT=0): real `zene`, a clip
  named `A very long clip name that keeps going and going 0123456789` added with
  `clip.add {name}`, opened with `window.note_editor_set`, captured with
  `window.screenshot`. `title-edit.png` / `title-arrange.png` show the toolbar title
  `A very long cli…oing 0123456789` elided with an ellipsis in the running app.
  The socket harness cannot resize the main window or splice the panel narrower
  (no resize command exists; pinning `detail` still leaves the editor full-width in
  Arrange), so the narrow state itself is driven in the Qt regression test, which
  shrinks the editor until the label is 180 px.
- Narrow capture (test-8-shot.log EXIT=0): `shots/title-narrow.png`
  (sha256 `d0a2440b351a2112fd2d511b0d2f6d7cd58e20ead24d0eebbccfeffde76bf5c1`),
  grabbed by the regression test itself at the narrow width via the
  `ZENE_TITLE_SHOT` env gate (the same pattern as the existing `ZENE_FOLD_SHOT`
  capture in this test file). It shows `A very long… 0123456789` in the toolbar
  title of the shrunken editor.

## Self-check

- Test proves the bug? Yes: `aLongClipNameIsElidedToTheLabelsCurrentWidth`
  (NoteEditorTest.cpp:781) fails without the fix — 228 px of text in a 180 px label
  (test-10-red4b.log, EXIT=8) — and passes with it (test-11-green4b.log, EXIT=0).
  The failing assertion measures the label's own font metrics against its contents
  width, in the width range the finding describes (label at most 180 px, above its
  120 px minimum).
- No timing/sleeps/races: the test shrinks the editor in 5 px steps and calls
  `processEvents()`; no `qWait`, no timers. The seam is the widget's own layout:
  it resizes the real editor and reads the real label's width and font metrics.
- Cause and completeness: the elision width was the bug; the label now elides to
  its current contents width and re-elides on resize. Every caller of the old
  free `showClipTitle` was `refresh()` (now `NoteEditor.cpp:267`); the clip label
  has no other writer. The sibling named-label path (the lane chooser) already
  sizes to its whole name and is unchanged.
- Verdict basis: FIXED (not ALREADY-FIXED/FALSE-POSITIVE), so no
  already-fixed contract is claimed; the pre-fix line is quoted in the evidence
  section and the RED run measured the defect.
- No skipped/weakened tests: no QSKIP/QEXPECT_FAIL added; existing assertions
  untouched. New functions are small (gates: complexity PASS).
- Collateral: tooltip behaviour unchanged; short names and `No clip`/`Untitled clip`
  paths unchanged (short-name case asserted in the test); no saved data touched;
  the whole `NoteEditorTest` binary and the Fl/StepInput/LaneChooserCapture/
  AccessibleSchema family pass (rows 7–11).
- Realtime/undo/commands: nothing on the audio thread; no undo steps involved (pure
  display); no control commands added (`ControlCommandsSnapshot` untouched).
- GUI evidence: socket `window.screenshot` of the running app with the long-named
  clip open (title-edit.png) plus the narrow-editor capture from the driven
  regression test (title-narrow.png, opened and checked: ellipsis inside the label).
- Registration/gates: feature_check EXIT=0, RESULT PASS (table above); no new files.

## Other findings

- `ControlNoteEditor` (ctest 1046) fails in this environment at “a real instrument
  is available for the conversion — `devices=[]`” (`test-4-family.log`). Unrelated
  to this change (no audio device on the box); every note-editor check in that run
  passed. Not fixed here.
