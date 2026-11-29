FIXED

# cluster gui-1129-session-c-track-delay-offset-v03-34b5e30a245f

Command form action labels overlap (Luna's patrol finding, `src/gui/CommandForm.cpp:208` historical).

## Verdict: REAL, fixed at the cause

The finding's guess (the shared footer "without reserving width for the actions") is **not** the cause:
`CommandForm::addFooter` (`src/gui/CommandForm.cpp:189`) puts Run, Copy Result and Cancel in a plain
`QDialogButtonBox` in the dialog's `QVBoxLayout`, and that box reserves their widths correctly. What
squashed them was the **theme**, reaching the dialog through its parent.

Chain, as it is in this tree:

| step | evidence |
|-|-|
| The track header's Actions menu is a menu the header owns | `src/gui/tracks/TrackOperationsWidget.cpp:89` — `auto toMenu = new QMenu(this);` |
| Its `More` submenu is the track menu (Track Delay…, Insert Test Signal…) | `src/gui/tracks/TrackOperationsWidget.cpp:492` — `populateTrack(toMenu->addMenu(tr("More")), …)` |
| Track Delay… parents the form to that menu's parent | `src/gui/shell/ShellMenuEntries.cpp:192-194` — `runCommand(menu->parentWidget(), CommandCall{"pdc.set_offset", …})` |
| Insert Test Signal… parents it to the header itself (`hostOf` walks past QMenus) | `src/gui/CommandRun.cpp:51` (`hostOf`), `src/gui/CommandRun.cpp:130` (`new CommandForm(call, parent)`) |
| The zen theme styled the header's square buttons by ANCESTOR CLASS | `data/themes/zene/zene.qss:637` (before this fix): `lmms--gui--TrackOperationsWidget QPushButton { … min-width: 14px; max-width: 14px; … }` |

Qt applies an application style sheet to a *dialog* through its parent chain, and a `QDialog` built with a
parent has that parent in the chain. So every `QPushButton` inside the form matched the header's 14 px
square rule, including the ones in the footer: Run and Cancel were laid out **20 px** wide each (14 px
content + 3 px padding + 1 px border), their labels clipped into one another — the 45 px band the sweep
photographed at the bottom right of both forms. Two forms, same path, same rule: hence "repeats across
two forms".

Measured this session, before the fix (`logs/05-test-red.log`):

```
FAIL!  : …theTrackDelayFormFromTheHeaderKeepsTheStandardActions()
         (Run's label does not fit: Run 20 px, Cancel 20 px)
FAIL!  : …theInsertTestSignalFormFromASampleTracksHeaderKeepsTheStandardActions()
         (the header changed the form's actions: Run 20 px, Cancel 20 px here,
          Run 52 px, Cancel 70 px with no header above it)
```

The same form built with no widget above it lays the same two buttons out at 52 and 70 px: the header was
the only difference.

## The fix

1. `src/gui/tracks/TrackOperationsWidget.cpp:115` — the gear button that opens the Actions menu gets a name:
   `m_trackOps->setObjectName(QStringLiteral("btn-track-ops"));`. It had none, which is why the theme had
   to select it by an ancestor class.
2. `data/themes/zene/zene.qss:641,655,658,662,666` — the five header selectors became
   `QPushButton#btn-track-ops…` (the other named buttons, `#btn-mute`, `#btn-solo`, `#btn-stepper-*`, were
   already selected by name and are untouched). A comment above them says why they must stay by name.
3. Same change in the two sibling themes that carry the same rule, so the defect does not survive a theme
   switch: `data/themes/classic/style.css:385` (6 selectors) and `data/themes/default/style.css:439`
   (6 selectors).

Nothing else changes: same colours, same 14 px metrics, same gear icon, same hover/pressed/menu-indicator
rules — only how the buttons are selected. `lmms--gui--TrackOperationsWidget` no longer appears as a
selector in any theme (`find`, `grep` over `data/themes`: none left), so no window a track header owns can
inherit the header's chrome.

Checked for siblings/callers rather than assumed:

- every rule that selected a `QPushButton` by an ancestor widget class: only these three theme files had
  one (`lmms--gui--TrackContainerView QFrame|QLabel` is the only other ancestor-scoped rule, and no dialog
  is parented to the container view);
- every other window parented to the header now keeps standard chrome: the same fix covers
  `SampleEditorDialog::openFor(sample, menu->parentWidget())` and the other dialogs a header menu opens,
  because they no longer inherit any button rule;
- the header's own button is still a square with its menu and gear icon, held by the new test.

## Regression test

`tests/src/gui/TrackHeaderOwnedDialogTest.cpp` (new, registered in `tests/CMakeLists.txt:1678` inside
`LMMS_TESTS`, ctest properties `QT_QPA_PLATFORM=offscreen` next to `CommandFormTest`'s, and listed in
`tests/all-sources.txt`). It builds the real `GuiApplication` (`guitest::startGui`, as `AutomationLaneChildGuiTest`
does), creates a real track, takes its real `TrackOperationsWidget` row, opens a `QMenu` parented to that
header, fills it with `ShellCommandMenus::populateTrack` exactly as `updateMenu()` does, triggers the entry,
and measures the form's footer.

| case | normal path | failure/exhaustion | reconfiguration | audio thread | platform |
|-|-|-|-|-|-|
| what is held | both forms the finding names (Track Delay… on a track, Insert Test Signal… on a sample track): Run/Cancel as laid out == the same form with no header above it, and each label fits its button | a form that does not open, or opens outside the header, fails the slot (no silent pass) | the sibling themes: the same selectors are name-scoped, so a theme switch keeps the fix (verified by `docs`, code review of the three files) | none of the touched code runs on the audio thread: a theme resource and a widget's object name at construction | no Qt-6-only API added; the test uses `QDialogButtonBox`, `QMenu`, `fontMetrics` — all Qt 5.15-safe |

Deterministic: no sleeps, no timing. The form is created and shown synchronously by the action's
`triggered` handler, and the geometry is read after one `QCoreApplication::processEvents()`; the widths are
compared with the same widget built in the same process, not with a constant.

## Proof that the test catches the bug (procedure 4b)

```
L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-track-delay-offset-v03-34b5e30a245f.r1/logs
git diff -- src/gui/tracks/TrackOperationsWidget.cpp data/themes/zene/zene.qss \
            data/themes/classic/style.css data/themes/default/style.css > $L/fix.patch   # DIFF_EXIT=0, 183 lines
git apply -R $L/fix.patch                                                                # EXIT=0
cmake --build build --target TrackHeaderOwnedDialogTest -j4 …                            # 12-…log EXIT=0
ctest -R '^TrackHeaderOwnedDialogTest$' --output-on-failure …                            # 13-test-without-fix.log EXIT=8 (FAILED)
git apply $L/fix.patch                                                                   # 14-reapply-fix.log EXIT=0
cmake --build build --target TrackHeaderOwnedDialogTest zene -j4 …                       # 15-…log EXIT=0
ctest -R '^TrackHeaderOwnedDialogTest$' --output-on-failure …                            # 16-test-green-again.log EXIT=0 (Passed)
```

Without the product change the test fails (exit 8) on the geometry it measures; with it, it passes
(exit 0).

The same cycle was then run once more with the FINAL test file (the one in this commit, after the
`ZENE_TEST_FORM_SHOT` screenshot helper was added), so the committed test itself is the one proven:

```
git apply -R $L/fix.patch                       # 28-4b-final-reverse.log EXIT=0
cmake --build build --target TrackHeaderOwnedDialogTest -j4 …   # 29-…log EXIT=0
ctest -R '^TrackHeaderOwnedDialogTest$' --output-on-failure …   # 30-test-final-red.log EXIT=8
        (Run's label does not fit: Run 20 px, Cancel 20 px … / Run 20 px here, Run 52 px with no header)
git apply $L/fix.patch                          # 31-4b-final-reapply.log EXIT=0
cmake --build build --target TrackHeaderOwnedDialogTest zene -j4 …  # 32-…log EXIT=0
ctest -R '^TrackHeaderOwnedDialogTest$' --output-on-failure …   # 33-test-final-green.log EXIT=0 (Passed)
```


## Commands run, with exit codes (all logs in the log folder above)

| log | command | exit |
|-|-|-|
| `01-build-red.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` (before the target existed) | 2 — "No rule to make target" |
| `02-reconfigure.log` | `cmake --build build --target cmake_check_build_system` | 0 |
| `03-build-red.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` (first test version) | 2 — `QVERIFY2` in a non-void helper |
| `04-build-red.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` | 0 |
| `05-test-red.log` | `ctest -R TrackHeaderOwnedDialogTest --output-on-failure` (from `build/tests`) | 8 — RED, 20 px vs 52/70 px |
| `06-build-green.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` (fix applied) | 0 |
| `07-test-green.log` | `ctest -R TrackHeaderOwnedDialogTest --output-on-failure` | 0 — GREEN |
| `08-test-family.log` | `ctest -R '…family…'` before the family targets were built | 8 — all "Not Run": the binaries were absent in this tree (not a test failure) |
| `09-build-family.log` | `cmake --build build --target CommandFormTest AutomationLaneChildGuiTest TrackGripContrastTest DevicePanelTest LmmsStyleTest DesignTokensTest -j4` | 0 |
| `10-test-family.log` | `ctest -R '^(TrackHeaderOwnedDialogTest\|CommandFormTest\|AutomationLaneChildGuiTest\|TrackGripContrastTest\|DevicePanelTest\|LmmsStyleTest\|DesignTokensTest)$' --output-on-failure` | 0 — 7/7 passed |
| `11-fix-patch.log` | `git diff -- <product files> > fix.patch` / `git apply -R fix.patch` | 0 / 0 |
| `12-build-without-fix.log` | rebuild with the fix reverted | 0 |
| `13-test-without-fix.log` | `ctest -R '^TrackHeaderOwnedDialogTest$'` with the fix reverted | 8 — FAILED |
| `14-reapply-fix.log` | `git apply fix.patch` | 0 |
| `15-build-green-again.log` | `cmake --build build --target TrackHeaderOwnedDialogTest zene -j4` | 0 |
| `16-test-green-again.log` | `ctest -R '^TrackHeaderOwnedDialogTest$'` | 0 — Passed |
| `17-build-shot.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` (screenshot build) | 0 |
| `18-test-green-shot.log` | `ctest -R '^TrackHeaderOwnedDialogTest$'` | 0 |
| `19-test-shot-driver.log` | `ZENE_TEST_FORM_SHOT=$L/shots QT_QPA_PLATFORM=offscreen ./TrackHeaderOwnedDialogTest` | 0 — 4 passed |
| `20-gui-harness.log` | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene $L/gui` | 0 — `PASS: shell control-surface driver (every check held)` |
| `21-gates.log` | `python3 …/qwen/feature_check.py <worktree>` | 0 — every row PASS |
| `22-sha256.log` | `sha256sum shots/*.png` | 0 |
| `23-build-family2.log` | `cmake --build build --target AccessibilityWalkTest ThemeContrastTest WcagContrastTest MainWindowTest -j4` | 0 |
| `24-test-family2.log` | `ctest -R '^(AccessibilityWalkTest\|ThemeContrastTest\|WcagContrastTest\|MainWindowTest)$' --output-on-failure` | 0 — 4/4 passed |
| `25-commit.log` | `git commit -F -` (commit `2d430e968d`) | 0 |
| `26-gates-committed.log` | `feature_check.py` on the committed tree | 0 — every row PASS |
| `27-submit-check.log` | `submit_check.py <worktree> gui-1129-…` | 0 — `RESULT: PASS - submit` |
| `28-4b-final-reverse.log` | `git apply -R fix.patch` (final test) | 0 |
| `29-build-final-red.log` | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` | 0 |
| `30-test-final-red.log` | `ctest -R '^TrackHeaderOwnedDialogTest$'` without the fix, final test | 8 — FAILED (Run 20 px) |
| `31-4b-final-reapply.log` | `git apply fix.patch` | 0 |
| `32-build-final-green.log` | `cmake --build build --target TrackHeaderOwnedDialogTest zene -j4` | 0 |
| `33-test-final-green.log` | `ctest -R '^TrackHeaderOwnedDialogTest$'` with the fix, final test | 0 — Passed |

## Gates

`FEATURE_CHECK_LOG_DIR=$L/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(unpiped exit code 0):

```
feature-check kads-gui-1129-session-c-track-delay-offset-v03-34b5e30a245f (base 34b5e30a2, 8 changed files)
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

Registration: the new test is in `tests/all-sources.txt`; the four inherited/modified files are declared
with reasons in `tests/upstream-modifications.txt` (`data/themes/default/style.css` had no entry before,
because it was unmodified upstream until this fix).

## GUI harness and the resulting state

Entry point: the track header's Actions ▸ More menu (both entries the finding names). The harness
`tests/control-shell.py` drives the shell surface end to end on the rebuilt `zene` and passes (log 20).

The form itself is rendered by the test that opens it through that menu — the driver command is
`ZENE_TEST_FORM_SHOT=<logs>/shots QT_QPA_PLATFORM=offscreen ./TrackHeaderOwnedDialogTest`, exit 0
(log 19; the variable is inert in a normal ctest run). Screenshots and their sha256 (log 22):

| image | sha256 |
|-|-|
| `shots/track-delay-form.png` — Track Delay form opened from the track header: Run and Cancel at full size | `41bf150c069e0de3c15c8b8161c6c872744a764622cc9c2575722f0d89a9f4e1` |
| `shots/insert-test-signal-form.png` — Insert Test Signal form from a sample track's header | `9e81b86731ee9b3cb860a46fec651c1ac2e0f18d3241a37d2c2f7a3ef0b977cb` |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** On the FINAL test
   file (this commit): `git apply -R fix.patch` exit 0 (`28-…log`), rebuild exit 0 (`29-…log`),
   `ctest -R '^TrackHeaderOwnedDialogTest$'` exit **8** (`30-test-final-red.log`: "Run's label does not
   fit: Run 20 px, Cancel 20 px"); then `git apply fix.patch` exit 0 (`31-…log`), rebuild exit 0
   (`32-…log`), same ctest exit **0** (`33-test-final-green.log`). The earlier cycle on the same test
   before the screenshot helper (`12`–`16`, exit 8 then 0) agrees.
2. **The test is deterministic.** No sleeps, no wall-clock assertions: the action's `triggered` handler
   builds and shows the form synchronously, one `QCoreApplication::processEvents()` lets the layout settle,
   and the widths are compared with the same `CommandForm` built in the same process with no parent
   (the seam: the dialog's parent, which is exactly what the bug depended on). The only environment input
   is `ZENE_TEST_FORM_SHOT`, which only writes a PNG.
3. **The fix is at the cause and complete.** The cause was the class-scoped selector
   `lmms--gui--TrackOperationsWidget QPushButton` (zene.qss:637 before), reaching the form because Qt
   parents a dialog to the widget it was asked from. All five selectors in `zene.qss`, all six in
   `classic/style.css` and all six in `default/style.css` are now name-scoped; no theme selects a button by
   an ancestor widget class any more; the header's gear button is named in
   `TrackOperationsWidget.cpp:115`. The sibling dialogs a header menu opens (e.g. `SampleEditorDialog`,
   parented to `menu->parentWidget()` in `ShellCommandMenus.cpp`) are cured by the same change, as is the
   `hostOf` path. No C++ behaviour other than the widget's object name changed.
4. **No collateral damage.** Colours, metrics, the gear icon and the hover/pressed/menu-indicator rules are
   unchanged for every button that had them: the same 14 px square is asserted for the header's gear in the
   new test, and the eleven tests that cover this area still pass: `CommandFormTest`,
   `AutomationLaneChildGuiTest`, `TrackGripContrastTest`, `DevicePanelTest`, `LmmsStyleTest`,
   `DesignTokensTest` and `TrackHeaderOwnedDialogTest` (7/7, log 10) plus `MainWindowTest`,
   `WcagContrastTest`, `ThemeContrastTest` and `AccessibilityWalkTest` (4/4, log 24). No save format, no
   command, no limit and no project data is touched — the diff is a theme selector scope plus one object
   name, so old projects load exactly as before.
5. **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The defect reproduces (log 05) and is fixed (log 07).

## Other findings (not fixed here)

- The finding's stated root cause ("the shared footer places Run and Cancel in a horizontal
  `QDialogButtonBox` without reserving width") is wrong; the box lays the buttons out correctly. Recorded
  above so the next sweep does not chase the footer again.
- `window.screenshot` cannot see this defect from the socket: the form is a child window of the track
  header, and no agent command opens a track header's menu, so the PNG above comes from the test that
  drives that menu in-process (driver command and exit code in the table). A future agent command that
  opens a menu entry by name would close that gap.
