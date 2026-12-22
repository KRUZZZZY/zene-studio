FALSE-POSITIVE

Cluster new-p21-228: "`clipLauncher()` allocates a SessionGridView with no parent and MainWindow
never deletes m_clipLauncher" (src/gui/MainWindow.cpp, finding line 0).

## Verdict

The allocation is syntactically unparented, but it is immediately reparented in the shipped
startup path, so Qt destroys the grid with the main window. There is no leak, and nothing in
`~MainWindow()` needs to delete `m_clipLauncher` — deleting it there would double-free against
the parent-implied deletion. No product code changed.

## Evidence (file:line, read this session)

1. **The allocation the finding quotes.** `src/gui/MainWindow.cpp:1481-1485`:
   `if( m_clipLauncher == nullptr ) { m_clipLauncher = new SessionGridView; }` — yes, no parent
   argument. The member is a raw pointer, `include/MainWindow.h:237`
   (`SessionGridView* m_clipLauncher = nullptr;`). (Line numbers moved since the scout read:
   the scout cited 1475; the allocation is at 1483 on this branch.)
2. **The only production caller immediately mounts it.** `src/gui/MainWindow.cpp:748`, inside
   `finalize()`: `m_shell->mount(QStringLiteral("launcher"), clipLauncher());` — right beside
   the parallel mounts for arranger/detail/automation/pattern/mixer (lines 739-747) and the
   inspector/devices single-line mounts (749-750), all relying on the same reparenting.
3. **Normal startup always runs that mount.** `src/gui/GuiApplication.cpp:263`:
   `m_mainWindow->finalize();` in the `GuiApplication` constructor; `MainWindow`'s constructor
   is private (`include/MainWindow.h:238`), so no in-tree path builds a `MainWindow` without
   this mount.
4. **Mounting reparents into a shell-owned panel.** `src/gui/shell/Shell.cpp:300-303`
   (`Shell::mount` → `frame->setContent(content)`) and `src/gui/shell/ShellPanel.cpp:96-108`
   (`content->setParent(this)`), so the grid becomes a child of the launcher `ShellPanel`.
   `include/ShellPanel.h:41-46` documents exactly this contract: a mounted editor "is
   destroyed with the main window".
5. **The panel is a MainWindow descendant.** Panels are created under `m_parking`, a child of
   `Shell` (`src/gui/shell/Shell.cpp:217,222`: `m_parking = new QWidget(this)`,
   `new ShellPanel(spec.id, spec.title, m_parking)`), and the shell itself is a child of the
   window (`src/gui/MainWindow.cpp:199`: `m_shell = new Shell( this )`). So the chain
   window → Shell → parking → launcher panel → SessionGridView means Qt deletes the grid when
   the (WA_DeleteOnClose, `MainWindow.cpp:193`) window dies.
6. **`~MainWindow()` does not delete it — and must not.** `src/gui/MainWindow.cpp:299-317`
   deletes the automation/note/piano/song editors (they must go before `Engine::destroy()`,
   the issue-#2015 ordering comment at line 307); the clip launcher is deliberately not in
   that list because, unlike those, it needs no pre-Engine ordering and is destroyed by the
   parent chain above. Adding `delete m_clipLauncher;` there would be a double delete.

The finding's premise — "unparented, therefore leaked" — misses step 2-5: the unparented
state lasts only from `new` to the mount on the next line of `finalize()`.

Residual fragility (not a defect on any shipped path): `clipLauncher()` is public
(`include/MainWindow.h:234`), so a hypothetical caller on a never-finalized `MainWindow`
would get an unparented grid. The constructor is private and only `GuiApplication` builds a
`MainWindow`, always finalizing it, so that path is unreachable in-tree. I did not harden it:
parenting the widget at allocation (`new SessionGridView(this)`) would then be reparented
again by `setContent`, which is harmless — but it changes code that is correct as shipped,
for a caller that cannot exist today. The pin test below guards the load-bearing link
(the mount) instead.

## What I added (pins the ownership the verdict rests on)

One slot in the existing `tests/src/gui/SessionSubSceneGridTest.cpp`
(`clipLauncherIsOwnedByTheLauncherPanel`, line 283), in a target already registered and
already driving the real `GuiApplication`/`clipLauncher` (test callers at lines 161, 192, 235;
compare `tests/src/gui/SessionGridEnterHoldTest.cpp:123`, which takes clipLauncher() the same
way and also relies on the mount).

- `grid->parentWidget() == window.shell()->panel("launcher")` — the exact reparenting the
  finding missed (`Shell::panel`, `include/Shell.h:72`).
- `launcher->content() == grid` — the panel tracks it as its content (`include/ShellPanel.h:59`).
- `window.isAncestorOf(grid)` — the full chain to the window, so deleting the window deletes
  the grid.

It is not a regression test for a live bug (none exists), so the red/green proof is the
mutation check below. No new file, so `tests/fork-sources.txt`, `tests/all-sources.txt`,
`tests/CMakeLists.txt` and `tests/upstream-modifications.txt` are unchanged (the gate confirms:
`feature-check-1.log`).

## Commands and exit codes

Mutation check (proves the pin catches the leak shape): replaced the mount at
`src/gui/MainWindow.cpp:748` with `(void)clipLauncher();`. Restored by editing it back;
`git diff` is empty for `src/gui/MainWindow.cpp` and `src/gui/shell/ShellPanel.cpp` (see
below). Negative control: removing only `content->setParent(this)` from
`ShellPanel::setContent` did NOT fail the pin, because `m_body->addWidget(content)`
(`ShellPanel.cpp:104`) reparents into the layout's widget anyway — so that line is redundant
defence, not the load-bearing link; the mount is.

| Step | Command | Log | EXIT |
|---|---|---|---|
| Build, new slot | `cmake --build build --target SessionSubSceneGridTest -j4` | `logs/build-1.log` | 0 |
| Pass on current code | `ctest -R '^SessionSubSceneGridTest$' --output-on-failure` (from `build/tests`) | `logs/test-1.log` | 0 (1/1, 4.58 s) |
| Mutation build (setParent removed; control) | `cmake --build build --target SessionSubSceneGridTest -j4` | `logs/build-2-mutation.log` | 0 |
| Mutation control run (expect PASS: addWidget also reparents) | `./SessionSubSceneGridTest clipLauncherIsOwnedByTheLauncherPanel` (in `build/tests`) | `logs/test-2-mutation.log` | 0 |
| Mutation build (mount removed) | `cmake --build build --target SessionSubSceneGridTest -j4` | `logs/build-3-mutation.log` | 0 |
| Mutation run (expect FAIL) | `./SessionSubSceneGridTest clipLauncherIsOwnedByTheLauncherPanel` (in `build/tests`) | `logs/test-3-mutation.log` | 1 |
| Restored build (+ MainWindowTest) | `cmake --build build --target SessionSubSceneGridTest MainWindowTest -j4` | `logs/build-4-restore.log` | 0 |
| Restored run | `ctest -R '^(SessionSubSceneGridTest\|MainWindowTest)$' --output-on-failure` (in `build/tests`) | `logs/test-4-green.log` | 0 (2/2 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/feature-check-1.log` | 0 (RESULT: PASS, 8/8 rows) |

The mutation failure, from `logs/test-3-mutation.log`:

```
FAIL!  : SessionSubSceneGridTest::clipLauncherIsOwnedByTheLauncherPanel() Compared QObject pointers are not the same
   Actual   (grid->parentWidget())                 : <null>
   Expected (static_cast<const QWidget*>(launcher)): lmms::gui::ShellPanel/"shellPanel_launcher"
   Loc: [../../tests/src/gui/SessionSubSceneGridTest.cpp(290)]
```

That `<null>` parent is precisely the leak the finding describes — it appears only when the
mount is removed, proving the shipped mount is what owns the widget.

`git diff --stat` at the end (EXIT=0): 1 file changed, `tests/src/gui/SessionSubSceneGridTest.cpp`,
19 insertions. No product file changed; both mutations were restored.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Not applicable as a fix RED/GREEN: the verdict is FALSE-POSITIVE and no product line changed,
  so there is no fix to revert (procedure step 4b's patch round-trip does not apply — the
  "product change" is the absence of one). The mutation check above is the equivalent proof:
  with the mount removed, `./SessionSubSceneGridTest clipLauncherIsOwnedByTheLauncherPanel`
  exits 1 (`logs/test-3-mutation.log`); restored, `ctest -R '^SessionSubSceneGridTest$'` and
  `ctest -R '^(SessionSubSceneGridTest|MainWindowTest)$'` exit 0 (`logs/test-1.log`,
  `logs/test-4-green.log`).
- **Deterministic.** The slot has no wall-clock, sleep, timer or race: it reads
  `parentWidget()`, `content()` and `isAncestorOf()` on the already-mounted grid inside the
  running `GuiApplication` the fixture built (`guitest::startGui`, `GuiTestApplication.h:42`).
  No timestamps are injected because none are needed — the assertion is on QObject parentage,
  synchronous at the call site.
- **Fix at the cause and complete.** Not applicable: no fix is made. Completeness for the
  verdict: every allocation site (`MainWindow.cpp:1483`, the only `new SessionGridView` for
  `m_clipLauncher`), every caller (`finalize()` mount at `:748`; test callers obtain the
  already-mounted grid), and every sibling mount (:739-750, same `setContent` reparenting,
  same contract) was checked and stays consistent. The destructor's explicit-delete list
  (:309-312) was checked: clipLauncher is correctly absent from it.
- **No collateral damage.** No product code changed; saved projects load exactly as before.
  The only change is one test slot in an existing registered target, so no registration,
  gate limit or baseline moved (`logs/feature-check-1.log`, 8/8 PASS).
- **FALSE-POSITIVE evidence.** `src/gui/MainWindow.cpp:1483` (unparented allocation),
  `:748` (immediate mount), `:199` (shell is a window child), `:299-317` (destructor, no
  explicit delete needed); `src/gui/shell/Shell.cpp:217,222` (panels under shell-owned
  parking), `:300-303` (`mount` forwards to `setContent`); `src/gui/shell/ShellPanel.cpp:96-108`
  (`setContent` reparents); `include/ShellPanel.h:41-46` (documented "destroyed with the main
  window" contract); `src/gui/GuiApplication.cpp:263` (startup always finalizes).

## Other findings

None.
