FIXED

# Cluster new-p15-141: a stack menu is also owned by the editor

**Verdict: FIXED — the finding is REAL.** The snap grid's right-click menu was a stack `QMenu` whose QObject parent
was the `NoteEditor`, and `exec()` runs a nested event loop inside it. The menu now has no parent
(`src/gui/noteeditor/NoteEditorToolbar.cpp:260`); the committed regression opens the real menu on the real widget and
asserts the menu has no owner while it runs (`tests/src/gui/NoteEditorFlTest.cpp:636`, assertion at line 644). Round 2
adds the GUI evidence the review asked for: a driver that opens the real grid menu in the real shell, **deletes the
shell's NoteEditor inside that menu's `exec()` loop**, and captures the state before and after that destruction
(section *The destruction lifecycle, driven and photographed*).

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

- `QMenu::exec` "Executes this menu synchronously." — https://doc.qt.io/qt-6/qmenu.html#exec . The menu object is on
  the stack while its own event loop runs.
- `QObject::~QObject` "Destroys the object, deleting all its child objects", and its warning names this exact hazard:
  "All child objects are deleted. If any of these objects are on the stack or global, sooner or later your program
  will crash." — https://doc.qt.io/qt-6/qobject.html#dtor.QObject . An editor destroyed inside the menu's loop deletes
  the stack menu through that parent; the loop continues on freed memory and the unwinding runs `~QMenu()` a second
  time. The reversed-build run below shows the consequence: the process dies inside `delete editor`, before the next
  line of the driver.
- The repository already treats this pattern as a defect: `src/gui/shell/DeviceCard.cpp:376-380` builds its menu as the
  card's child, then writes `menu.setParent(nullptr);` immediately before `menu.exec(...)`, with the comment "a card
  deleted while this menu's own event loop runs would take the menu - a stack object - with it." The other menus in
  `NoteEditorToolbar.cpp` (`new QMenu(scaleButton)` at :312) and `NoteEditorMenus.cpp:216` are heap-owned by a button,
  so they outlive the call; this one did not.

The fix is the smallest one that removes the ownership: no QObject parent, so the editor's destructor cannot free the
menu during the loop and the stack unwinds it exactly once. `QMenu menu;` is also Qt's own shape for a synchronous
menu (`QMenu::exec(actions, pos, at, parent)` is documented as the equivalent of `QMenu menu; ...`).

## The destruction lifecycle, driven and photographed (round 2)

Driver: a temporary probe added to `tests/src/gui/NoteEditorStepInputTest.cpp` (source:
`logs/driver-grid-menu-lifetime.patch`, applied for the runs below and removed before the commit — the committed tree
carries only the ownership regression). It starts the real `GuiApplication` (`guitest::startGui`, main window, Note
Editor panel), sets a clip on the shell's editor, delivers a `QContextMenuEvent` to the toolbar's Grid box — the event
a right-click delivers — and from inside the menu's own event loop it:

1. `window.screenshot` → `lifecycle.png-before.png` (the editor with its toolbar and the `1/16` grid box),
2. `delete getGUI()->noteEditor();` — the reported lifecycle, the menu still in `exec()`,
3. records `getGUI()->noteEditor()` and a `QPointer` to the menu,
4. `window.screenshot` → `lifecycle.png` (the state after the editor is gone) and the open menu's own rendering →
   `lifecycle.png-menu.png`,
5. closes the menu; `exec()` returns, the stack menu is destroyed once, the shell answers `window.get_state`, and the
   test binary continues into `Engine::destroy()` and exits 0.

The workspace copy of that driver also makes the fixture's `cleanup()` skip its editor (`if (m_editor != nullptr)`)
and clears `m_editor` after the deletion — otherwise the fixture touches the editor the driver just destroyed. Those
two lines are part of the driver patch, not of the product or of the committed test.

| Run | Log | Evidence |
| --- | --- | --- |
| fixed | `gui-16-green-lifecycle.log` (EXIT=0) | `menu while the editor lives: QMenu(...) parent: 0x0`; `editor deleted; getGUI()->noteEditor(): QWidget(0x0)`; `menu alive after the editor died: true`; both screenshots true; `after the click: menu alive true shell answers true`; `Totals: 3 passed, 0 failed` |
| reversed | `gui-15-red-lifecycle.log` (EXIT=139) | `menu while the editor lives: QMenu(...) parent: 0x5620981e2310` (the editor); then `Received signal 11 (SIGSEGV), code SEGV_MAPERR` during `delete editor` — no `editor deleted` line |

Screenshots (all captured in the same loop of the fixed run, so the pair is a controlled before/after):

- `logs/shots/lifecycle.png-before.png` (1600x1000, sha256
  `90a8437683a9cd1b8e50e7e1693ba8decdeb0b2240d6a2b537b9f800aa96b1b7`): `window.screenshot` of the main window with
  the Note Editor panel live — "Untitled clip", the tool icons, the `1/16` grid box and the notes lane.
- `logs/shots/lifecycle.png` (1600x1000, sha256
  `b28e754d8e45c115cbc2a42c12869c01c796cfafda4aa603d475ac286c108a8c`): `window.screenshot` after the editor was
  destroyed inside the menu's loop — the same shell, the "NOTE EDITOR" panel header still there, its content gone
  (no toolbar, no grid box, no notes), transport and browser alive. This is the resulting state of the reported
  lifecycle; the reversed build cannot reach it (it dies first).
- `logs/shots/lifecycle.png-menu.png` (135x224, sha256
  `518759ad06d39a4f6441d6881f9f9a0f5279604ede3d445382fe5482267e9a9f`): the menu itself, rendered right after the
  editor was destroyed — `Last Note` checked, then `1/32`, `1/16`, `1/8`, `1/4`, `1/2`, `1/1`. It is still complete
  and still open although the object that used to own it is gone. `window.screenshot` renders the main or the *active*
  window and a `Qt::Popup` is neither (that is why the same call cannot show it); the menu is rendered with
  `QWidget::grab()`, the call `window.screenshot` makes on its target, from the same moment in the same loop. Its
  hash equals the round-1 popup image because the menu paints the same; what changed is *when* it exists — after the
  editor's destruction, which the reversed build cannot survive.

An earlier variant of the driver delivered the same event while also deleting the editor through the widget's own
`QWidget::event` and then crashed in the *fixture's* `cleanup()` (gdb: `NoteEditor::setClip` on the destroyed editor,
`gdb-1..3-*.log`). That was the harness, not the product; the final driver guards its fixture and the same
`QContextMenuEvent` delivery now runs to a clean exit.

## Test matrix

| Path | What the test does | Result |
| --- | --- | --- |
| normal | `tests/src/gui/NoteEditorFlTest.cpp:636`: a `QContextMenuEvent` right-click on the toolbar's snap box, the menu inspected from inside its own event loop; the seven entries are `Last Note, 1/32, 1/16, 1/8, 1/4, 1/2, 1/1` | FAILS without the fix at the ownership assertion, passes with it |
| failure (reported hazard) | the same run records the menu's `parentWidget()` while `exec()` runs: without the fix it is the editor (whose destructor would delete the stack menu); with the fix it is null. The driver above then performs the actual destruction and records the outcome | ownership test: FAIL without the fix (exit 1), pass with it (exit 0); lifecycle driver: SIGSEGV (exit 139) without the fix, clean exit 0 with it |
| reconfiguration | `m_editor->setNewNote(24, 100)`, then the menu is opened again: exactly `1/8` is checked | passes before and after |
| exhaustion | none: one stack object per right-click, no pool, queue, count or limit in the path | n/a |
| audio thread | no audio-path code is touched; the menu is built on the GUI thread in `customContextMenuRequested`, never in `process`/render/`NotePlayHandle` code | n/a |
| platform build | `QMenu()`, `QTimer::singleShot(0, context, functor)`, `QContextMenuEvent(Mouse, pos, globalPos)` and `QPointer` exist in Qt 5.15; no Qt-6-only call, no `windows.h`, no POSIX-only path added | same contract |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-141.r2/logs`)

| Step | Command | Exit |
| --- | --- | --- |
| 4b patch | `git diff b67c110127^ b67c110127 -- src/gui/noteeditor/NoteEditorToolbar.cpp > logs/fix.patch` (`fix.patch`) | 0 |
| driver patch | `git diff -- tests/src/gui/NoteEditorStepInputTest.cpp > logs/driver-grid-menu-lifetime.patch` | 0 |
| driver applied | `git apply logs/driver-grid-menu-lifetime.patch` (`apply-driver-final.log`) | 0 |
| 4b reverse | `git apply -R logs/fix.patch` (`apply-reverse-final.log`) | 0 |
| 4b rebuild reversed | `cmake --build build --target NoteEditorStepInputTest NoteEditorFlTest -j4` (`build-15-red.log`, recompiles `NoteEditorToolbar.cpp` and relinks both) | 0 |
| 4b RED (ownership) | `build/tests/NoteEditorFlTest theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt` (`test-7-red-ownership.log`): `FAIL! ... 'opened.owner == nullptr' returned FALSE`, line 644 | 1 |
| 4b RED (lifecycle) | `QT_QPA_PLATFORM=offscreen ZENE_PROOF_SCREENSHOT=<logs>/shots/red-lifecycle.png build/tests/NoteEditorStepInputTest zzProofGridMenuLifetime` (`gui-15-red-lifecycle.log`): parent = editor, SIGSEGV inside `delete editor` | 139 |
| 4b restore | `git apply logs/fix.patch` (`apply-restore-final.log`) | 0 |
| 4b rebuild restored | `cmake --build build --target NoteEditorStepInputTest NoteEditorFlTest -j4` (`build-16-green.log`, recompiles and relinks) | 0 |
| 4b GREEN (ownership) | the same test binary (`test-8-green-ownership.log`): `Totals: 3 passed, 0 failed` | 0 |
| 4b GREEN (lifecycle) | the same driver, `ZENE_PROOF_SCREENSHOT=<logs>/shots/lifecycle.png` (`gui-16-green-lifecycle.log`): parent `0x0`, editor deleted, menu alive, screenshots, `Totals: 3 passed` | 0 |
| driver removed | `cp logs/NoteEditorStepInputTest.cpp.orig tests/src/gui/NoteEditorStepInputTest.cpp`; `cmake --build build --target NoteEditorTest NoteEditorStepInputTest NoteEditorFlTest zene -j4` (`build-17-family-final.log`) | 0 |
| family | `cd build/tests && ctest -R NoteEditor --output-on-failure` (`test-9-family-final.log`) | 8 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-2-feature-check.log`): all eight rows PASS, `RESULT: PASS` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/shots/control-shell` (`gui-17-control-shell.log`): `PASS: shell control-surface driver (every check held)` | 0 |

`ctest -R NoteEditor` runs four tests. `NoteEditorTest`, `NoteEditorFlTest` and `NoteEditorStepInputTest` pass; the
fourth, `ControlNoteEditor` (the socket driver, `tests/control-note-editor.py`), fails on
`a real instrument is available for the conversion (devices=[])` — twice — as it does with the product change
reversed (round 1, `new-p15-141.r1/logs/test-6-control-reversed.log`), so it is a pre-existing fixture failure on this
box (no loadable instrument plugins), not this change. It is reported, not worked around.

## Review response

- **The GUI capture did not show the destruction.** It does now: the driver deletes the shell's `NoteEditor` inside
  the menu's `exec()` loop and captures `lifecycle.png-before.png` and `lifecycle.png` in the same loop, plus the menu
  after the destruction; the reversed build crashes in that same deletion (`gui-15-red-lifecycle.log`, EXIT=139) while
  the fixed build runs on and exits 0 (`gui-16-green-lifecycle.log`).
- **The proof directory was read-only.** All artifacts and `proof.json` of this round are written under
  `new-p15-141.r2/logs`, which is writable.
- **An untracked `Testing/` directory was present.** There is none in the worktree now: `git status --porcelain` is
  empty (only the report changes before the commit), and no `Testing/` directory exists at the root.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT=0 (`apply-reverse-final.log`), `cmake --build build --target
  NoteEditorStepInputTest NoteEditorFlTest -j4` EXIT=0 (`build-15-red.log`), then
  `build/tests/NoteEditorFlTest theGridRightClickMenuSetsTheNewLengthAndTheEditorDoesNotOwnIt` EXIT=1 with
  `FAIL! ... 'opened.owner == nullptr' returned FALSE` at `NoteEditorFlTest.cpp(644)` (`test-7-red-ownership.log`).
  Restored: `git apply logs/fix.patch` EXIT=0 (`apply-restore-final.log`), the same build EXIT=0
  (`build-16-green.log`), the same run EXIT=0 with `Totals: 3 passed, 0 failed` (`test-8-green-ownership.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No `qWait`, sleep, clock or random value. The
  seam is the menu's own event loop: a `QContextMenuEvent` is sent to the grid box, and a zero-delay
  `QTimer::singleShot` with a stack context object inspects the menu from inside `exec()` and closes it; the context
  object going out of scope cancels a timer that never fired. The driver follows the same pattern for the deletion.
  (The destruction driver is evidence, not a test: the committed deterministic regression is the ownership one.)
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** The lambda at `NoteEditorToolbar.cpp:257-263` is the only caller of `fillNewLengthMenu` with a
  temporary menu; its other caller (`NoteEditorMenus.cpp:258`) adds the same entries as a submenu of the Notes menu,
  which owns them (`new QMenu(button)` at :216), so it is untouched. The other menus in `NoteEditorToolbar.cpp`
  (`:312`) and `NoteEditorMenus.cpp` (`:216`) are heap objects owned by their buttons. Siblings across `src/gui` with
  the same shape are listed under *Other findings*; they are outside this finding's scope.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No file format, model, command or undo change: the menu's
  entries, their `window.note_editor_set` calls, the check marks and the resulting `newLength` are the same (the test
  asserts the seven entries and the `1/8` check mark). Neither the editor nor the shell root carries a stylesheet or a
  palette: the stylesheets in those folders sit on individual child widgets (the lane box,
  `NoteEditorToolbar.cpp:371`; a separator, `ShellChrome.cpp:64`; the region tabs, `ShellRegionTabs.cpp:106`), and
  the grid box's own `QComboBox` stylesheet applies to that box, not to a menu parented to the editor. So the menu
  inherited the application palette and style before and inherits the same ones with no parent. Nothing is on the
  audio path and no control command was added, so the ControlCommandsSnapshot and undo stay as they are.
- **Verdict: FIXED (not ALREADY-FIXED or FALSE-POSITIVE)**, so the code-and-contract item does not apply; the
  evidence that it was real is `NoteEditorToolbar.cpp:258` before the change, the Qt destructor contract quoted
  above, the repository's own precedent at `DeviceCard.cpp:376-380`, and the reversed-build crash at
  `delete editor` (`gui-15-red-lifecycle.log`).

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
  without this change and is unrelated.
- `GuiApplication::childDestroyed` nulls `m_noteEditor` when the editor is destroyed, and `MainWindow`'s destructor
  deletes only a non-null editor, so the driver's deletion is a supported teardown (it runs `Engine::destroy()`
  afterwards and exits 0); nothing here needed changing.
