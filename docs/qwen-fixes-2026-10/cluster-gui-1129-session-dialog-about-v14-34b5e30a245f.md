FIXED

# gui-1129-session-dialog-about-v14-34b5e30a245f — the About dialog clips the version and build line

## Decision and evidence

REAL. On this branch the About dialog's version label is a plain single-line `QLabel`
(`src/gui/modals/about_dialog.ui:48`, no `wordWrap`, no size policy), and
`AboutDialog` fills it with `Version %1 (%2/%3, Qt %4, %5).` where `%5` is
`LMMS_BUILDCONF_COMPILER_VERSION` (`src/gui/modals/AboutDialog.cpp:44-49`;
`include/versioninfo.h:10` makes that `"GCC " __VERSION__`, i.e. `GCC 16.2.1 20260810`).
The dialog is 504x286 by design (`about_dialog.ui:5-22`), the icon row leaves the label
412 px, and the text is 476 px wide — measured on this build, with the geometry probe that
ran in `test-2-probe.log` (EXIT 0):

```
dialog=504x286 version.geom=81,46 412x29  wordWrap=0
text='Version 0.4.0-alpha.8987+34b5e30 (Linux/x86_64, Qt 6.12.0, GCC 16.2.1 20260810).'
     advance=476
sizeHint=477x15 minimumSizeHint=477x15 layoutMin=569x282
```

A single-line `QLabel` reports its whole text as its *minimum* width (477 px), so the
dialog's layout minimum (569 px) is wider than the dialog (504 px): the layout is
over-constrained and everything past the right edge is cut — nothing wraps, nothing scrolls.
Reproduced against the real binary over the control socket
(`gui-1-before.log`, EXIT 0): `about-before.png`, 504x286, the line ends mid-sentence at
`... GCC 16.2.1` with the closing `20260810).` outside the dialog.

## Fix (12 added lines, `src/gui/modals/about_dialog.ui` only)

1. `versionLabel`: `wordWrap` true — the long build string can be laid out in more than one line.
2. `versionLabel`: horizontal size policy `Expanding` — the label, not the row's spacer, takes
   the free width of the icon row (412 px).
3. `horizontalSpacer`: `sizeType` `Fixed` — it keeps its 0 px size hint and no longer absorbs
   the free width.

Nothing else changes: the dialog keeps its 504x286 design size, every string and every
constructor argument stays as it was, `AboutDialog.cpp` is untouched, no command, no undo
entry, no audio-path code.

First attempt, rejected by measurement: `wordWrap` alone collapsed the label to the widest
word — 123x75 px, a five-line column inside the icon row — because the expanding spacer still
took the row's free width (`test-6-probe-cfg.log`, CFG `baseline`). The same probe measured the
chosen layout as CFG `expanding`: label 412x30 (two lines), dialog layout minimum 297x282
inside the dialog's 504x286 - the rendered result is `about-final.png`. The first attempt also
pumped events unboundedly in the test (`test-4b-green-direct.log`, EXIT 124); the probe then used
bounded waits, and the final test pumps no events at all.

## Regression test — `tests/src/gui/HelpAccessTest.cpp:611-658`

`HelpAccessTest::theAboutDialogShowsTheWholeVersionAndBuildLine`

* finds the real Help menu action that declares `app.about` (the `controlCommand` property
  `declares()` sets, `src/gui/MainWindow.cpp:131-138` and `:552-553`), requires it enabled and
  `trigger()`s it — the menu path, not the handler;
* finds the About window it opened by its `versionLabel` child (`:646-658`);
* asserts that the label's `minimumSizeHint` width fits the width the layout gives it
  (`:634-637`: a widget given less than its minimum is the clipped layout), and that the whole
  text — wrapped when `wordWrap` is on — fits the label's contents rect (`:638-641`).

Deterministic: no timers, sleeps or clock values; the seams are the real menu action, the
label's own geometry and `QFontMetrics` of its own text. No skip, no expected failure.

## Commands and results

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-dialog-about-v14-34b5e30a245f.r1/logs/`.
Builds run `CCACHE_DISABLE=1` (ccache cannot write its temp dir under the write-jail) from the
worktree; ctest runs from `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| GUI harness, before the fix | `cd tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=$PWD python3 …/about-shot.py ../build/zene …/about-before.png` | `gui-1-before.log` | 0 |
| geometry probe build/run | `cmake --build build --target HelpAccessTest -j4` / `QT_QPA_PLATFORM=offscreen ./HelpAccessTest probeAboutGeometry` | `build-1-probe.log` / `test-2-probe.log` | 0 / 0 |
| RED (first, unfixed source) | `cmake --build build --target HelpAccessTest -j4` / `ctest -R '^HelpAccessTest$' --output-on-failure` | `build-2-red.log` / `test-3-red.log` | 0 / 8 |
| candidate layouts measured | `QT_QPA_PLATFORM=offscreen ./HelpAccessTest theHelpAndATourOpenFromTheirCommands probeAboutLayoutConfigs` | `test-6-probe-cfg.log` | 0 |
| fix applied, rebuilt | `cmake --build build --target zene HelpAccessTest -j4` | `build-9-final-green.log` | 0 |
| GREEN | `ctest -R '^HelpAccessTest$' --output-on-failure` | `test-11-final-GREEN.log` (1/1 passed, 100%) | 0 |
| 4b save + revert the product patch | `git diff -- src/gui/modals/about_dialog.ui > …/fix.patch` / `git apply -R …/fix.patch` | — | 0 / 0 |
| 4b rebuild + run (RED) | `cmake --build build --target HelpAccessTest -j4` / `ctest -R '^HelpAccessTest$' --output-on-failure` | `build-10-final-revert.log` / `test-12-final-RED.log` | 0 / 8 |
| 4b reapply | `git apply …/fix.patch` | — | 0 |
| 4b rebuild + run (GREEN) | `cmake --build build --target zene HelpAccessTest -j4` / `ctest -R '^HelpAccessTest$' --output-on-failure` | `build-11-final-reapply.log` / `test-13-final-GREEN.log` (1/1 passed, 100%) | 0 / 0 |
| GUI harness, after the fix | `cd tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=$PWD python3 …/about-shot.py ../build/zene …/about-final.png` | `gui-3-final.log` | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=…/gates-final python3 …/feature_check.py <worktree>` | `gates-2.log` | 0 |

RED message (`test-12-final-RED.log`):

```
FAIL!  : HelpAccessTest::theAboutDialogShowsTheWholeVersionAndBuildLine()
 'version->minimumSizeHint().width() <= have.width()' returned FALSE.
 (the version line cannot shrink to the 412 px the dialog gives it (its minimum width is 477 px),
  so it is cut off at the dialog's right edge)
Totals: 23 passed, 1 failed, 0 skipped, 0 blacklisted
```

## GUI harness and screenshot

The changed GUI entry point is Help > About (`app.about`), which both the menu
(`src/gui/MainWindow.cpp:552-553` → `MainWindow::aboutLMMS`, `:1252-1255`) and the control
surface (`src/gui/ControlCommandsShell.cpp:164-171`) open. Driven through the real harness,
off the real binary, over its control socket:

```
cd <worktree>/tests && QT_QPA_PLATFORM=offscreen PYTHONPATH=$PWD \
  python3 …/logs/about-shot.py ../build/zene …/logs/about-final.png      # EXIT 0
  app.about -> {'shown': True}
  window.screenshot active -> {'width': 504, 'height': 286, 'path': …/about-final.png}
  sha256 4a67c8cb33d2c25b977df88ab9b80406cb4ae4c35fa841e442405972d570b387
```

* `about-final.png` — 504x286, the version line now on two lines and complete:
  `Version 0.4.0-alpha.8987+34b5e30 (Linux/x86_64, Qt 6.12.0, GCC 16.2.1` /
  `20260810).` The tabs, the tagline, the link and the Close button are where they were.
  `sha256 4a67c8cb33d2c25b977df88ab9b80406cb4ae4c35fa841e442405972d570b387`
* `about-before.png` — the same driver on the unfixed build: the same line is cut at the right
  edge after `GCC 16.2.1`.
  `sha256 e3e8f234529e81ef0f5be831592be428c5759c8f89961e45d1a61d3219325dab`

The dialog stays 504x286 in both images; only the label's own geometry changed.

## Gates

`gates-2.log`, EXIT 0, on the tree that was committed:

```
PASS  fork-sources            PASS  no-tautology
PASS  all-sources-reproduce   PASS  doc-figures
PASS  no-upstream-regression  PASS  complexity      (no new item in your files)
PASS  check-namespace         PASS  file-length     (no new item in your files)
RESULT: PASS
```

`src/gui/modals/about_dialog.ui` is inherited code and is already in
`tests/upstream-modifications.txt`; this change appends its own reason to that entry (`:1034`).
The tests are under `tests/` and need no registration; no product file is new.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  `src/gui/modals/about_dialog.ui` only (`git apply -R`, EXIT 0), rebuilt (`build-10-final-revert.log`,
  EXIT 0), ran `ctest -R '^HelpAccessTest$'` → EXIT 8, `test-12-final-RED.log`, the failure at
  `HelpAccessTest.cpp:634` quoted above. Reapplied (`git apply`, EXIT 0), rebuilt
  (`build-11-final-reapply.log`, EXIT 0), ran it again → EXIT 0 (`test-13-final-GREEN.log`:
  `1/1 Test #649: HelpAccessTest ... Passed`, `100% tests passed out of 1`).
* **Deterministic.** No wall-clock timing, no sleeps, no injected clocks, no skip or
  `QEXPECT_FAIL`: the test triggers the real Help > About action (synchronous `QAction::trigger()`)
  and reads the geometry and `QFontMetrics` the widget itself has. The temporary probes that used
  `qWait` were removed before the final test (`test-11…test-13` run the final file).
* **Fix at the cause, callers and siblings checked.** Cause: a single-line label whose minimum
  width is its whole text inside a fixed 504 px dialog (measured 477 vs 412; layout minimum 569 >
  504). The label now wraps at the 412 px the icon row gives it. `about_dialog.ui` is built only
  into `AboutDialog` (`src/gui/CMakeLists.txt:371`), which has ONE construction site
  (`src/gui/ControlCommandsShell.cpp:167`) reached from the Help menu and from the socket alike. Siblings in the same dialog that carry
  variable-length text (`label_2`, `copyrightLabel`, `label_4`) already had `wordWrap`. The
  version format string and its four arguments are unchanged; no other UI string changed.
* **No collateral damage.** Only three `.ui` properties changed; the dialog keeps 504x286 (measured
  in `about-final.png` and `test-6-probe-cfg.log`), so layout, tabs, strings and the entry
  point are as before. No project, config or save format is touched, no limit or check was added,
  no command and no undo entry, and nothing on the audio path. The other 23 cases of
  `HelpAccessTest` pass in the same run: ctest reports `1/1 Test #649: HelpAccessTest ... Passed`,
  `100% tests passed out of 1` (`test-13-final-GREEN.log`).
* **Not an ALREADY-FIXED or FALSE-POSITIVE verdict:** n/a (verdict FIXED).

## Other findings

* An unbounded `QCoreApplication::processEvents()` in a widget test can spin for minutes when a
  dialog's layout keeps posting events; it cost one 300 s ctest timeout here
  (`test-4b-green-direct.log`, EXIT 124). Not a product defect and not fixed here — the final test
  pumps no events — but a test that pumps unboundedly can hang rather than fail.
* `tests/src/gui/HelpAccessTest.cpp` includes `<QTabWidget>` twice (pre-existing, `:49` and
  `:51`); left untouched.
