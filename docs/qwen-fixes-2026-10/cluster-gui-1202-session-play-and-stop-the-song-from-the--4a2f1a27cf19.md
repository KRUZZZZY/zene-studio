ALREADY-FIXED

# Cluster gui-1202-session-play-and-stop-the-song-from-the--4a2f1a27cf19

Space does nothing from the workspace before an editor is remembered. The root cause the finding
names - the window's Space handler toggling only when `Editor::lastPlayedEditor()` is non-null - was
true before commit `e1e097905a` and is no longer true on this branch. That commit is on this branch
(`git log -1 -S toggleShellTransport -- src/gui/MainWindow.cpp` prints it) and added the missing
branch. No product change was made or needed here; this session re-proved the fix with the branch's
own regression test, red and green, and drove the sweep's workspace route over the real window.

## What the code does now

- `src/gui/MainWindow.cpp:1829` `MainWindow::keyPressEvent` handles Space. The editor branch
  (`:1839-1843`) is unchanged, and `:1844-1851` is the branch the finding says was missing: when no
  Editor has played, the window runs `toggleShellTransport(m_keyMods.m_shift)`.
- `src/gui/MainWindow.cpp:164-178` `toggleShellTransport(bool pauseKey)`: Shift+Space pauses
  (`:172-176`), and otherwise it dispatches the header's own `transport.stop` / `transport.play`
  (`:177`) - the same two commands the header buttons run
  (`src/gui/shell/ShellChrome.cpp:228-229`, `addCommandButton(..., "transport.play"/"transport.stop")`).
  The key and the button are one implementation.
- After the sweep's Stop, the key takes the *play* branch, not the pause branch: `Song::stop()` ends
  with `m_playMode = PlayMode::None` (`src/core/Song.cpp:1336`), and `toggleShellTransport` pauses
  only when `playMode() == Song::PlayMode::Song` (`src/gui/MainWindow.cpp:172`). So Play, Stop,
  Space from a stopped transport dispatches `transport.play`.
- The workspace's own route was already consistent: `SongEditor` takes the keyboard on a click
  (`src/gui/editors/SongEditor.cpp:215`, `setFocusPolicy(Qt::StrongFocus)`), does not handle Space
  itself (`src/gui/editors/SongEditor.cpp:488` falls through to `QWidget::keyPressEvent`), and the key
  then reaches `Editor::keyPressEvent` (`src/gui/editors/Editor.cpp:150-166`, `togglePlayStop`) or,
  for a panel that is not an `Editor`, the window's new branch.

## Why this is not a fix of mine

`git show --stat e1e097905a` (this session): the commit is "gui-1201-session-transport-space: Space
toggles the transport with the Note Editor focused", touching `src/gui/MainWindow.cpp` (+25),
`tests/src/gui/MainWindowTest.cpp` (+69) and its own report. `git show e1e097905a -- src/gui/MainWindow.cpp`
shows the exact hunk: `+#include "Song.h"`, `+void toggleShellTransport(bool pauseKey)`, and the
`+else { ... toggleShellTransport( m_keyMods.m_shift ); }` in the Space case. gui-1202 is the same
gate seen from another panel, so the fix that landed for gui-1201 is the fix for this finding.

The second half of the sweep's observation - "Stop returned both to 1.1.1 and 0:00.00 instead of
retaining the stopped position" - is the branch's intended default, not this defect:
`include/Timeline.h:157` defaults a timeline to `StopBehaviour::BackToStart`, `Song::stop()` applies it
(`src/core/Song.cpp:1281-1306`), and the arranger offers it as a user choice
(`src/gui/editors/TimeLineWidget.cpp:158-173`, the "After stopping keep position" state button). The
finding itself attributes it to that default.

## Test matrix

| Path | Case | Evidence |
|---|---|---|
| normal | header Play, then Space from a panel that is not an Editor (the sweep's route): playback stops, the header's Play button un-checks; a second Space starts it again | `MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused`, PASS (exit 0, `test-5-green-noteeditor.log`) |
| normal, the workspace itself | header Play, header Stop, the workspace has the keyboard, Space: playback starts and the header's Play button shows it | probe `spaceStartsPlaybackFromTheWorkspace` (uncommitted, see below), PASS (exit 0, `test-3-probe-workspace.log`) |
| failure (the report) | the same case with the fix reversed: Space did nothing and playback ran on | `MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused`, FAIL (exit 1, `test-4-red-noteeditor.log`) |
| pause | Shift+Space pauses, a paused transport is resumed instead of restarted | `src/gui/MainWindow.cpp:172-176`; not exercised by a case in this session |
| refusal | `transport.play` declares `requires: device`; with no usable device the key shows the same typed refusal in the status bar as clicking Play | not exercised: this box opens its audio device (`AudioOutputNoticeTest` asserts the same, per the gui-1201 report) |
| exhaustion | no collection, budget or limit is involved: the key reads `Song` state and dispatches one command | n/a |
| reconfiguration | nothing persisted or cached; the handler reads live `Song::isPlaying()` / `playMode()` | n/a |
| audio thread | GUI-thread key handling only; `toggleShellTransport` allocates nothing beyond the `QStringLiteral` command ids the header buttons already build, and no process/render/mixer code is touched | stated, not runtime-measured (local TSan does not run on this box) |
| platforms | Qt 5.15 + Qt 6: `Song::isPlaying/playMode`, `dispatchShellCommand`, `QToolButton::isChecked`, `QTest::keyClick`; the branch builds on this box's Qt 6.12 | build exit 0 (`build-1.log`, `build-5-green-restored.log`) |

## Commands and EXIT codes

`<wt>` is the worktree above, `<logs>` is
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-play-and-stop-the-song-from-the--4a2f1a27cf19.r1/logs`.
ctest always ran from `<wt>/build/tests`.

| # | Exact command | EXIT | Log |
|---|---|---:|---|
| 1 | `cd <wt> && cmake --build build --target zene MainWindowTest -j4` | 0 | `build-1.log` |
| 2 | `ZENE_GUI_PROOF_DIR=<logs>/shots-existing ctest -R '^MainWindowTest$' --output-on-failure -V` | 0 | `test-1-baseline.log` (17 passed, 0 failed) |
| 3 | `git show e1e097905a -- src/gui/MainWindow.cpp > <logs>/fix.patch` | 0 | `fix.patch` (65 lines) |
| 4 | `git apply -R --check <logs>/fix.patch` | 0 | - |
| 5 | `cd <wt> && cmake --build build --target MainWindowTest -j4` (probe case added) | 2 first (`SongEditorWindow` incomplete), then **0** | `build-2-probe.log` (exit 2), `build-3-probe.log` (exit 0) |
| 6 | `ZENE_GUI_PROOF_DIR=<logs>/shots ./MainWindowTest spaceStartsPlaybackFromTheWorkspace` | 0 | `test-3-probe-workspace.log` |
| 7 | `git apply -R <logs>/fix.patch` | 0 | `reverse-apply.log` (`EXIT_reverse_apply=0`) |
| 8 | `cd <wt> && cmake --build build --target zene MainWindowTest -j4` (fix reversed) | 0 | `build-4-red.log` |
| 9 | `./MainWindowTest spaceTogglesTransportWithTheNoteEditorFocused` (fix reversed) | **1** | `test-4-red-noteeditor.log` |
| 10 | `git apply <logs>/fix.patch` and `cp <logs>/MainWindowTest.cpp.orig tests/src/gui/MainWindowTest.cpp` | 0 / 0 | `git status --short` empty |
| 11 | `cd <wt> && cmake --build build --target zene MainWindowTest TrackFolderMenuTest SampleEditorDialogTest PanelShortcutsTest NoteEditorTest -j4` | 0 | `build-5-green-restored.log` |
| 12 | `./MainWindowTest spaceTogglesTransportWithTheNoteEditorFocused` | 0 | `test-5-green-noteeditor.log` |
| 13 | `ctest -R '^(MainWindowTest\|TrackFolderMenuTest\|SampleEditorDialogTest\|PanelShortcutsTest\|NoteEditorTest)$' --output-on-failure` | 0 | `test-6-family.log` (5/5 passed) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 | `gates-1.log` (`RESULT: PASS`) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1202-session-play-and-stop-the-song-from-the--4a2f1a27cf19` | **0** (`RESULT: PASS - submit`) | `submit-check-2-final.log`; the pre-report run, 4 FAIL on the missing report and commit, is `submit-check-0.log` |

Step 7-9 is the procedure's 4b (reversal proof). The procedure writes the patch with
`git diff -- <product files>`; this session makes no product change, so the patch is the product hunk
of `e1e097905a` (`git show ...`), reverse-applied and later re-applied in the working tree. Nothing but
that hunk and the temporary probe left the tree; `git status --short` is empty before the report commit.

RED (step 9), as logged:

```
FAIL!  : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused() '!song->isPlaying()' returned FALSE. (Space with the Note Editor focused left playback running)
   Loc: [../../tests/src/gui/MainWindowTest.cpp(200)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 17744ms
EXIT=1
```

GREEN (steps 12 and 13), as logged:

```
PASS   : MainWindowTest::spaceTogglesTransportWithTheNoteEditorFocused()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 3740ms
EXIT=0
```

```
100% tests passed out of 5
EXIT=0
```

## The sweep's own route, driven over the real window

The sweep's own event log (`.../ux-sweep/session/runs/m0-train-60/chunk-14/events.jsonl`) shows the
sequence it ran for `a-transport-play-stop`: `click 90 59` (Play), `click 122 59` (Stop),
`close 0x20007b`, `key space`, `click 800 550`, `key space` (items 82-92). (800,550) is inside the
arranger in the 1600x1000 shell. A temporary test case drove that route over the real window and is
**not committed**: no Editor has played, header Play is clicked, header Stop is clicked, the workspace
takes the keyboard, Space is pressed - playback starts and the header's Play button shows it. It
passed (step 6 above) with `ZENE_GUI_PROOF_DIR` capturing the product's own `window.screenshot`.

| Screenshot | sha256 | State |
|---|---|---|
| `<logs>/shots/workspace-1-stopped.png` | `22bda78aba46d5e9ea23862e3c30687f7def875ee9bd42009607f2327804c8e0` | after the header's Play and Stop, the workspace holding the keyboard: POSITION `1.1.1`, TIME `0:00.00` |
| `<logs>/shots/workspace-2-playing.png` | `770dc2f7cfb80bf965616a28aec5281500f58b1bf770d4cb088e0faa48936e86` | after Space on the focused workspace: `Song::isPlaying()` true and the header's Play button checked (asserted in the case) |

Why it is not committed: the arranger is a `SongEditorWindow`, an `Editor` subclass, so its own Space
route goes through `Editor::keyPressEvent` and works with or without the gui-1201 change. A case that
passes without the fix is not a regression test, so it stays out of the tree; the branch's committed
regression test is the one that fails without the fix (step 9) and it is the one this verdict cites.

## Self-check

Answers to the pre-submit check's items, in their order.

1. **The regression test FAILS with the product change reverted and PASSES with it.** Logged above:
   the fix's product hunk reversed (`EXIT_reverse_apply=0`), rebuilt (exit 0, `build-4-red.log`), the
   test exits **1** with the finding's symptom (`test-4-red-noteeditor.log`); the hunk re-applied, the
   tree rebuilt (exit 0, `build-5-green-restored.log`), the test exits **0**
   (`test-5-green-noteeditor.log`) and the 5-test family exits **0** (`test-6-family.log`).
2. **The test is deterministic.** No wall clock, no sleeps: it calls `transport.stop` (a modelled
   state), clicks the header's Play button, focuses the widget the sweep's click focuses, sends one
   `QTest::keyClick(..., Qt::Key_Space)`, and reads `Song::isPlaying()` and `QToolButton::isChecked()`
   with `QTRY_*`, which only pumps posted events until the state holds. The probe used the same seam
   plus `QApplication::focusWidget()` asserted before the key.
3. **At the cause and complete; every caller and sibling checked.** The Space case is the only
   window-level transport route and is the only caller of `toggleShellTransport`
   (`src/gui/MainWindow.cpp:1829-1853`). Siblings stay consistent: an Editor that has played still
   goes through `Editor::togglePlayStop/togglePause` (`src/gui/editors/Editor.cpp:150-166`), the
   header buttons still dispatch `transport.play`/`transport.stop` (`src/gui/shell/ShellChrome.cpp:228-229`),
   `PerformView`'s Space already dispatches the same two commands
   (`src/gui/PerformView.cpp:492-495`, mapped at `:542`), and the browser panels keep Space for their
   preview (`FileBrowser::keyPressEvent`, `BrowserResults::keyPressEvent` accept it). The
   change is a prior commit, so nothing of mine can drift from these.
4. **No collateral damage.** No product file changed in this session; the tree is byte-identical to
   the branch tip after the reversal proof (`git status --short` empty, `MainWindowTest.cpp` sha256
   `caba7ab79aacea2edb438fcc9597d9e40039fbff5c0b21d0bdf5cf315912dbf5` before and after). No limit,
   check, project format, save path or command was touched, so old projects and saved data load
   exactly as before.
5. **ALREADY-FIXED: the code that shows it.** `src/gui/MainWindow.cpp:1839-1851` (the Space case with
   the `else` branch that runs the header's transport when `Editor::lastPlayedEditor()` is null) and
   `src/gui/MainWindow.cpp:164-178` (`toggleShellTransport`), added by `e1e097905a` on this branch;
   with that hunk reversed the branch's regression test fails (step 9), which is the pre-fix code the
   finding describes.
6. Also answered for this verdict: undo. Nothing in this session adds or changes an undo step; the
   transport is not journalled, and the probe was reverted. No control command was added, so
   `ControlCommandsSnapshot` cannot move. Registration is untouched (no product file, no new test
   file). Gates: `feature_check.py` prints `PASS` on every row, exit 0 (`gates-1.log`), with zero
   changed files at the time of the run.

## Other findings (not fixed here)

- The sweep pressed Space once *before* it clicked the workspace (`events.jsonl` item_88, right after
  `close 0x20007b`), i.e. with the keyboard wherever the Stop click left it - the header's Stop
  button, which is a `QToolButton`; a Space on a focused button activates that button
  (Qt's `QAbstractButton` behaviour), which is not the gate this finding names. The second press
  (item_92) followed `click 800 550` in the arranger, whose route is the one driven above.
- The sweep's expectation "the playhead stays where it stopped" contradicts this branch's default
  `StopBehaviour::BackToStart` (`include/Timeline.h:157`). The train's `gui-1129`
  (`DefaultStopBehaviour = KeepPosition`) changes that default, per
  `docs/qwen-fixes-2026-10/cluster-testfix-NoteEditingCommandsTest.md`; until it lands here, Stop
  rewinds by design. Any test that stops and plays again without seeking must seek instead.
- `MainWindowTest.cpp` measures about 441 code lines by a comment-and-blank-line count (593 physical
  lines) against the file-length gate's 500-code-line limit (`tests/file-length-gate.sh`), so a
  further case of ~60 code lines would trip it. Worth knowing before the next GUI lane adds one.
