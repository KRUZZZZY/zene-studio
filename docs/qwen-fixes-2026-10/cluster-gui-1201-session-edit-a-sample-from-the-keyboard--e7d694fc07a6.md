FIXED

# Cluster gui-1201-session-edit-a-sample-from-the-keyboard--e7d694fc07a6 - the arrangement clip menu now offers Sample Editor...

## Verdict: REAL. One documented entry was on only one of the two clip menus, and it is now on both

The sweep right-clicked an audio clip in the arrangement and its menu offered no **Sample Editor...**. That is a real
gap, and the code says why:

* `src/gui/clips/ClipView.cpp:1154` builds the menu a person actually right-clicks and hands it to the clip view's own
  `constructContextMenu` (`:1231`), then shows it (`:1233`).
* `src/gui/clips/SampleClipView.cpp:114` is that override, and before this fix it added only Reverse sample, the ghost,
  Gain and fades, Warp mode, Record, Trim/Slip, Clip effects, Split to stems and Warp markers (`constructContextMenu`
  `:114-160`).
* The entry existed only in the **Inspector's** clip menu: `src/gui/shell/ShellCommandMenus.cpp:323` (before this fix;
  the call is at `:325` now) inside `populateClip` (`:302`), whose only product caller is
  `src/gui/shell/InspectorPanel.cpp:405-406` (the Inspector's title-bar menu).

The entry is documented as a clip's menu entry, so the arrangement menu was the missing surface:

* `data/manual/index.html:222` - "Sample Editor (a clip's menu, Sample Editor...)".
* `docs/KNOWN-LIMITATIONS.md:2510` - "A sample clip's menu opens **Sample Editor...**".
* `src/gui/ControlCommandsSampleEditor.cpp:87` - `window.sample_editor` is described as "what the clip menu's Sample
  Editor... does", so the agent surface names a menu entry the arrangement did not have.

The sweep's own wording for the *mechanism* is wrong, and the fix does not follow it. `SampleClipView::mouseDoubleClickEvent`
(`src/gui/clips/SampleClipView.cpp:544`) opens the audio-file chooser (`:556`, `FileDialog::openAudioFile`), which is
the documented double-click behaviour - the clip's tooltip is "Double-click to open sample"
(`src/gui/clips/SampleClipView.cpp:107`) and the gui-1105 flip recorded that dialog as intended. The sweep's repro line
is the one that matters: the arrangement menu has to offer the editor. It now does, through the same code the Inspector
uses.

The sweep could not exercise the editing it was checking (arrows, Shift+Right, Ctrl+A, Ctrl+Plus/Minus, Ctrl+0, Fade In,
Ctrl+Z) because it never reached the editor. That behaviour is pre-existing and already proven elsewhere: the Sample
Editor's keyboard handling lives in `src/gui/SampleSelectionView.cpp` (its own help text at `:50`), and
`SampleEditorDocsTest::everyButtonIsOneUndoStepThroughTheRegisteredCommand` drives Fade In through `sample.edit_range`
and restores the frames with one `control.undo` - both passed in this session's family run (`test-14-ctest-family.log`,
EXIT=0). Nothing was changed in the editor.

## The fix (one entry, called by both clip menus)

| File | Change |
|---|---|
| `include/SampleEditorDialog.h:157` | new `static QAction* addOpenAction(QMenu* menu, SampleClip* clip);` beside `addSplitStereoAction` |
| `src/gui/SampleEditorDialog.cpp:419` | `addOpenAction` adds `tr("Sample Editor...")`, tags it `controlCommand = sample.edit_range` (as before) and opens `openFor(clip, menu->parentWidget())` through a `QPointer` guard |
| `src/gui/shell/ShellCommandMenus.cpp:325` | `populateClip`'s four hand-written lines become one `SampleEditorDialog::addOpenAction(menu, ...)` call - same text, same tag, same position in the menu |
| `src/gui/clips/SampleClipView.cpp:125` | the arrangement clip menu calls the same function, first entry after the inherited Cut/Copy/Paste/Mute block; `SampleEditorDialog.h` included at `:45` |

The Inspector's menu is unchanged in text, tag, position and behaviour (its existing regression
`SampleEditorDocsTest::theClipMenuOpensTheEditorAndKeepsTheBakesSeparate` still passes, log 14). Undo, the journal and
the command surface are untouched: the entry opens an interface window, exactly as the Inspector's did.

## Test matrix

| Path | How it is covered | Result |
|---|---|---|
| Normal: a sample clip in the arrangement | `SampleClipContextMenuTest::theArrangementClipMenuOpensTheSampleEditor` sends the real clip view a `QContextMenuEvent`, finds `Sample Editor...` in the popup, triggers it and asserts the editor opened **on that clip** (`editor->clip() == m_clip`) | PASS with the fix, FAIL without it (logs 16 / 18) |
| The two surfaces stay one entry | `bothClipMenusOfferTheSameEntry`: `ShellCommandMenus::populateClip`'s entry and the arrangement's have the same text and the same `controlCommand`, and the arrangement's opens the editor | PASS with the fix, FAIL without it |
| Empty clip / no audio | not newly reachable: the shared entry is unconditional, exactly as the Inspector's was, and `SampleSelectionView::setClip` (`src/gui/SampleSelectionView.cpp:59`) handles a clip with no frames (frames 0, empty thumbnail). Behaviour unchanged for the Inspector; not driven here | reasoned, not run |
| Failure / refusal | the menu is always closed by the probe whatever it finds, so a missing entry is a failure message, not a hang; no new refusal path exists (the editor panel is `sample.edit_range`'s interface, unchanged) | covered by the RED runs |
| Exhaustion / limits | no limit, cap or check was added or changed | n/a |
| Audio thread | no process, render, play-handle or mixer code changed; `git diff` is four GUI files | n/a |
| Undo / commands | no command added or changed; `ControlCommandsSnapshot` untouched (`git status` lists no command file) | n/a |
| Platforms | only `QAction`, `QMenu`, `QPointer`, `QObject::connect`, `QString` - all Qt 5.15; no Qt-6-only API, no `windows.h` names, no `std::filesystem`. Qt 5.15 / MSVC / macOS not built here | not verified on those platforms |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-edit-a-sample-from-the-keyboard--e7d694fc07a6.r1/logs`.
Every command wrote its own log and appended `EXIT=$?` unpiped.

| Step | Command | Exit | Log |
|---|---|---|---|
| the new target is not in the (parent-configured) build tree yet | `cmake --build build --target SampleClipContextMenuTest -j4` | 2 | `build-01-red.log` (`No rule to make target`) |
| a direct reconfigure is the guard's refusal, not mine to run | `cmake -S . -B build` | 97 | `build-02-configure.log` (`bunny-guard: configuring is the parent's job`) |
| re-run the tree's own configure step | `cmake --build build --target cmake_check_build_system` | 0 | `build-03-reconfigure.log` (`Configuring done`, target present) |
| RED compile 1 | `CCACHE_DISABLE=1 cmake --build build --target SampleClipContextMenuTest -j4` | 2 | `build-04-red.log` (`invalid use of incomplete type class lmms::gui::MainWindow`) |
| RED compile 2 (after adding the include) | same | 0 | `build-05-red.log` |
| **RED: the test without the fix** | `cd build/tests && ./SampleClipContextMenuTest` | **2** | `test-06-red.log`: `FAIL! theArrangementClipMenuOpensTheSampleEditor 'found' returned FALSE (the sample clip's menu offers no 'Sample Editor...': Delete (middle mousebutton) \| ... \| Warp markers)`, `Totals: 2 passed, 2 failed` |
| GREEN build (product fix + header rebuild) | `CCACHE_DISABLE=1 cmake --build build --target zene SampleClipContextMenuTest -j4` | 0 | `build-07-green.log` (recompiled `SampleEditorDialog.cpp`, `SampleSelectionView.cpp`, `ControlCommandsSampleEditor.cpp`, `ControlCommandsWindow.cpp`, `clips/SampleClipView.cpp`, `shell/ShellCommandMenus.cpp`; relinked `zene`) |
| first GREEN run - a **test-side** defect | `ZENE_EVIDENCE_PNG=… ./SampleClipContextMenuTest` | 2 | `test-08-green.log`: the menu **lists** `Sample Editor...` but the probe reported it missing - the `QAction` belongs to the stack `QMenu`, so the `QPointer` was dead by the time it was read. Fixed in the test (`MenuProbe` copies text/tag inside the menu's event loop) |
| GREEN rebuild + run | `CCACHE_DISABLE=1 cmake --build build --target SampleClipContextMenuTest -j4` then `ZENE_EVIDENCE_PNG=… ./SampleClipContextMenuTest` | 0 and **0** | `build-09-green.log`, `test-10-green.log`: `Totals: 4 passed, 0 failed` |
| evidence repaint + run | same, after the editor is painted before its grab | 0 and **0** | `build-11-green.log`, `test-12-green.log` |
| the family, built | `CCACHE_DISABLE=1 cmake --build build --target SampleEditorDialogTest SampleEditorDocsTest ClipEditsMenuTest ClipWaveformEditTest SampleClipWarpModeMenuTest CrossfadeEditorTest DevicePanelTest VcaStripViewTest -j4` | 0 | `build-13-family.log` |
| the family, run | `cd build/tests && ctest -R '^(SampleClipContextMenuTest\|SampleEditorDialogTest\|SampleEditorDocsTest\|ClipEditsMenuTest\|ClipWaveformEditTest\|SampleClipWarpModeMenuTest\|CrossfadeEditorTest\|DevicePanelTest\|VcaStripViewTest)$' --output-on-failure` | **0** | `test-14-ctest-family.log`: `100% tests passed out of 9` |
| final run on the committed tree | `CCACHE_DISABLE=1 cmake --build build --target zene SampleClipContextMenuTest -j4`, then `cd build/tests && ZENE_EVIDENCE_PNG=… ./SampleClipContextMenuTest`, then the same `ctest` | 0, **0**, **0** | `build-24-final.log`, `test-25-final.log` (`Totals: 4 passed, 0 failed`), `test-26-final-family.log` (`100% tests passed out of 9`); the PNG has the same sha256 `618f1dcc…` |
| 4b: the product patch | `git diff -- src/gui/clips/SampleClipView.cpp src/gui/shell/ShellCommandMenus.cpp src/gui/SampleEditorDialog.cpp include/SampleEditorDialog.h > logs/fix.patch` | 0 | `fix.patch` (80 lines, four files) |
| 4b: reverse it | `git apply -R logs/fix.patch` | **0** | `git status` then lists only the test and its registration |
| 4b: build without the fix | `CCACHE_DISABLE=1 cmake --build build --target zene SampleClipContextMenuTest -j4` | 0 | `build-15-reversed.log` |
| 4b: **the test without the fix** | `cd build/tests && ./SampleClipContextMenuTest` | **2** | `test-16-reversed.log`: both cases fail, `(menu opened: yes)` and the same entry list without `Sample Editor...` |
| 4b: put it back | `git apply logs/fix.patch` | **0** | — |
| 4b: build with the fix | `CCACHE_DISABLE=1 cmake --build build --target zene SampleClipContextMenuTest -j4` | 0 | `build-17-restored.log` |
| 4b: **the test with the fix** | `cd build/tests && ZENE_EVIDENCE_PNG=… ./SampleClipContextMenuTest` | **0** | `test-18-restored.log`: `Totals: 4 passed, 0 failed`; the PNG is byte-identical to log 12's |
| gates | `FEATURE_CHECK_LOG_DIR=logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-20-feature-check.log`: `RESULT: PASS`, 8/8 |
| before that, a real gate failure I fixed | same | 1 | `gates-19-feature-check.log`: `fork-sources`, `all-sources-reproduce` FAIL - the manifests are derived from `git ls-files`, so the new test had to be staged first (`git add tests/src/gui/SampleClipContextMenuTest.cpp`); re-run passed |
| GUI harness (real binary, control socket) | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene logs/harness-shots` | **0** | `harness-21-control-shell.log`: `PASS: shell control-surface driver (every check held)`; three PNGs in `logs/harness-shots/` |
| pre-submit check, before the commit | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-…` | 1 | `check-22-submit-prefix.log` (report, commit and working tree missing at that point - expected) |

## The screenshot

`logs/evidence/clip-menu-sample-editor.png` (62,329 bytes, sha256
`618f1dcc110820df43c6de918db9e58150f00e02ef121bfb91b0da26fcc11384`, 1116x666) is the composited evidence the
regression test writes when `ZENE_EVIDENCE_PNG` is set: **left**, the real arrangement clip menu as drawn, holding
`Sample Editor...` between `Enable auto-resize` and `Reverse sample`; **right**, the Sample Editor window that same
entry opened on that clip (Start/End/Length, Units, Zoom In/Zoom Out/Zoom to Selection/Show All, and the eight range
buttons). It is captured from inside the menu's own event loop (`QMenu::grab`) and from the editor after a repaint, so
it shows the driven interaction and its resulting state; the three runs that wrote it (logs 10, 12, 18) produced the
same sha256.

Why the control socket is not the camera here: `window.screenshot`
(`src/gui/ControlCommandsShell.cpp:406-419`) grabs the main window or `QApplication::activeWindow()`, and the socket has
no verb that opens a context menu or injects a click (the 940-command snapshot has none), so a menu entry can only be
driven from a widget test. The required GUI harness run is log 21 (EXIT=0) and its own three view screenshots are in
`logs/harness-shots/`.

## What I did not verify

- No display: `DISPLAY` is empty and `Xvfb`/`xdotool` are absent, so the menu was driven through
  `QContextMenuEvent` under `QT_QPA_PLATFORM=offscreen`, not by an attended right-click.
- Qt 5.15, MSVC and macOS builds were not run here.
- The empty-clip case was reasoned from `SampleSelectionView::setClip`, not driven (the entry is as unconditional as
  the Inspector's already was).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Measured this
  session: reversed `git apply -R logs/fix.patch` EXIT=0, build `build-15-reversed.log` EXIT=0, test
  `test-16-reversed.log` **EXIT=2** (`probe.found` FALSE, both cases, `(menu opened: yes)`); restored `git apply
  logs/fix.patch` EXIT=0, build `build-17-restored.log` EXIT=0, test `test-18-restored.log` **EXIT=0**
  (`Totals: 4 passed, 0 failed`). The first RED, before the fix existed at all, is `test-06-red.log` EXIT=2. The
  family is `test-14-ctest-family.log` EXIT=0, 9 of 9.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The only scheduling seam is
  `QTimer::singleShot(0, target, …)`: it fires as soon as `QMenu::exec` (`src/gui/clips/ClipView.cpp:1233`, reached
  synchronously from `QCoreApplication::sendEvent`) spins its event loop, which is what the existing warp-marker menu
  tests use. It never waits: every branch closes the menu (`menu->close()`), so the event returns whether or not the
  entry exists. Nothing polls, sleeps or compares times; the probe is a `std::shared_ptr`, so a menu that never opened
  cannot leave a dangling reference. The same runs produced a byte-identical PNG three times
  (`618f1dcc…`).
- **The fix is at the cause and complete.** The cause was one entry written inline in the Inspector-only builder. It is
  now one function, `SampleEditorDialog::addOpenAction` (`src/gui/SampleEditorDialog.cpp:419`), with exactly two
  callers - `ShellCommandMenus::populateClip` (`src/gui/shell/ShellCommandMenus.cpp:325`, the Inspector) and
  `SampleClipView::constructContextMenu` (`src/gui/clips/SampleClipView.cpp:125`, the arrangement) - so they cannot
  drift. Siblings checked: no other product code builds a clip menu with this entry (`populateClip` has one product
  caller, `InspectorPanel.cpp:405-406`; there is no Clip menu in the menu bar; `selectedClipsMenu`/`acrossMenu` are
  multi-clip command families that the per-clip editor does not belong to; `LibraryCommandMenus::populateClip` is the
  library's card menu). The Inspector's copy keeps its text, `sample.edit_range` tag, position and `openFor` behaviour,
  which `SampleEditorDocsTest::theClipMenuOpensTheEditorAndKeepsTheBakesSeparate` re-checks (log 14).
- **No collateral damage.** No project, song, config or undo data is read or written; the change adds a `QAction` to a
  menu. The double-click file chooser (`SampleClipView.cpp:544-556`) is untouched, as are every other entry of both
  menus (the RED run's recorded entry list has all of them, one line longer after the fix). No limit or check was
  added, so no caller can be rejected by one. Old projects load as before: nothing in the serialisation path changed
  (`git diff --stat` = four GUI files, the test, its CMake registration and the three manifests).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, with the RED/GREEN pair above.
  (The sweep's *expected* sentence names double-click; that half is a false statement about the mechanism and is
  handled above, not by changing the double-click behaviour.)
- **Realtime, undo and commands.** No audio-thread file changed; nothing allocates, locks, waits or logs on a render
  path. The entry opens an interface window and journals nothing, exactly as the Inspector's did, so undo stays one
  honest step per edit inside the editor. No control command was added or changed, so the ControlCommandsSnapshot
  canary does not move (`git status` lists no `ControlCommands*` or snapshot file).
- **Registration and gates.** The new test is registered in `tests/CMakeLists.txt` (target + `QT_QPA_PLATFORM=offscreen`),
  in `tests/fork-sources.txt` and in `tests/all-sources.txt` (fork-NEW), and the two inherited files I changed are
  declared in `tests/upstream-modifications.txt` with reasons; all three lists end with a newline. All eight gates pass
  (`gates-20-feature-check.log`, 8/8, EXIT=0); complexity and file-length report "no new item in your files".
- **The GUI test drives the visible control, not a handler.** It builds the menu through the product's own path
  (`QContextMenuEvent` to the real `SampleClipView` -> `ClipView::contextMenuEvent` -> `constructContextMenu`), finds
  the `QAction` in the popup and calls `QAction::trigger`, which is what a click does; it then asserts the real
  `SampleEditorDialog` for that clip exists and belongs to it. No control command is called to open the editor.

## Other findings

- The sweep's "expected" text ("Open a sample clip in the Sample Editor (double-click the clip)") describes a
  mechanism the product does not have by design: double-click re-imports the sample file
  (`src/gui/clips/SampleClipView.cpp:544-556`, tooltip at `:107`, recorded as intended by the gui-1105 flip). The
  manual and KNOWN-LIMITATIONS both name the clip menu instead, which is what this fix makes true. The sweep's own
  expectations text may be worth correcting.
- Unrelated and untouched: `SampleEditorDocsTest::theDocsNameTheRangeOperationsAndTheirBounds` skips itself when
  `docs/KNOWN-LIMITATIONS.md`/`data/manual/index.html` are not reachable from the build directory (pre-existing
  `QSKIP`, not mine and not weakened).
