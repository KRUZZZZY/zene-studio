FIXED

# cluster new-p15-208: SideBar close callback can dereference a destroyed button

Finding: `src/gui/SideBar.cpp:120` (historical line; the same connect is at
`src/gui/SideBar.cpp:120` on this branch). `SideBar::appendTab` connected a tab
widget's `closeButtonClicked` to a contextless lambda capturing the raw toolbar
button:

```cpp
connect(widget, &SideBarWidget::closeButtonClicked,
        [=]() { button->click(); });
```

## Verdict and evidence

Verdict: **FIXED** (REAL).

- The button is a child of the `SideBar` toolbar (`new SideBarButton(orientation(), this)`,
  `src/gui/SideBar.cpp:106`), so destroying the toolbar destroys the button.
- The tab widget is not owned by the toolbar: `appendTab` only hides it and records
  it in `m_widgets` (`src/gui/SideBar.cpp:111,115`); nothing reparents it to the
  toolbar, so a widget can outlive the toolbar.
- A contextless functor connection is disconnected only when the *sender* dies;
  Qt's documentation for that overload says the caller must take care that objects
  used within the functor are still alive, and recommends the context overload
  (`qobject.html`, `connect` #connect-2, read this session). The context overload
  (#connect-4) disconnects when the context is destroyed.
- The reported sequence was reproduced exactly: RED below segfaults inside
  `closeAfterTheToolbarIsDestroyedDoesNotTouchTheDeadButton` at the close click,
  while the normal-path slot passes on the same unfixed build.

Fix (`src/gui/SideBar.cpp:120-121` on this branch): bind the connection to the
button as its context and capture the button by value in the lambda, so Qt
disconnects the callback when the button (with its toolbar) is destroyed:

```cpp
connect(widget, &SideBarWidget::closeButtonClicked, button,
        [button]() { button->click(); });
```

Callers and siblings checked:

- `appendTab` has no in-tree product caller on this branch: the 0.5.0 shell's
  browser is `BrowserPanel` (`src/gui/shell/BrowserPanel.cpp:314`, mounted by
  `MainWindow.cpp:212`); `SideBar` is still compiled (`src/gui/CMakeLists.txt:327`)
  and its header is `include/SideBar.h:47`. The fix is in the unit that owns the
  lifetime, so any future caller is covered.
- `closeButtonClicked` has exactly one connection site (this one) and one emitter
  (`SideBarWidget.cpp:52-53`, the tab's own `QPushButton`); no sibling contextless
  close wiring exists.
- `m_widgets` (`QMap<QToolButton*, QWidget*>`, `include/SideBar.h:56`) is the
  toolbar's own map, destroyed with the toolbar; `toggleButton` is only reached
  through that toolbar's own button group (`src/gui/SideBar.cpp:97-98`), so it
  cannot run after the toolbar dies.

## Regression test

`tests/src/gui/SideBarCloseLifetimeTest.cpp` (new; registered at
`tests/CMakeLists.txt` beside `Lv2ViewBaseLifetimeTest`, offscreen). It builds the
REAL application (`guitest::startGui`, as `Lv2ViewBaseLifetimeTest.cpp:92` does),
then drives the real widgets with no threads, timers or sleeps (synchronous
`QPushButton::click()` on the test thread):

| case | path | unfixed | fixed |
|---|---|---|---|
| `closeSignalClicksTheButtonWhileTheToolbarLives` | normal: close click toggles its button on and shows the tab | pass | pass |
| `closeAfterTheToolbarIsDestroyedDoesNotTouchTheDeadButton` | failure: toolbar (and buttons) destroyed, widget outlives it, its close clicked | **FAIL: SIGSEGV** | pass |

GUI evidence: with `ZENE_GUI_CAPTURE_DIR` set (the seam
`MixerSelectionIdentityTest.cpp:90` uses), the normal-path slot captures the
toolbar after the driven close click — button checked and labelled "Alpha" —
and the shown tab widget with its close × (`logs/gui/sidebar-close-clicked-button.png`,
sha256 `d143c4b1b38c17e4f667d3192fd5e78cc9eb1a8f237b1ade59274b6738269fd6`;
`logs/gui/sidebar-close-shown-widget.png`, sha256
`519d7e9774f8c6ba14831a7b1437bbbe47406e8a80087cbc4a305d903de3b0cb`). I opened both
images and verified the driven state before naming them. The `SideBar` toolbar is
not reachable from the live shell's control socket on this branch (the shell uses
`BrowserPanel`), so the product's own `window.screenshot` cannot frame it; the
capture seam above renders the same real widgets the test drives.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-208.r1/logs/`.
All builds ran from the worktree with `-j4`; every ctest ran from `build/tests`.
The lane build tree could not be reconfigured directly (the bunny guard refuses a
fresh configure), so the new test target was picked up with
`cmake --build build --target rebuild_cache` (EXIT 0, `rebuild-cache.log`), which
re-ran the configure already cached in this tree.

| step | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target SideBarCloseLifetimeTest -j4` (before cache rebuild: no such target) | 2 | build-1.log |
| 2 | `cmake --build build --target rebuild_cache` | 0 | rebuild-cache.log |
| 3 | `cmake --build build --target SideBarCloseLifetimeTest -j4` | 0 | build-2.log |
| **RED** | `ctest -R '^SideBarCloseLifetimeTest$' --output-on-failure` (test added, product unfixed) | **8**: normal slot PASS, lifetime slot SIGSEGV (`test-red-1.log:3,22-24`) | test-red-1.log |
| 4 | fix applied; `cmake --build build --target SideBarCloseLifetimeTest zene -j4` | 0 | build-3.log |
| **GREEN** | `ctest -R '^SideBarCloseLifetimeTest$' --output-on-failure` | **0**: 1/1 passed (6.48 s) | test-green-1.log |
| 5 | `git diff -- src/gui/SideBar.cpp > logs/fix.patch` then `git apply -R logs/fix.patch` | 0 / 0 | fix.patch |
| 6 | rebuild + `ctest -R '^SideBarCloseLifetimeTest$'` (product reverted) | **8**: SEGFAULT again (`test-4b-red.log:3,22-24`) | build-4b-red.log, test-4b-red.log |
| 7 | `git apply logs/fix.patch`; rebuild + `ctest -R '^SideBarCloseLifetimeTest$'` | **0**: 1/1 passed | build-4b-green.log, test-4b-green.log |
| 8 | capture-gated run: `ZENE_GUI_CAPTURE_DIR=logs/gui QT_QPA_PLATFORM=offscreen ./SideBarCloseLifetimeTest closeSignalClicksTheButtonWhileTheToolbarLives` | 0 | test-capture.log |
| 9 | 4b re-proven on the final test tree (capture helper added): revert → rebuild → run | **8** | build-4b2-red.log, test-4b2-red.log |
| 10 | re-apply → rebuild → run | **0** | build-4b2-green.log, test-4b2-green.log |
| 11 | `cmake --build build --target LibraryMenusTest BrowserTempoKeyGuiTest -j4`; `ctest -R '^(SideBarCloseLifetimeTest\|LibraryMenusTest\|BrowserTempoKeyGuiTest\|BrowserTempoKeyTest)$'` (BrowserTempoKeyTest target built first, step `build-family2.log`) | **0**: 4/4 passed | build-family.log, build-family2.log, test-family.log, test-family2.log |
| G1-G3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1, 1, 1: `fork-sources`/`all-sources-reproduce` FAIL — the new test entry was hand-placed in `all-sources.txt` outside the recipe's C-locale sort (and the file was untracked, so `git ls-files` did not derive it). Moved to the derived slot (after `ShortcutsPageTest`) and staged explicit paths. | gates-1.log, gates-2.log, gates-3.log |
| **G4** | same | **0**: all eight gates PASS | gates-4.log |

Family: 4 tests (`SideBarCloseLifetimeTest`, `LibraryMenusTest`,
`BrowserTempoKeyGuiTest`, `BrowserTempoKeyTest`), 4 passed. The first family run
also matched `BrowserTempoKeyTest` before its binary was built ("Not Run", EXIT 8,
`test-family.log`); it was built and the family re-ran green (step 11).

Gates (final, `gates-4.log`, unpiped EXIT 0):

| gate | result |
|---|---|
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS (no new item in changed files) |
| file-length | PASS (no new item in changed files) |

## Files committed

- `src/gui/SideBar.cpp` (the one-line context binding)
- `tests/src/gui/SideBarCloseLifetimeTest.cpp` (new regression test)
- `tests/CMakeLists.txt` (test registration + offscreen property)
- `tests/all-sources.txt`, `tests/fork-sources.txt` (new test entry, recipe order)
- `tests/upstream-modifications.txt` (reasons for the inherited product file and `tests/CMakeLists.txt`)
- `docs/qwen-fixes-2026-10/cluster-new-p15-208.md` (this report)

## Environment notes

- The bunny guard refuses a direct configure (`configure-1.log`, EXIT 97); the
  cached build tree was regenerated with the `rebuild_cache` target instead.
- No audio-thread, undo or command surface is touched: the change is main-thread
  GUI wiring in `appendTab` (called while building the toolbar), so nothing new
  allocates, frees, locks, waits or logs on the render path, no undo step changes,
  and no control command was added.

## Self-check

1. **RED / GREEN (4b).** Yes, twice. Final tree: reverting only `src/gui/SideBar.cpp`
   (`git apply -R logs/fix.patch`, EXIT 0) and rebuilding gives EXIT 8 with the
   lifetime slot's SIGSEGV (`test-4b2-red.log`); re-applying (`git apply`, EXIT 0)
   and rebuilding gives EXIT 0 (`test-4b2-green.log`). The first 4b pair on the
   pre-capture test is `test-4b-red.log` (8) / `test-4b-green.log` (0).
2. **Deterministic.** Yes. No wall-clock time, sleep, timer or thread: the toolbar
   is destroyed by scope exit on the test thread and the close is driven by a
   synchronous `QPushButton::click()`.
3. **At the cause, complete.** Yes. The dangling capture is removed at its only
   site; the sole emitter and the sole `appendTab` path were checked (above), and
   `m_widgets`/`toggleButton` cannot outlive the toolbar's own button group.
4. **No collateral damage.** The live-path behaviour is unchanged (the normal slot
   asserts the button checks and the tab shows, and the capture frames show it);
   saved data is untouched (no serialisation in this unit); no limit or check was
   added. The only behaviour change is the dead-toolbar case: a harmless no-op
   instead of a use-after-free.
5. **Realtime, undo, commands.** Main-thread GUI wiring only; nothing on the audio
   thread. No command added or changed; undo untouched.
6. **Registration and gates.** Test registered in `tests/CMakeLists.txt`,
   `tests/fork-sources.txt` and `tests/all-sources.txt` (recipe order, staged);
   `src/gui/SideBar.cpp` and `tests/CMakeLists.txt` carry reasons in
   `tests/upstream-modifications.txt`. Gates: G4 all PASS, unpiped EXIT 0.
7. **Verdict evidence.** FIXED. RED SIGSEGV at the close click after toolbar
   destruction (`test-red-1.log:23`), normal path passing on the same build
   (`test-red-1.log:22`); green after the context binding; product-only revert
   reproduces the crash.

## Other findings

None.
