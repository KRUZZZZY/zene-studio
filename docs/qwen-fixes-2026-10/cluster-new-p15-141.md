FIXED

# Cluster new-p15-141: a stack menu is also owned by the editor

**Verdict: FIXED — the finding is REAL.** The snap grid's right-click menu was a stack `QMenu` whose QObject parent
was the `NoteEditor`, and `exec()` runs a nested event loop inside it. The menu now has no parent
(`src/gui/noteeditor/NoteEditorToolbar.cpp:260`); the regression test opens the real menu on the real widget and
asserts the menu has no owner while it runs (`tests/src/gui/NoteEditorFlTest.cpp:636`, assertion at line 644).

## Where it was, and why it is real

Before this change:

```cpp
// src/gui/noteeditor/NoteEditorToolbar.cpp:257-263 (before)
connect(m_gridBox, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
	QMenu menu(this);                       // line 258: the editor is the menu's QObject parent
	fillNewLengthMenu(&menu);
	menu.exec(m_gridBox->mapToGlobal(at));  // line 260: runs a nested event loop
});
```

- `QMenu::exec` "Executes this menu synchronously." — https://doc.qt.io/qt-6/qmenu.html#exec . The menu object is
  on the stack while its own event loop runs.
- `QObject::~QObject` "Destroys the object, deleting all its child objects", and its warning names this exact
  hazard: "All child objects are deleted. If any of these objects are on the stack or global, sooner or later your
  program will crash." — https://doc.qt.io/qt-6/qobject.html#dtor.QObject . So a `NoteEditor` destroyed inside the
  menu's loop (window close, `delete`, application teardown) deletes the stack menu through the parent, the loop
  then continues on freed memory, and the stack unwinding runs `~QMenu()` on it a second time.
- The repository already treats this pattern as a defect: `src/gui/shell/DeviceCard.cpp:376-380` builds its menu as
  the card's child, then writes `menu.setParent(nullptr);` immediately before `menu.exec(...)` with the comment
  "a card deleted while this menu's own event loop runs would take the menu - a stack object - with it." Every other
  menu in `NoteEditorToolbar.cpp` (`fillScaleMenu`'s `new QMenu(scaleButton)` at :312, the Notes menu in
  `NoteEditorMenus.cpp:216`) is heap-owned by a button, so it outlives the call by design; this one did not.

The fix is the smallest one that removes the ownership: no QObject parent, so the editor's destructor cannot free
the menu during the loop and the stack unwinds it exactly once. The menu is built and closed inside one call; it
keeps no other owner and nothing else holds a pointer to it. `QMenu()` with no parent is also Qt's own shape for a
synchronous menu (`QMenu::exec(actions, pos, at, parent)` is documented as the equivalent of `QMenu menu; ...`).

## Test matrix

| Path | What the test does | Result |
| --- | --- | --- |
| normal | `tests/src/gui/NoteEditorFlTest.cpp:636`: a `QContextMenuEvent` right-click on the toolbar's snap box, with the menu inspected from inside its own event loop; the seven entries are `Last Note, 1/32, 1/16, 1/8, 1/4, 1/2, 1/1` | FAILS without the fix at the ownership assertion, passes with it |
| failure (reported hazard) | the same run records the menu's `parentWidget()` while `exec()` is running: without the fix it is the editor (the object whose destructor would delete the stack menu); with the fix it is null | FAILS without the fix (exit 1), passes with it (exit 0) |
| reconfiguration | `m_editor->setNewNote(24, 100)`, then the menu is opened again: exactly `1/8` is checked, i.e. the menu still reads the editor's state | passes before and after |
| exhaustion | none: one stack object per right-click, no pool, queue, count or limit in the path | n/a |
| audio thread | no audio-path code is touched. The change is a GUI context-menu lambda; it allocates a `QMenu` on the GUI thread only, in `customContextMenuRequested`, never in `process`/render/`NotePlayHandle` code | n/a |
| platform build | `QMenu()` default constructor, `QTimer::singleShot(0, context, functor)`, `QContextMenuEvent(Mouse, pos, globalPos)` and `QPointer` all exist in Qt 5.15; no Qt-6-only call, no `windows.h`, no POSIX-only path added | same contract |

The destroy-the-editor-inside-the-loop variant is not automated on purpose: under the bug that is a double
destruction (undefined behaviour), so a test driving it could only pass or crash for reasons outside the assertion.
The test pins the cause (who owns the menu while it runs) instead, deterministically.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-141.r1/logs`)

| Step | Command | Exit |
| --- | --- | --- |
| baseline build | `cmake --build build --target NoteEditorFlTest -j4` (`build-1-baseline.log`; it queued while the test was written and compiled that first version) | 0 |
| first test build | `cmake --build build --target NoteEditorFlTest -j4` (`build-2-test.log`) | 0 |
| first RED | `build/tests/NoteEditorFlTest theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt` (`test-1-red.log`) — revealed that `window.note_editor_set` needs a main window in this binary, so the action step was replaced by the editor setter | 1 |
| test reworked, build | `cmake --build build --target NoteEditorFlTest -j4` (`build-3-test.log`) | 0 |
| RED (no product change yet) | the same test binary (`test-2-red.log`): `FAIL! ... 'opened.owner == nullptr' returned FALSE`, line 644 | 1 |
| GREEN build | `cmake --build build --target NoteEditorFlTest zene -j4` (`build-4-fix.log`) | 0 |
| GREEN | the same test binary (`test-3-green.log`): `PASS ... theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt`, `Totals: 3 passed` | 0 |
| family build | `cmake --build build --target NoteEditorTest NoteEditorStepInputTest -j4` (`build-5-family.log`) | 0 |
| family | `cd build/tests && ctest -R NoteEditor --output-on-failure` (`test-4-family.log`) | 8 |
| 4b patch | `git diff -- src/gui/noteeditor/NoteEditorToolbar.cpp > logs/fix.patch` (`fix.patch`) | 0 |
| 4b reverse | `git apply -R logs/fix.patch` (`reverse-apply-1.log`) | 0 |
| 4b rebuild reversed | `cmake --build build --target NoteEditorFlTest zene -j4` (`build-6-reversed.log`) | 0 |
| 4b RED | the same test binary (`test-5-reversed-red.log`): `FAIL! ... 'opened.owner == nullptr' returned FALSE`, line 644 | 1 |
| family without the fix | `ctest -R ControlNoteEditor --output-on-failure` (`test-6-control-reversed.log`): the same two `devices=[]` lines | 8 |
| 4b restore | `git apply logs/fix.patch` (`reverse-apply-2.log`) | 0 |
| 4b rebuild restored | `cmake --build build --target NoteEditorFlTest zene -j4` (`build-7-restored.log`) | 0 |
| 4b GREEN | the same test binary (`test-7-restored-green.log`): `Totals: 3 passed, 0 failed` | 0 |
| family build (restored) | `cmake --build build --target NoteEditorTest NoteEditorStepInputTest NoteEditorFlTest zene -j4` (`build-11-family-final.log`, relinks `NoteEditorTest`) | 0 |
| family (final binaries) | `cd build/tests && ctest -R NoteEditor --output-on-failure` (`test-9-family-final.log`; the same run is in `test-8-family-final.log`) | 8 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-1-feature-check.log`): all eight rows PASS, `RESULT: PASS` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/shots/control-shell` (`gui-3-control-shell.log`): `PASS: shell control-surface driver (every check held)` | 0 |
| GUI driver | `QT_QPA_PLATFORM=offscreen ZENE_PROOF_SCREENSHOT=<logs>/shots/grid-menu.png build/tests/NoteEditorStepInputTest zzProofGridMenu` (`gui-2-probe.log`): `popup: QMenu ... parent: 0x0`, `window.screenshot main: true`, `new length after the menu: 24` | 0 |

`ctest -R NoteEditor` runs four tests. `NoteEditorTest`, `NoteEditorFlTest` and `NoteEditorStepInputTest` pass; the
fourth, `ControlNoteEditor` (the socket driver, `tests/control-note-editor.py`), fails on
`a real instrument is available for the conversion (devices=[])` — twice — and it fails with exactly those two lines
on the build with the product change reversed (`test-6-control-reversed.log`), so it is a pre-existing fixture
failure on this box (no loadable instrument plugins), not this change. It is reported, not worked around.

## GUI screenshot (the changed entry point in use)

- The real shell was started by `tests/src/gui/GuiTestApplication.h`'s `guitest::startGui` (the full
  `GuiApplication`, main window, Note Editor panel). A right-click (`QContextMenuEvent`) was delivered to the
  toolbar's snap grid box, and from inside the menu's own event loop the probe invoked the product's
  `window.screenshot` for the main window and rendered the open menu itself. Then it triggered the menu's `1/8`
  entry and closed the menu; the log records `new length after the menu: 24`.
- `logs/shots/grid-menu.png-popup.png` (135x224, sha256
  `518759ad06d39a4f6441d6881f9f9a0f5279604ede3d445382fe5482267e9a9f`): the New Note Length menu as the product
  renders it — `Last Note` checked, then `1/32`, `1/16`, `1/8`, `1/4`, `1/2`, `1/1`. `window.screenshot` renders the
  main or the *active* window; a `Qt::Popup` is neither, so the open menu's own `QWidget::grab()` (the same call
  `window.screenshot` makes on its target) is what shows the menu itself. The main-window capture taken in the same
  loop is the second image.
- `logs/shots/grid-menu.png` (1600x1000, sha256
  `fcec9a5e8db8fdefc3514e185affa0ad7738604b6b557c073ca77fc0e29489ab`): `window.screenshot` of the main window while
  the menu was open — the Note Editor panel with the snap box (`1/16`) the right-click landed on.
- The probe is not committed; its source is `logs/probe-grid-menu.patch` and it was removed from
  `tests/src/gui/NoteEditorStepInputTest.cpp` (`build-10-restored-probe.log` rebuilds the untouched file, EXIT=0).
  The property the fix changes is the recorded `parent: 0x0` in `gui-2-probe.log`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT=0, `cmake --build build --target NoteEditorFlTest zene -j4` EXIT=0,
  `build/tests/NoteEditorFlTest theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt` EXIT=1 with
  `FAIL! ... 'opened.owner == nullptr' returned FALSE. (the stack menu is owned by the editor: closing the editor
  during its loop frees it)` at `NoteEditorFlTest.cpp(644)` (`test-5-reversed-red.log`). Restored:
  `git apply logs/fix.patch` EXIT=0, the same build EXIT=0, the same run EXIT=0 with `Totals: 3 passed, 0 failed`
  (`test-7-restored-green.log`). The first RED run, before any product change existed, shows the same assertion
  failure (`test-2-red.log`, EXIT=1).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No `qWait`, `sleep`, clock or random value.
  The seam is the menu's own event loop: a real `QContextMenuEvent` is sent to the grid box, and a zero-delay
  `QTimer::singleShot` with a stack context object inspects the menu from inside `exec()` and closes it; the context
  object going out of scope cancels a timer that never fired. The only values compared are the menu's entries, its
  `parentWidget()`, and the entry it marks checked.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** The lambda at `NoteEditorToolbar.cpp:257-263` is the only caller of `fillNewLengthMenu` with a
  temporary menu; its other caller (`NoteEditorMenus.cpp:258`) adds the same entries as a submenu of the Notes menu,
  which owns them (`new QMenu(button)` at :216), so it is untouched. The other menus built in
  `NoteEditorToolbar.cpp` (`:312` scale menu) and `NoteEditorMenus.cpp` (`:216`) are heap objects owned by their
  buttons. Siblings across `src/gui` with the same stack-menu-with-a-parent shape are listed under *Other findings*;
  they are outside this finding's scope.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No file format, model, command or undo change: the menu's
  entries, their `window.note_editor_set` calls, the check marks and the resulting `newLength` are the same (the
  test asserts the seven entries and the `1/8` check mark). Neither the editor nor the shell root carries a
  stylesheet or a palette: the stylesheets in those folders sit on individual child widgets (the lane box,
  `NoteEditorToolbar.cpp:371`; a separator, `ShellChrome.cpp:64`; the region tabs, `ShellRegionTabs.cpp:106`), and
  the grid box's own `QComboBox` stylesheet applies to that box, not to a menu parented to the editor. So the menu
  inherited the application palette and style before and inherits the same ones with no parent. Nothing is on the
  audio path and no control command was added, so the ControlCommandsSnapshot and undo stay as they are.
- **Verdict: FIXED (not ALREADY-FIXED or FALSE-POSITIVE)**, so the code-and-contract item does not apply; the
  evidence that it was real is `NoteEditorToolbar.cpp:258` before the change, the Qt destructor contract quoted
  above, and the repository's own precedent at `DeviceCard.cpp:376-380`.

## Other findings

- The same shape — a stack `QMenu` constructed with a parent and then `exec()`ed — remains at
  `src/gui/instrument/EnvelopeGraph.cpp:67`, `src/gui/modals/EffectSelectDialog.cpp:258`,
  `src/gui/shell/ShellChrome.cpp:393`, `src/gui/tracks/FolderSummaryLane.cpp:407`,
  `src/gui/ArrangerRulerLanes.cpp:512` and `src/gui/BrowserSearchView.cpp:307` (plus
  `BrowserSearchViewMedia.cpp:232`, same file family). None is this finding and none was touched here. A narrowly
  scoped follow-up could apply the established `menu.setParent(nullptr);` pattern (`DeviceCard.cpp:378-380`) or a
  parentless stack menu at each site, one cluster per file, each with its own regression test — I did not widen this
  unit.
- `ControlNoteEditor` (`tests/control-note-editor.py`) fails on this box on `devices=[]`; it fails identically
  without this change (`test-6-control-reversed.log`) and is unrelated.
