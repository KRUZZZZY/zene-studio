FIXED

# gui-1202-session-b-lua-require-sibling-module-b09-4a2f1a27cf19 — the Run Script picker can appear behind the main window

## Verdict: REAL, fixed at the cause

The finding is right about the mechanism. `FileDialog` (the product's own `QFileDialog`) built the picker and
entered `exec()` without ever showing, raising or activating it: the only show was the one **inside**
`QDialog::exec()`, which happens after the dialog is already modal, and nothing asked the window system to put it
above the window it belongs to or to give it the keyboard. As found, `src/gui/modals/FileDialog.cpp` was 200 lines
with no `showEvent`, no `raise()` and no `activateWindow()`; every entry point went straight to `dialog.exec()`:

| Entry point | Before this change | Now |
| --- | --- | --- |
| File > Run Script (`src/gui/MainWindow.cpp:382` declares the entry with `controlCommand` `script.run`) | `src/gui/MainWindow.cpp:1096-1098` → `FileDialog::getOpenFileName` → `dialog.exec()` | the same call; the dialog raises itself on the show `exec()` performs |
| `FileDialog::getOpenFileName` | `src/gui/modals/FileDialog.cpp:152`, exec at `:161` | `:152` / `:161` |
| `FileDialog::getExistingDirectory` | `:138`, exec at `:146` | `:138` / `:146` |
| `FileDialog::openAudioFile` (sample editor, waveform loading) | `:177` → `exec()` | `:177` |
| callers that `exec()` a `FileDialog` themselves (File > Open Project `src/gui/MainWindow.cpp:1078-1082`, and `:2184`; `tests/reference/GigPlayer/GigPlayer.cpp:1027`, `tests/reference/Sf2Player/Sf2Player.cpp:1186`) | the same missing raise | covered by the same `showEvent`, no caller changed |

A desktop's window manager raises and focuses a dialog on its own, which is why the picker looked right in normal
use. The sweep runs Xvfb with **no window manager**, where a window is raised or focused only because a client
asks: `docs/qwen-fixes-2026-10/cluster-gui-1105-main-pop-out-the-arranger-panel.md:21-24` records that environment,
and the offscreen harness this repo's CTests run on says the same thing out loud — `This plugin does not support
raise()` (`logs/test-green-4.log`). The picker asked for nothing.

**What I could and could not reproduce here.** The reported symptom is a *stacking order*, and this box has no
window manager to produce one (no Xvfb, no xdotool — `command -v` output in `logs/probes/`; the CTests run
`QT_QPA_PLATFORM=offscreen`). I measured what the offscreen platform does with scratch programs
(`logs/probes/probe*.cpp` and their `.out`): it activates a dialog by itself as soon as it is shown, and its
platform plugin refuses `raise()` outright. So a test that compares two windows' stacking order cannot be written
here, and would be a lie if it claimed to. What the regression holds is the request the finding names — the picker
raises and activates itself **as it is shown, before it takes over** — which is the fix, on every entry point.

## The fix

`src/gui/modals/FileDialog.cpp:121-135` — `FileDialog::showEvent`, declared at `include/FileDialog.h:63`:

    void FileDialog::showEvent(QShowEvent* event)
    {
        QFileDialog::showEvent(event);
        raise();
        activateWindow();
    #ifdef LMMS_TESTING
        setProperty(kShownOnTopProperty, true);
    #endif
    }

The window is mapped by the time this event arrives, so this is the first moment a picker *can* be raised; it is
also the show `exec()` performs, so the request is made before the modal loop starts. It is the same
raise-and-activate `ClipEffectsDialog` (`src/gui/ClipEffectsDialog.cpp:138`), `SafeStartPrompt`
(`src/gui/SafeStartPrompt.cpp:103`), `PluginQuarantineDialog` (`src/gui/PluginQuarantineMenu.cpp:206`) and a dozen
other Zene windows already do, and it covers the four entry points and the three callers that `exec()` a
`FileDialog` themselves without touching any of them.

Why not "show first, then `exec()`", which is the more obvious shape: measured, it breaks the widget system's
modality bookkeeping — with a pre-show, `QApplication::activeModalWidget()` is **null while the modal dialog is
up** (`logs/probes/probe4.out`), because `QWidgetPrivate::show_helper` is what registers the modal window and it
returns early for an already-visible widget. `AafImportMenuTest`, `SlicerTSampleSwapGuiTest`,
`SampleEditorDialogTest` and `ReferenceProjectPanelTest` all answer pickers by polling `activeModalWidget()`.
The `showEvent` shape leaves that untouched (`logs/probes/probe6.out`: `activeModalWidget=QFileDialog` while the
picker waits).

The dynamic property `pickerShowOnTop` is the test seam, compiled only under `LMMS_TESTING`
(`src/gui/modals/FileDialog.cpp:44-49`), the same convention as `include/FileBrowser.h:156-173`. It exists because
the offscreen platform keeps no stacking order to read.

## The regression test

`tests/src/gui/FileDialogRaiseTest.cpp`, registered in `tests/CMakeLists.txt` (`LMMS_TESTS` + the offscreen
property line), `tests/fork-sources.txt` and `tests/all-sources.txt`. It drives the product's own entry points —
the **File > Run Script menu entry** (found by its `controlCommand` property, not the `script.run` command behind
it), and the three static helpers — and answers the pickers they open; the reported one is also rendered with the
product's own `window.screenshot`.

- `theRunScriptPickerShowsItselfOnTop` (:239) — the reported case. It triggers the File > Run Script menu entry,
  and while the picker waits asserts it is on screen, that it raised and activated itself, and (capture run) that
  the PNG `window.screenshot {window: "active"}` wrote is the picker's own size. **RED before the fix.**
- `theStaticEntryPointsShowTheirPickerOnTop` (:268, data-driven) — `getOpenFileName`, `getExistingDirectory`,
  `openAudioFile`: the sibling entry points, each the same show. Also asserts a cancelled picker answers no path.
- `answeringThePickerStillReturnsWhatItPicked` (:285) — the functional side: a picker answered with a real
  `pick-me.lua` returns that file's name and directory (normal path), and the cancel path returns nothing
  (failure path). This one passes before and after; it is the collateral-damage guard.

Test matrix: normal path (a file is picked and returned); failure/cancel (nothing returned, nothing opened);
exhaustion (the answer hook is bounded — `PickerAnswer::tick`, `:174`, stops after 2000 ticks, so a picker that
never opens fails the case instead of hanging the suite; proven by the earlier hung run below, which was fixed
rather than skipped); reconfiguration (the same show covers all four entry points, driven as four separate
cases); audio thread (nothing added — GUI-thread window calls only, no control command, no undo step, no project
or save-format change); platforms (Qt 5.15 and Qt 6: `QShowEvent`, `QWidget::raise/activateWindow`,
`QTimer::singleShot(0, qApp, …)`, `QPointer`, `QApplication::activeModalWidget`; no Qt-6-only API; the only new
include on the product side is `<QShowEvent>`).

## Evidence

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-lua-require-sibling-module-b09-4a2f1a27cf19.r1/logs`.
Commands ran from the worktree unless the directory is stated as `build/tests`.

| Step | Command | Exit | Result |
| --- | --- | --- | --- |
| configure (new test target) | `cmake --build build --target cmake_check_build_system` (`configure-2.log`) | 0 | `-- Generating done`; a plain `cmake -S . -B build` is refused by the lane guard (`configure-1.log`, exit 97) |
| build RED | `cmake --build build --target FileDialogRaiseTest -j4` (`build-red-4.log`) | 0 | the test compiles against the unfixed product (it only reads a property) |
| **RED test** | `ctest -R '^FileDialogRaiseTest$' --output-on-failure` (`test-red-3.log`) | **8** | `Totals: 2 passed, 5 failed`; all five on `'answer.facts.shownOnTop' returned FALSE` — the picker was shown without raising or activating itself |
| build GREEN | `cmake --build build --target zene FileDialogRaiseTest -j4` (`build-green-1.log`, then `build-green-4.log`) | 0 | |
| GREEN test | `ctest -R '^FileDialogRaiseTest$' --output-on-failure` (`test-green-4.log`) | **0** | `Totals: 7 passed, 0 failed` |
| capture (the GUI artifact) | `QWEN_CAPTURE_DIR=<logs>/shots ./FileDialogRaiseTest` (`test-capture-3.log`) | **0** | `Totals: 7 passed`, `shotIsThePicker` green, `shots/run-script-picker.png` written |
| **PROOF, product change written and reverted** | `git diff -- include/FileDialog.h src/gui/modals/FileDialog.cpp > <logs>/fix.patch` then `git apply -R <logs>/fix.patch` (`proof-1-steps.log`) | **0**, **0** | `fix.patch` is 74 lines; `git status --short` for those two files prints nothing afterwards |
| PROOF build (reverted product) | `cmake --build build --target zene FileDialogRaiseTest -j4` (`build-proof-red.log`) | 0 | |
| **PROOF RED (final test, unfixed product)** | `ctest -R '^FileDialogRaiseTest$' --output-on-failure` (`test-proof-red.log`) | **8** | `Totals: 2 passed, 5 failed`, every failure on `shownOnTop` |
| **PROOF restore** | `git apply <logs>/fix.patch` (`proof-2-apply.log`) | **0** | both product files `M` again |
| PROOF build (fixed product) | `cmake --build build --target zene <9 plugins> FileDialogRaiseTest <7 gui tests> -j4` (`build-proof-green.log`) | 0 | every target that includes `include/FileDialog.h` |
| **PROOF GREEN** | `QWEN_CAPTURE_DIR=<logs>/shots ./FileDialogRaiseTest` (`test-capture-green.log`, inside `proof-2-apply.log`) | **0** | `Totals: 7 passed, 0 failed` |
| header rebuild (every target that includes `include/FileDialog.h`) | `cmake --build build --target zene audiofileprocessor gigplayer patman sf2player sfzplayer slicert tripleoscillator vestige vstbase FileDialogRaiseTest SampleEditorDialogTest SlicerTSampleSwapGuiTest ReferenceProjectPanelTest AafImportMenuTest VideoClipsGuiTest NewProjectPromptTest DrumRackPanelTest -j4` (`build-header-rebuild-1.log`) | 0 | |
| family (the FileDialog users and neighbours) | from `build/tests`: `ctest -R '^(FileDialogRaiseTest\|SampleEditorDialogTest\|SlicerTSampleSwapGuiTest\|VideoClipsGuiTest\|NewProjectPromptTest\|DrumRackPanelTest)$' --timeout 120 --output-on-failure` (`test-family-2.log`) | **0** | 6/6 |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1.log`) | **0** | `RESULT: PASS`, 8/8 |

The capture, `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-lua-require-sibling-module-b09-4a2f1a27cf19.r1/logs/shots/run-script-picker.png`,
`sha256 75de3315494e9571d1d6061cf83c43f09a22c1a90eed2dc6a62148ff01ccceec`, 37012 bytes: the Run Script picker the
menu entry opened, with its `Lua scripts (*.lua)` filter, written by the product's own
`window.screenshot {window: "active"}` command from inside the picker's modal loop.

Commits on `bugs/qwen-gui-1202-session-b-lua-require-sibling-module-b09-4a2f1a27cf19`: `include/FileDialog.h`,
`src/gui/modals/FileDialog.cpp`, `tests/src/gui/FileDialogRaiseTest.cpp`, and the registration
(`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`, `tests/upstream-modifications.txt`).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   `test-proof-red.log` **EXIT=8** with the product change reverted (`fix.patch` applied in reverse,
   `proof-1-steps.log` REVERT_EXIT=0; rebuild `build-proof-red.log` exit 0) — five cases fail on
   `shownOnTop`. Restored (`proof-2-apply.log` APPLY_EXIT=0, `build-proof-green.log` exit 0):
   `test-capture-green.log` **EXIT=0**, `Totals: 7 passed`. The same pair appears earlier in the session with the
   same test (`test-red-3.log` 8 / `test-green-4.log` 0).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No sleep and no clock read anywhere; no
   non-zero timer interval is used to decide anything. The seams: the picker is found by its own
   `QEvent::Show` (`PickerAnswer::eventFilter`, `:157`) rather than by polling a platform notion of modality; the
   answer repeats on a 1 ms `QTimer` (a tick needs a running loop, and `exec()`'s is the one that runs) and stops
   the moment the picker is gone, bounded at 2000 ticks so a picker that never opens fails instead of hanging —
   `PickerAnswer::tick`, `:170`, with a re-entrancy guard `m_answering` (`:177`) because the capture turns the
   loop; the values asserted are the product's own record (`pickerShowOnTop`), `isVisible()`, the PNG's size and
   the returned file name — all injected or fixed by the fixture. The capture's activation turn
   (`captureActiveWindow`, `:106-109`) is 50 `processEvents()` turns, not a wait. No skip of any kind
   (`QSKIP`, `QEXPECT_FAIL`, …) was added. An interrupted run is on record as the reason for the bound, not as a
   skip: `test-direct-hang.log` shows the earlier version hanging on the last case, which was fixed (re-entrancy
   guard + the activation turn moved into the capture).
3. **"The fix is at the cause and complete: every caller and sibling checked."** The cause is that no code path
   ever asked the window system for the raise: one `showEvent` on the class fixes all four entry points
   (`getOpenFileName`, `getExistingDirectory`, `openAudioFile`, `openWaveformFile`) *and* the three callers that
   `exec()` a `FileDialog` themselves (`src/gui/MainWindow.cpp:1078-1082`, `:2184`,
   `tests/reference/GigPlayer/GigPlayer.cpp:1027`, `tests/reference/Sf2Player/Sf2Player.cpp:1186`) without a
   single call-site change. Every file that includes the header was rebuilt (`build-header-rebuild-1.log`: `zene`,
   the nine plugins that include it, the eight tests). No declaration/definition mismatch: the header declares
   `showEvent`, the `.cpp` defines it, and `<QShowEvent>` is included there only.
4. **"No collateral damage."** No project, save, or file format is touched: the change is two GUI calls in a show
   handler plus a test-build property. No limit or check was added, so nothing can reject a caller. The modality
   bookkeeping is deliberately unchanged — the `show()`-before-`exec()` shape was measured and rejected because it
   makes `QApplication::activeModalWidget()` null while the picker is up (`logs/probes/probe4.out`), which four
   existing tests rely on. The FileDialog users are green (`test-family-2.log`, 6/6) and `SampleEditorDialogTest`
   (the single-file chooser regression from `new-p10-135`) still passes.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."** Not claimed:
   REAL and fixed, with the file:line cause above.

## Other findings

- `AafImportMenuTest` and `ReferenceProjectPanelTest` hang on this box, both at the case that answers a file
  picker (`aCancelledDialogRunsNothingAndAChosenFileIsImported`,
  `theButtonsOpenAndCloseTheReference`). Their answer helpers give the dialog one second
  (`tests/src/gui/AafImportMenuTest.cpp:52-56`, `tests/src/gui/ReferenceProjectPanelTest.cpp:438-447`: 10 ms ×
  100 retries) and then stop, after which `exec()` waits for a click nobody makes until the harness aborts the
  run. Neither is this change: `AafImportMenuTest` times out the same way with the product change **reverted**
  (`test-proof-red-aaf.log`, `1/1 Test #581 … ***Timeout 90.10 sec`), and both drive a plain
  `QFileDialog::getOpenFileName` (`src/gui/AafImportMenu.cpp:51`, `src/gui/ReferenceProjectPanel.cpp:161`), a
  class this change does not modify. `ReferenceProjectPanelTest` passed in the first family run of this session
  (`test-family-1.log`, `Passed 3.09 sec`) and hung twice afterwards with the same binary and a load average of
  4.5-9 (`test-refpanel-alone-1.log`, `test-refpanel-alone-2.log`), i.e. the one-second window is too tight for a
  loaded machine. Not fixed here: it is a pre-existing test defect in inherited tests, outside this job's scope.
- The same shape exists in plain `QFileDialog` call sites the finding did not name (`src/gui/AafImportMenu.cpp:51`,
  `src/gui/LivecodePanel.cpp:166`, `src/gui/SessionTuningMenu.cpp:53`, `src/gui/TrackRenderMenu.cpp:213`,
  `src/gui/RenderRangeMenu.cpp:78`, `src/gui/CommandFormFields.cpp:272-275`, `src/gui/PluginQuarantineMenu.cpp:58`).
  They are upstream `QFileDialog` statics, not this product's `FileDialog`, and changing them is scope creep here;
  noted for the sweep to judge.
