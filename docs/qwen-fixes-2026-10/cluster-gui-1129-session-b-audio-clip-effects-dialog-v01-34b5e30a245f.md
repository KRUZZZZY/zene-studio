FIXED

# gui-1129-session-b-audio-clip-effects-dialog-v01-34b5e30a245f: clip effect parameter names squeezed into the first column

## Verdict: REAL (fixed)

The finding's line still pointed at the cause. `ClipEffectsDialog` built its two-column `QTreeWidget` with
`m_list->header()->setStretchLastSection(true)` and nothing else (`src/gui/ClipEffectsDialog.cpp:95` on the finding's
train; the same statement here at line 95 of the unfixed file):

- The header's sections keep their default resize mode (`QHeaderView::Interactive`), so section 0 — the device and
  parameter names — is created at the style's default section width. Measured in the offscreen test: **100 px**.
- `setStretchLastSection(true)` gives every remaining pixel to section 1, the numeric `Value` column.
- Parameter rows are child rows, so they are drawn one indentation level in (`QTreeView::indentation()`, 20 px), and
  the item view takes its own focus-frame margins: **74 px of text room** in that 100 px column (measured by the test
  from `QStyle::PM_FocusFrameHMargin` and `indentation()`).
- `QLabel`/item text longer than 74 px is drawn with an ellipsis. The Amplifier lists "Effect enabled", "Wet/Dry mix",
  "Numerator", "Denominator", "Panning", "Left gain", "Right gain", so five labels were cut while the value column held
  ~290 px of unused space.

The sweep's own evidence shows it: `~/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-55/chunk-10/shot-36.png`
(the dialog after "Add effect... Amplifier") draws "Effect...", "Wet/D...", "Nume...", "Denomi...", "Panni...",
"Left g...", "Right ..." beside an almost empty `Value` column. I re-rendered the same state from `HEAD`'s product code
during this session (`clip-effects-dialog-before.png`, sha256 `956ec84ecb12ae29568f045d55fa118a59af3e04d8d7d45d0d24bf950cb47a2b`)
and it reproduces it exactly.

## Fix

`src/gui/ClipEffectsDialog.cpp:95-100` — the window's own header policy, three statements:

```cpp
m_list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
m_list->header()->setStretchLastSection(false);
```

The names column takes the width the window has; the value column is sized to its own numbers. This is the policy the
fork already uses for the same problem in two other lists — `src/gui/CommandPalette.cpp:327-328` (stretch the first
column, no stretched last section) and `src/gui/shell/DevicePicker.cpp:143-144` (`ResizeToContents`, then `Stretch` on
the name column) — and the dialog's own "Add effect..." picker is that second widget, so the two now agree.

No data path changed: the list is rebuilt from `dsp.get_state` on every `refresh()`, nothing about the tree is saved
(`SampleClipEffects.cpp` persists the chain, not the columns), no command was added or altered, and the file is
GUI-only (no audio-thread code). The `.h` is untouched, so no other target needs rebuilding beyond `zene` and the two
tests that include this translation unit (`ClipEffectsDialogTest`; `ClipEffectsTest` links the same library).

## Regression test

`tests/src/gui/ClipEffectsDialogTest.cpp` — two slots, each driving the real window (clip menu → "Clip effects..." →
"Add effect...") and reading the widget it draws:

- `theParameterNamesTakeTheWidthTheWindowHas` (line 368): for each parameter row of the added Amplifier, the label the
  delegate would draw must equal the label the row carries
  (`QFontMetrics::elidedText(text, Qt::ElideRight, columnWidth(0) - indentation - margins)`), at the window's own
  startup size and again after widening the window by 160 px. The widening step also asserts the cause: the names
  column grew by the added width (±4 px), the value column did not, and the value column is not wider than the widest
  value text + 24 px.
- `aSecondEffectKeepsTheNamesColumnWide` (line 388): after a second "Add effect..." the list is rebuilt by
  `refresh()` (it clears and refills the tree); no label is elided and the value column still fits its own text.

Without the fix both fail on the symptom, not on a policy detail — from `test-12.log`:

```
FAIL!  : ClipEffectsDialogTest::theParameterNamesTakeTheWidthTheWindowHas() 'cut == nullptr' returned FALSE.
         ('Effect enabled' is drawn as 'Effect enab…': the names column is 100 px, 74 px of it for text)
FAIL!  : ClipEffectsDialogTest::aSecondEffectKeepsTheNamesColumnWide() 'cut == nullptr' returned FALSE. (...)
Totals: 4 passed, 2 failed, 0 skipped, 0 blacklisted, 338ms
```

The test is deterministic: no sleeps, timers or wall-clock reads. It measures the widget's own geometry
(`columnWidth`, `indentation`, `QStyle::PM_FocusFrameHMargin`, `QFontMetrics`) after one `QApplication::processEvents()`
that flushes the resize, and it reads no random or time-dependent value. The window is a fresh clip's window; the
helper closes any window an earlier slot left open so the slots do not depend on each other's success.

### Test matrix

| Path | What is exercised | Where |
|---|---|---|
| normal | clip menu → window → "Add effect..." amplifier; every parameter label drawn in full at the window's startup size | `theParameterNamesTakeTheWidthTheWindowHas` |
| failure (empty space in the wrong column) | value column after the fix is not wider than its own numbers; the window's free width went to the names | same slot, `columnsAfterWidening()` |
| exhaustion / no free width | the window cannot shrink below its layout minimum (five buttons), so a narrow case is the startup size itself; the names column is never asked for negative room (`parameterTextRoom()` is a plain subtraction, and the assertions read the real widths) | same slot |
| reconfiguration | a second device added through the window's own button → `refresh()` clears and refills the tree; header policy survives, value column re-fits its new text ("On") | `aSecondEffectKeepsTheNamesColumnWide` |
| audio-thread constraints | none apply: the change is in a `QDialog` constructor; no process/render path, no allocation, lock, log or signal on the audio thread | — |
| supported platforms | `QHeaderView::setSectionResizeMode`/`setStretchLastSection` (Qt 5 and 6), `QFontMetrics::elidedText`/`horizontalAdvance` (5.11+), `QStyle::PM_FocusFrameHMargin`; no Qt-6-only API, no POSIX-only path handling | — |

## Evidence (logs in `~/.config/kads/zene/state/runs/gui-1129-session-b-audio-clip-effects-dialog-v01-34b5e30a245f.r1/logs/`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| baseline: build the unmodified test | `cmake --build build --target ClipEffectsDialogTest -j4` | 0 | `build-1.log` |
| baseline: it passes before anything changed | from `build/tests`: `ctest -R '^ClipEffectsDialogTest$' --output-on-failure` | 0 | `test-1.log` |
| test draft did not compile (`QTreeView::sizeHintForColumn` is protected) | `cmake --build build --target ClipEffectsDialogTest -j4` | 2 | `build-2.log` |
| RED: new test against the unfixed product | build (0) then `ctest -R '^ClipEffectsDialogTest$' --output-on-failure` | build 0, test **8** | `build-3.log`, `test-3.log` |
| GREEN: fix applied | build `zene ClipEffectsDialogTest` (0) then the same ctest | build 0, test **0** | `build-4.log`, `test-4.log` |
| GREEN with the second slot | build (0) then `ctest -R '^ClipEffectsDialogTest$' -V` | build 0, test **0**: 6 passed | `build-5.log`, `test-5.log` |
| 4b revert | `git diff -- src/gui/ClipEffectsDialog.cpp > fix.patch` then `git apply -R fix.patch` | 0, 0 | `patch-3.log`, `fix.patch` |
| 4b RED (final test file) | build (0) then `ctest -R '^ClipEffectsDialogTest$' -V` | build 0, test **8**: 4 passed, 2 failed | `build-12.log`, `test-12.log` |
| 4b restore | `git apply fix.patch` | 0 | `patch-4.log` |
| 4b GREEN (final test file) | build `zene ClipEffectsDialogTest ClipEffectsTest` (0) then the same ctest | build 0, test **0**: 6 passed | `build-13.log`, `test-13.log` |
| family | from `build/tests`: `ctest -R 'ClipEffects' --output-on-failure` | 0: 2/2 (`ClipEffectsTest`, `ClipEffectsDialogTest`) | `test-14.log` |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <worktree>/build/zene <logs>/ui-harness` | 0: `PASS: shell control-surface driver (every check held)` | `gui-harness-1.log` |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0: all 8 rows PASS, `RESULT: PASS` | `gates-1.log` |
| gates with lizard present | same, with a lane-local lizard on `PATH` (`<logs>/gate-tools`) | 0: all 8 rows PASS, `RESULT: PASS` | `gates-2.log` |

Screenshots of the driven window (`QWidget::grab()` of the real `ClipEffectsDialog`, saved by the test only when
`ZENE_CLIPFX_SHOT` names an absolute path):

| Picture | Command that produced it | EXIT | sha256 |
|---|---|---|---|
| before (product code reverted) | `ZENE_CLIPFX_SHOT=<logs>/clip-effects-dialog-before.png ctest -R '^ClipEffectsDialogTest$' -V` (`test-12.log`) | 8 (the test failed, the picture was written before its assertions) | `956ec84ecb12ae29568f045d55fa118a59af3e04d8d7d45d0d24bf950cb47a2b` |
| after (fix applied) | `ZENE_CLIPFX_SHOT=<logs>/clip-effects-dialog.png ctest -R '^ClipEffectsDialogTest$' -V` (`test-13.log`) | 0 | `9edfc1c3aee24a8ccf77ea40c97f211f662a48fa31ce1ec10a2f1e995e52ee05` |

Why the picture came from the dialog itself rather than `window.screenshot`: no registered command opens
`ClipEffectsDialog` (it is reached only through the clip's menu action, `addClipEffectsAction`), `window.screenshot`
can therefore only capture the main window or an already-active window, and adding a command for a bug fix is out of
scope (it would move the `ControlCommandsSnapshot` canary). The GUI harness was still run on the rebuilt `zene`
(`gui-harness-1.log`, exit 0, three `window.screenshot` PNGs in `<logs>/ui-harness/`), and the dialog picture above is
the very widget the regression test drives, rendered by the same offscreen Qt.

## Files

- `src/gui/ClipEffectsDialog.cpp` — the fix. Fork-NEW, already listed in `tests/fork-sources.txt:3791`, so no list
  change is needed.
- `tests/src/gui/ClipEffectsDialogTest.cpp` — the two regression slots and their helpers. Fork-NEW, already listed in
  `tests/fork-sources.txt:3794`; no new file, so `tests/upstream-modifications.txt` is untouched.
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-b-audio-clip-effects-dialog-v01-34b5e30a245f.md` — this report.
  No new tracked file class, so `tests/doc-sources.txt`/`fork-sources.txt` need no entry for it either (the
  `fork-sources` and `all-sources-reproduce` gates pass, `gates-1.log`).

No new command, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged (and so is
`src/core/ControlReversibilityTableShell.cpp`).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`patch-3.log`: `DIFF_EXIT=0`, `REVERT_EXIT=0`), rebuilt (`build-12.log` EXIT=0), ran `test-12.log`
   **EXIT=8** — both new slots fail with `'Effect enabled' is drawn as 'Effect enab…': the names column is 100 px,
   74 px of it for text`. Restored (`patch-4.log`: `APPLY_EXIT=0`), rebuilt (`build-13.log` EXIT=0), ran
   `test-13.log` **EXIT=0** — 6 passed. The same pair exists for the earlier revision of the test (`test-7.log`
   EXIT=8 with the fix reverted, `test-8.log` EXIT=0 restored).
2. **The test is deterministic.** It reads widget geometry and the widget's own `QFontMetrics`
   (`columnWidth`, `indentation`, `QStyle::PM_FocusFrameHMargin`, `QFontMetrics::elidedText`), plus the strings the
   rows carry. No `QTest::qWait`, no sleep, no clock, no random value, no thread: the only synchronisation is one
   `QApplication::processEvents()` that flushes the resize before the widths are read. Repeated runs in this session
   gave the same verdicts (test-3/7/12 red, test-4/5/8/11/13 green).
3. **The fix is at the cause and complete.** The cause is the header policy in the window's constructor
   (`src/gui/ClipEffectsDialog.cpp:95`), and it is fixed there — one policy for both paths that fill the list, the
   constructor's first `refresh()` and every later `refresh()` (second slot proves the rebuild). Callers checked: the
   only users of this window are `addClipEffectsAction` → `ClipEffectsDialog::showFor` and the dialog's own buttons;
   none of them sets column widths, and no other file reads `deviceList()` except this test. Siblings checked: the
   same `setStretchLastSection(true)` appears in nine other widgets (`ChordProgressionPanel`, `ItemListPanel`,
   `ListTable`, `LivecodePanel`, `MixerMaskingReport`, `ModulatorPanel`, `TempoMapPanel`, `ArticulationMapEditor`,
   `CpuDiagnosticsDialog`). All of them are `QTableWidget` listings whose last column is the
   descriptive text (`"Chords in this key"`, `"Last failure"`, `"Time signature"`, …), so stretching the last section
   is right there; none is a name→value pair with the names in a fixed first column. None is changed here. Where the
   fork already solved this exact shape it did what this fix does (`CommandPalette.cpp:327-328`,
   `DevicePicker.cpp:143-144`).
4. **No collateral damage.** The window stores nothing: its list is rebuilt from `dsp.get_state` and the columns are
   not persisted (the saved chain is `SampleClipEffects.cpp`'s `<effectchain>` element, untouched), so old projects
   load exactly as before — `ClipEffectsTest` (core save/load and the command family) passes unchanged in
   `test-14.log`. No limit or check was added, so nothing new can reject another caller. Behaviour outside the column
   widths is unchanged: same rows, same order, same texts, same buttons; the pre-existing
   `theClipMenuOpensAWindowWhoseControlsEditTheClipsChain` slot (click-through of add/move/bypass/param/remove/undo)
   still passes in the same run.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, so this item needs no citation.
6. **Sibling commands:** no command file changed (`git diff --stat` = the two files above), so no command family is
   affected and the snapshot canary is untouched.
7. **Scope guard / complexity:** two files, 159 added lines and one removed line, all inside the finding's window.
   New functions measured with lizard 1.26.1 (`<logs>/gate-tools/ccn.txt`): `parameterTextRoom` 1,
   `truncatedParameter` 3, `truncationReason` 2, `widestValue` 3, `columnsAfterWidening` 4, `saveScreenshotIfAsked` 3,
   `openDialogWithOneEffect` 8, `theParameterNamesTakeTheWidthTheWindowHas` 1,
   `aSecondEffectKeepsTheNamesColumnWide` 1 — all at or under CCN 10. `feature_check.py` reports no new complexity or
   file-length item in my files (`gates-1.log`, and `gates-2.log` with a real lizard on `PATH`).
8. **Completion check:** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
   gui-1129-session-b-audio-clip-effects-dialog-v01-34b5e30a245f` (`submit-1.log`, and `submit-2.log` after this
   report's last edit) — every mechanical row PASS (commits on the branch, working tree clean, report, tests changed,
   gates) and `RESULT: PASS - submit`, EXIT=0, no FAIL. The five ASK rows are answered above as items 1-5.

## Other findings

- The complexity gate is silently degraded when `lizard` is missing: `tests/complexity-gate.sh` prints
  `lizard is not installed — run: pip install lizard` and emits no `REGRESSION:` line, so `feature_check.py` reports
  `PASS complexity` without measuring anything (`gates/complexity.log` from `gates-1.log`). I installed lizard into
  the log folder only (no system change) and re-ran the whole gate set (`gates-2.log`, still PASS) to make the row
  mean something.
- `src/gui/ModulatorPanel.cpp:169` has the same shape as this bug — `setStretchLastSection(true)` with the free width
  going to a one-word "Per sample" column while `Effect`/`Parameter` names sit in fixed columns at the header's
  default width. It is a different window and a different finding; not changed here.
- `src/gui/noteeditor/ArticulationMapEditor.cpp:109-110` stretches both the last section and column 1 (`Name`), which
  can leave the stretch ambiguous. Also out of scope here.
- The build's `Fontconfig error: No writable cache directories` lines in the test logs come from this lane's
  sandboxed `HOME` (the test's `QTemporaryDir`); they do not fail the test and are unrelated to the fix.
