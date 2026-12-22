FIXED

# Cluster gui-1201-session-transport-space-d-trn5-e7d694fc07a6

Space did not toggle the transport while the Note Editor's note area had the keyboard. The finding is
REAL, and the fix is in the window's Space handler, at the cause the sweep named.

## What the code did

- `src/gui/MainWindow.cpp:1829` `MainWindow::keyPressEvent` is the only Space route for the shell: the
  note editor, the mixer, the devices, the automation and the pattern editor are panels of this window,
  so an unhandled Space propagates to it (`NoteCanvas::keyPressEvent` ignores it,
  `NoteEditor::keyPressEvent` falls through to `QWidget::keyPressEvent`).
- The Space case tested `Editor::lastPlayedEditor() != nullptr` (`src/gui/MainWindow.cpp:1836-1841`
  before the change) and did nothing otherwise. That pointer is set only by
  `Editor::togglePlayStop()` / `Editor::togglePause()` (`src/gui/editors/Editor.cpp:73`, `:82`), i.e.
  only by an editor window (`include/Editor.h:54`).
- The header's Play button never goes through an `Editor`: `src/gui/shell/ShellChrome.cpp:228` runs
  `transport.play` through `dispatchShellCommand`, and that command is
  `song->playSong()` (`src/core/ControlCommandsTransport.cpp:130`). So after Play from the header,
  `lastPlayedEditor()` is still null and Space did nothing at all - playback ran on and only the Stop
  button (`transport.stop`, `src/core/ControlCommandsTransport.cpp:192`) ended it. That is exactly the
  sweep's observation, and the arranger "worked" only because an editor had played by then.

## The fix

- `src/gui/MainWindow.cpp:168` `toggleShellTransport(bool pauseKey)` (file-local): the transport toggle
  for a Space press that no editor owns. It dispatches the header's own `transport.stop` /
  `transport.play`, so the key and the button are one implementation (the same rule
  `src/gui/PerformView.cpp:494` already follows for Perform's Space).
- `src/gui/MainWindow.cpp:1850` the Space case calls it when `lastPlayedEditor()` is null; the editor
  branch is untouched. Shift+Space still pauses, and a paused transport is resumed (as
  `SongEditorWindow::play()` resumes it at `src/gui/editors/SongEditor.cpp:1145`) rather than restarted
  from the play-start position.
- `src/gui/MainWindow.cpp:114` adds `#include "Song.h"` (the handler now reads `Song::isPlaying()` and
  `Song::playMode()`; `Engine.h` only forward-declares `Song`).

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | header Play button clicked (the sweep's route), Note Editor note area focused, Space: the song stops and the header Play button un-checks; a second Space starts it again | `spaceTogglesTransportWithTheNoteEditorFocused` |
| same handler, other focus | the arranger and every other panel are the same `MainWindow::keyPressEvent` path (`SongEditor::keyPressEvent` ignores Space, `src/gui/editors/SongEditor.cpp:421`) | covered by the same fix; the arranger's own route is unchanged |
| editor route | `lastPlayedEditor() != nullptr` still goes through `Editor::togglePause/togglePlayStop` | `TrackFolderMenuTest::autoRepeatSpaceDoesNotRetogglePlayback`, `SampleEditorDialogTest::lastPlayedEditorClearsWhenDestroyed` |
| auto-repeat | Space held down does not retoggle: the guard is still the first statement of the case | `TrackFolderMenuTest::autoRepeatSpaceDoesNotRetogglePlayback` |
| refusal | `transport.play` declares `requires: device`; with no usable device the key now shows the same typed refusal in the status bar as clicking Play (previously nothing happened) | not exercised: this box opens its audio device (`AudioOutputNoticeTest` asserts the same), so no case was written for it |
| exhaustion | no collection, budget or limit in this change | n/a |
| reconfiguration | nothing persisted; the key reads live `Song` state only | n/a |
| audio thread | GUI-thread key handling only; `toggleShellTransport` allocates nothing beyond the `QStringLiteral` command ids the header buttons already build, and no process/render/mixer code is touched | stated, not runtime-measured |
| platforms | Qt 5.15 + Qt 6: `Song::isPlaying/playMode`, `dispatchShellCommand`, `QToolButton::isChecked`, `QTest::keyClick` only | builds on the Qt 6.12 box here |

## Commands and exit codes

Every build/test log is in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-transport-space-d-trn5-e7d694fc07a6.r1/logs`.
`<wt>` is the worktree above; ctest always ran from `<wt>/build/tests`.

| # | Exact command | Exit | Log |
|---|---|---:|---|
| 1 | `cd <wt> && cmake --build build --target MainWindowTest -j4` | 0 | `build-1.log` |
| 2 | `ctest -R '^MainWindowTest$' --output-on-failure` | **8** | `test-1-red.log` |
| 3 | `cd <wt> && cmake --build build --target zene MainWindowTest TrackFolderMenuTest -j4` | 0 | `build-2.log` |
| 4 | `ctest -R '^MainWindowTest$' --output-on-failure` | 0 | `test-2-green.log` |
| 5 | `ctest -R '^MainWindowTest$' -V` | 0 | `test-2b-green-verbose.log` |
| 6 | `cd <wt> && cmake --build build --target MainWindowTest -j4` (screenshot capture added to the test) | 0 | `build-3-mainwindowtest.log` |
| 7 | `ZENE_GUI_PROOF_DIR=<logs>/shots ctest -R '^MainWindowTest$' -V` | 0 | `test-2c-green-shots.log` |
| 8 | `cd <wt> && cmake --build build --target NoteEditorTest SampleEditorDialogTest PanelShortcutsTest -j4` | 0 | `build-4-family.log` |
| 9 | `ctest -R 'MainWindowTest\|TrackFolderMenuTest\|SampleEditorDialogTest\|PanelShortcutsTest\|NoteEditorTest$' --output-on-failure` | 0 | `test-6-family.log` (5/5 passed) |

RED (step 2), as logged:

```
FAIL!  : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused() '!song->isPlaying()' returned FALSE. (Space with the Note Editor focused left playback running)
   Loc: [../../tests/src/gui/MainWindowTest.cpp(199)]
```

GREEN (steps 5 and 7), as logged:

```
PASS   : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused()
```

An earlier family run (`test-3-family.log`, exit 8) is kept: it was the same command before
`NoteEditorTest`, `SampleEditorDialogTest` and `PanelShortcutsTest` had been built, so ctest reported
those three `***Not Run`. Step 9 above is the family run after step 8 built them.

## Reversal proof (the test catches the bug)

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| save and reverse the product patch | `git diff -- src/gui/MainWindow.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 | `fix.patch` (50 lines) |
| rebuild without the fix | `cd <wt> && cmake --build build --target zene MainWindowTest -j4` | 0 | `build-5-reversed.log` |
| run without the fix | `ctest -R '^MainWindowTest$' -V` | **8** | `test-4-red-reversed.log` |
| restore the fix | `git apply <logs>/fix.patch` | 0 | - |
| rebuild with the fix | `cd <wt> && cmake --build build --target zene MainWindowTest -j4` | 0 | `build-6-restored.log` |
| run with the fix | `ctest -R '^MainWindowTest$' -V` | 0 | `test-5-green-restored.log` |

The reversed run fails on the same assertion as the first RED
(`'!song->isPlaying()' returned FALSE`); the restored run prints
`PASS   : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused()`.

## GUI harness and the driven interaction

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| shell control-surface harness over the real binary | `cd <wt>/tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <wt>/build/zene <logs>/gui-harness-shots` | 0 | `gui-1-harness.log` - `PASS: shell control-surface driver (every check held)` |

The changed entry point is a key, so the interaction is driven by the regression test itself (it clicks
the header's Play button, focuses the note area, sends Space) and the state it leaves is captured with
the product's own `window.screenshot` command (steps 6-7 above):

| Screenshot | sha256 | State |
|---|---|---|
| `<logs>/shots/space-note-editor-1-stopped.png` | `1c05734efa7f264750708e3d78dd826296796914e47bb026ed3c87906fa30558` | Play clicked, Space in the focused note area, `Song::isPlaying()` false: the header's Play button is drawn **unchecked** (outline glyph, no chip) and the arranger's own transport action shows the **play** glyph |
| `<logs>/shots/space-note-editor-2-playing.png` | `b39ea98645d085112651cf4618e63d20557ed17790616a7364d2e1f3338ed875` | the second Space, `Song::isPlaying()` true: the header's Play button is drawn **checked** (filled chip, green glyph) and the arranger's action shows the **pause** glyph |

A pixel diff of the two images is confined to `(77,46)-(274,145)` - the header Play button and the
arranger's transport button; the POSITION/TIME readouts are identical (`1.1.1` / `0:00.00`) because the
60 fps readout timer had not ticked between the two captures. The state itself is asserted in the test
(`Song::isPlaying()` and `QToolButton::isChecked()`), not read off the images.

## Gates

| Exact command | Exit | Log |
|---|---:|---|
| `cd <wt> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 | `gates-1-feature-check.log` |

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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R <logs>/fix.patch` (exit 0) + rebuild (exit 0, `build-5-reversed.log`) + `ctest -R '^MainWindowTest$' -V`
  (exit **8**, `test-4-red-reversed.log`, `FAIL! ... '!song->isPlaying()' returned FALSE`). Restored: `git apply <logs>/fix.patch`
  (exit 0) + rebuild (exit 0, `build-6-restored.log`) + the same run (exit **0**, `test-5-green-restored.log`, `PASS   : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused()`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No injected timestamps and none
  needed: the test starts from `transport.stop` (a modelled state), clicks the button, and reads the
  song's own `isPlaying()` and the button's `isChecked()` with `QTRY_*`, which only pumps posted events
  until the state holds (the same seam `TrackFolderMenuTest::autoRepeatSpaceDoesNotRetogglePlayback`
  and `NewProjectPromptTest` use). The key press is `QTest::keyClick` on the widget that has the focus,
  asserted with `QCOMPARE(QApplication::focusWidget(), canvas)` first.
- **The fix is at the cause and complete: every caller and sibling was checked.** The Space case is the
  only window-level transport route (`MainWindow::keyPressEvent`), and it is the only caller of
  `toggleShellTransport`. Siblings that stay consistent: `Editor::keyPressEvent`
  (`src/gui/editors/Editor.cpp:150`) still toggles through the editor for editor windows and its
  auto-repeat guard is unchanged; `PerformView`'s Space (`src/gui/PerformView.cpp:542` → `:494`) already
  dispatched `transport.play`/`transport.stop`, and now the window does the same; the browser panels
  keep Space for their preview because `FileBrowser::keyPressEvent` (`src/gui/FileBrowser.cpp:568`) and
  `BrowserResults::keyPressEvent` (`src/gui/BrowserResults.cpp:221`) accept it themselves, so the
  fallback never runs there; a detached panel still reaches the window because its float window is
  parented to the shell (`src/gui/shell/ShellFloating.cpp:252`, `new QWidget(this, Qt::Window)`), so Qt
  keeps propagating the unhandled key up to `MainWindow`. Shift+Space keeps its pause meaning through
  `Song::togglePause()`, the call `Editor::togglePause()` makes (`src/gui/editors/Editor.cpp:82`).
- **No collateral damage.** Nothing in load, save, undo or the command registry changed: the diff is one
  handler branch, one file-local helper and one include in `src/gui/MainWindow.cpp`. No new limit or
  check rejects any caller; the only new reads are `Song::isPlaying()`/`Song::playMode()`. No control
  command was added, so `ControlCommandsSnapshot` is untouched. Old projects and saved data never see
  this code path.
- **Not ALREADY-FIXED / not FALSE-POSITIVE:** the verdict is FIXED, so this item does not apply. The RED
  run above is the evidence that the guard, not something else, was the cause.

## Other findings (not fixed here)

- `MainWindow::keyPressEvent` decides Shift+Space on `m_keyMods.m_shift`, which is only set by a Shift
  `QKeyEvent` that itself reaches the window; a Shift+Space that arrives with the modifier on the Space
  event alone takes the unshifted branch. Left as it is: it is the pre-existing design of the handler
  and outside this finding.
- `SongEditorWindow::play()` emits `playTriggered()` (`src/gui/editors/SongEditor.cpp:1147`) and the
  signal has no receiver in the tree; harmless, but dead.
