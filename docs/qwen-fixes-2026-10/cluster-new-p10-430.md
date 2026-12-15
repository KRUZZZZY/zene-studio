FIXED

# Cluster new-p10-430 - Tool-window geometry may never be remembered

Luna's patrol (BUG 7, `src/gui/ToolWindowMemory.cpp:145` as found): the event filter is installed on
`content`, but it stores geometry only when the watched widget `isWindow()`; a listed tool content
reparented into a window wrapper therefore never has its geometry stored. The brief's scout called this
FALSE-POSITIVE for the production toggle path. Verified this session: the scout is right about the
toggle path and wrong that nothing is lost — the legacy `detach()` path makes a tool its own window
without ever remembering it, and the watcher silently no-ops for any wrapper-hosted tool. Verdict:
REAL (latent in the toggle path, live in the detach path), fixed at the cause.

## Verdict: REAL

Evidence, read this session:

- The finding's code, confirmed: `src/gui/ToolWindowMemory.cpp:168` (as found) installed the filter on
  `content`, and `:80` stored only `if (window->isWindow() && window->isVisible() && normal)` where
  `window` was the watched widget. A content inside a wrapper is not a window (`QWidget::isWindow()`
  returns true only for an independent window; probed this session, `probe.log`), and wrapper
  Move/Resize events never reach a filter installed on the content at all.
- Why the scout's toggle path works today (not disputed): `src/gui/MainWindow.cpp:209` always enables
  `SubWindow::setFloatOutsideWorkspace(true)`; `src/gui/SubWindow.cpp:207` routes `setVisible(true)`
  through `floatOut()`; `floatOut()` sets `Qt::Window` on the content itself
  (`SubWindow.cpp:384`) before `toolwindows::remember(content)` (`:398`), so watched == window and
  `isWindow()` passes. `MainWindowTest::hidingAFloatingEditorTakesItsWindowFrameWithIt` asserts
  `rack->window() == rack` on this path.
- The live failure the scout named but did not fix: `SubWindow::detach()` (`SubWindow.cpp:353-373`)
  also promotes the content to its own top-level window (`Qt::Window` at `:368`) but never calls
  `remember()` or `placeRemembered()`. It is reachable: every `SubWindow` is detachable by default
  (`SubWindow.h`/`SubWindow.cpp:86` `m_isDetachable{true}`), the detach button connects to it
  (`SubWindow.cpp:117`), `window.detach_all`/`attach_all` reach it through
  `MainWindow::detachAllSubWindows` → `SubWindow::setDetached` (`MainWindow.cpp:825`, `:848-851`),
  and `detachbehavior=detached` reaches it from `showEvent` (`SubWindow.cpp:227`). With the
  float-outside flag off (any build or test that does not force it on), a detached tool's moves were
  lost forever. Reproduced over the real GUI before the fix (RED below).
- The wrapper case reproduced the same way: remember the real rack, reparent it into a fresh
  `QWidget(Qt::Window)` wrapper (the `ShellFloating.cpp:274` pattern, `frame->setParent(own)` with
  the filter on `own` at `:278`), move the wrapper — nothing was stored. Also RED below.

## Fix (smallest change at the cause)

`src/gui/ToolWindowMemory.cpp` — the `Watcher` now follows the content's actual top-level window:

- It is parented to the content and installed on the content (for `ParentChange`) and, when different,
  on `content->window()` (for Move/Resize). On `ParentChange` it moves the filter to the new window
  (`followWindow()`), so reparenting after `remember()` is observed. `QPointer` guards both pointers:
  a wrapper that dies first removes the filter automatically; the watcher dies with the content.
- `eventFilter` resolves `watched->window()` and stores that window's geometry, keeping the existing
  visible-and-normal (not maximised/minimised/fullscreen) gate and the synchronous
  `ui/tools.geometry` write. Normal case unchanged: content is its own window, one filter, same events.
- `remember()` dedups on the content (one watcher per content, wherever it currently filters) and is
  null-safe (the old code dereferenced `content` before the key check could return).

`src/gui/SubWindow.cpp` — `detach()` now restores the saved place via `placeRemembered()`, falling
back to the MDI-derived position when none is saved, then calls `toolwindows::remember(widget())` —
the same order `floatOut()` uses (restore/place first, remember second, so the restored spot is not
recorded as a user move). Round 1 saved on detach but never restored there (reviewer: not-fixed);
round 2 adds the restore. `attach()` needed no change: with float-outside on it early-returns
(`SubWindow.cpp:403`); with it off, a re-attached tool is no longer a window, so the watcher stores
nothing (`isWindow()` gate on `window()` — now the MDI area frame — plus the visible-window check;
the stored place simply stops updating, exactly as before for the float path).

`include/ToolWindowMemory.h` — `remember()`'s doc now states the watcher lives on
`content->window()` and follows it.

`tests/upstream-modifications.txt` — one clause appended to the existing `SubWindow.cpp` entry for the
`detach()` change (the file is inherited-modified; `ToolWindowMemory.*` are fork-NEW, already in
`tests/fork-sources.txt`, no new file added, list ends with a newline).

### Callers and siblings checked

| Caller / sibling | Path | Effect |
| --- | --- | --- |
| `SubWindow.cpp:398` `floatOut()` → `remember()` | the four `window.toggle` tools | unchanged behaviour (content is its own window); `placeRemembered()` before `remember()` order kept. Covered by `ShellSecondScreenTest::aToolWindowOnARemovedMonitorOpensOnTheNearestScreen` and `MainWindowTest::hidingAFloatingEditorTakesItsWindowFrameWithIt`, both passing. |
| `SubWindow.cpp` `detach()` → `placeRemembered()` + `remember()` (new) | detach button, `window.detach_all`, `detachbehavior=detached`, `setDetached(true)` | a detached tool's moves/resizes are remembered and its saved place restored on a later detach, like a floated one; no saved place falls back to the MDI-derived position. Restore runs before `remember()`. |
| `SubWindow::attach()` (`:401`) | float-outside off | watcher stays installed on the content but stores nothing while attached (window is the MDI frame, not a tool window the user moves; the `isVisible()`/normal gate and `window()` resolution leave the saved place untouched). No change needed; behaviour identical to before for the float path's own attach guard. |
| `ShellFloating::detachPanel` (`ShellFloating.cpp:268-278`) | shell panels (not tools) | untouched; already installs its `FloatWatcher` on the wrapper `own`. The parallel correct pattern the fix now matches. |
| `placeRemembered()` (`ToolWindowMemory.cpp:148`) | restore on float-out | unchanged: sets the content's geometry with global coordinates, correct because float-out promotes the content first. A wrapper-hosted tool would need the wrapper placed instead, but no production path hosts a listed tool in a wrapper (see Other findings). |
| `store()` / saved format | `ui/tools.geometry` JSON | unchanged keys and shape; old configs load identically. |
| Audio thread / undo / commands | — | no process/render/play code touched; no new control command; no undo step. The watcher runs on the GUI thread only, as before. |

## Regression tests

Both in `tests/src/gui/ShellSecondScreenTest.cpp` (the existing two-screen GUI target that already
starts the real application and drives `window.toggle` tools; the first home tried,
`MainWindowTest.cpp`, crossed the 500-code-line file-length gate — gates-1.log FAIL, gates-2.log PASS
after the move). No sleeps: moves/resizes deliver synchronous Move/Resize events, then
`toolwindows::remembered()` is compared against the window's own `geometry()` (what `store()` records).

| Path | Test | What it proves |
| --- | --- | --- |
| Failure (live): detached tool never remembered/restored | `aDetachedToolWindowIsRemembered` (`ShellSecondScreenTest.cpp`) | Real rack frame detached via `SubWindow::detach()` with float-outside off, moved/resized: remembered `controller_rack` place equals the window's geometry; hiding then moving must not overwrite; reattach, move elsewhere in the frame, detach again: window restored at the saved geometry (`fitted` to its screen). Without the full fix: `!place.isEmpty()` FALSE. With save-but-no-restore (round 1): restoration QCOMPARE fails (landed at the MDI spot). |
| Failure (finding's case): wrapper-hosted tool | `aToolInAWindowWrapperIsRemembered` | Real rack remembered, reparented into a fresh `Qt::Window` wrapper (frame link dropped via `setWidget(nullptr)` so `floatOut()` cannot re-promote it — measured this session), wrapper moved: remembered place equals the wrapper's geometry. Without the fix: `!place.isEmpty()` FALSE. |
| Normal path (unchanged) | existing `hidingAFloatingEditorTakesItsWindowFrameWithIt`, `aToolWindowOnARemovedMonitorOpensOnTheNearestScreen`, `aWindowThatIsNoToolFloatsAsBefore` | toggle/float/restore behaviour byte-identical; still pass. |
| Exhaustion | — | no counter/queue/budget added; one watcher per content by dedup (asserted in the wrapper test: watcher is a direct child of the content). |
| Reconfiguration | the wrapper test's reparenting after `remember()` | the watcher follows `ParentChange` to the new window — monitor/window-manager topology changes are just reparentings of this kind; `screenFor`/`fitted` untouched. |
| Audio thread | not involved | GUI-thread event filter only; no allocation/lock/wait/log in any realtime path. |
| Platforms | product change | `QPointer`, `QWidget::window()`, `QEvent::ParentChange` are Qt 5.15 + MSVC safe; no Qt-6-only API. The test fixture needs the offscreen two-screen config, same prerequisite as the existing target. |

Screenshot proof (src/gui change), revised per round-2 review (window-only crops proved nothing):
when `ZENE_GUI_PROOF_DIR` is set, each test captures the whole two-screen desktop (`desktopImage`,
the grab the float-out evidence already uses) right after its geometry assertions, plus the product's
own `window.screenshot` (`window=active`) of the driven window. Opened and checked this session:
`detached-rack.png` shows the rack at its saved place on the left screen; `redetached-rack.png` shows
it restored at the same saved place after reattach+detach-again; `wrapped-rack.png` shows it inside
the moved wrapper. Command: `cd build/tests &&
QT_QPA_PLATFORM="offscreen:configfile=<shots>/screens.json" ZENE_GUI_PROOF_DIR=<shots>
./ShellSecondScreenTest aDetachedToolWindowIsRemembered aToolInAWindowWrapperIsRemembered` EXIT=0
(`test-5-shots.log`, r2 logs); sha256 in `proof.json`.

## Round 2 (reviewer send-back)

- **[not-fixed] restore on detach**: `detach()` derived its position from the current frame
  (`SubWindow.cpp:359`) and moved there (`:372`) without `placeRemembered()`. Fixed: restore via
  `placeRemembered()` first, MDI fallback when no place is saved, then `remember()` — the
  `floatOut()` order. Round-1-only RED (save, no restore): restoration assertion landed at
  `QRect(32,32 …)` vs saved `QRect(900,122 …)`, EXIT=1 (`test-3-norestore-red.log`, r2 logs).
- **[test-proves-nothing] screenshots**: replaced window-only crops with whole-desktop grabs taken
  beside the geometry assertions (saved place, restored place, wrapper move), each paired with the
  product's `window.screenshot` of the driven window. Opened and checked (see above).

## Commands (EXIT codes from this session's logs)

`<L>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-430.r1/logs` (round 1);
`<L2>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-430.r2/logs` (round 2).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (tests first, unmodified product) | `cmake --build build --target MainWindowTest -j4 > <L>/build-15-red.log` | 0 |
| RED run (both new tests fail: never remembered) | `QT_QPA_PLATFORM=offscreen ./MainWindowTest aDetachedToolWindowIsRemembered aToolInAWindowWrapperIsRemembered > <L>/test-14-red.log` | **2** |
| GREEN build | `cmake --build build --target MainWindowTest -j4 > <L>/build-17-green.log` | 0 |
| GREEN run | same two tests `> <L>/test-16-green.log` | 0 |
| App build | `cmake --build build --target zene -j4 > <L>/build-18-zene.log` | 0 |
| Families (first home) | `ctest -R "MainWindowTest|ShellHomesTest|ShellSecondScreenTest" > <L>/test-17-families.log` | 0 (3/3) |
| 4b: product diff saved | `git diff -- <3 product files> > <L>/fix.patch` | 0 |
| 4b: reverse-apply + rebuild | `git apply -R <L>/fix.patch` / rebuild MainWindowTest | 0 / 0 |
| 4b: RED without fix | two tests `> <L>/test-18-reverted-red.log` | **2** |
| 4b: reapply + rebuild | `git apply <L>/fix.patch` / rebuild | 0 / 0 |
| 4b: GREEN with fix | two tests `> <L>/test-19-restored-green.log` | 0 |
| Tests moved (file-length gate) | `git checkout HEAD -- tests/src/gui/MainWindowTest.cpp`; tests re-added in ShellSecondScreenTest.cpp | 0 |
| GREEN in new home | build + two tests `> <L>/test-21-moved-green.log` | 0 |
| 4b redo: reverse-apply + rebuild | `git apply -R <L>/fix.patch` / rebuild ShellSecondScreenTest | 0 / 0 |
| 4b redo: RED without fix | two tests `> <L>/test-22-reverted-red.log` | **2** |
| 4b redo: reapply + rebuild zene/test/families | `git apply <L>/fix.patch` / builds | 0 |
| 4b redo: GREEN with fix | two tests `> <L>/test-23-restored-green.log` | 0 |
| Families (final) | `ctest -R "MainWindowTest|ShellHomesTest|ShellSecondScreenTest" > <L>/test-24-families.log` | 0 (3/3 Passed) |
| Screenshot run | see above `> <L>/test-25-shots.log` | 0 |
| Gates (first, MainWindowTest home) | `feature_check.py <wt> > <L>/gates-1.log` | **1** (file-length NEW: MainWindowTest.cpp 598) |
| Gates (after move) | `feature_check.py <wt> > <L>/gates-2.log` | 0 (8/8 PASS) |
| Gates (final, after upstream entry) | `feature_check.py <wt> > <L>/gates-3.log` | 0 (8/8 PASS) |
| **Round 2** GREEN (restore added) | build + two tests `> <L2>/test-1-green.log` | 0 |
| Round 2 4b: full product patch saved/reverse-applied | `git diff c0482f9ec4 -- <3 product files> > <L2>/fix.patch` / `git apply -R` / rebuild | 0 / 0 / 0 |
| Round 2 RED without fix | two tests `> <L2>/test-2-reverted-red.log` | **2** |
| Round 2 RED with save-but-no-restore (round-1 detach) | restore line removed, rebuild, detach test `> <L2>/test-3-norestore-red.log` | **1** (restoration QCOMPARE) |
| Round 2 GREEN restored | reapply + rebuild `zene`/tests + two tests `> <L2>/test-4-green2.log` | 0 |
| Round 2 screenshot run (desktop grabs) | `<L2>/test-5-shots.log` | 0 |
| Round 2 families | `ctest -R "MainWindowTest|ShellHomesTest|ShellSecondScreenTest" > <L2>/test-6-families.log` | 0 (3/3 Passed) |
| Round 2 gates | `feature_check.py <wt> > <L2>/gates-1.log` | 0 (8/8 PASS) |

## Self-check

- **Decision with evidence**: REAL — detach path live (`SubWindow.cpp:368` promotes without
  remembering; RED `test-22-reverted-red.log` EXIT=2), wrapper case as found
  (`ToolWindowMemory.cpp:80` gate + filter on content; RED same log). Toggle path works today for
  the scout's reason (`SubWindow.cpp:384` before `:398`, `MainWindow.cpp:209`) and did not need the
  finding's scenario to be reachable in production to be a defect worth hardening: the contract in
  `include/ToolWindowMemory.h` ("each move or resize of the shown window is remembered") was false
  for two of the three ways a tool becomes a window.
- **Deterministic regression, fails without / passes with**: both tests RED EXIT=2 without the product
  patch, GREEN EXIT=0 with it, proven twice (first home `test-18/19`, final home `test-22/23`) via
  `git apply -R` / `git apply` of `<L>/fix.patch`; round 2 repeats it (`<L2>/test-2` EXIT=2,
  `<L2>/test-4` EXIT=0) plus the save-but-no-restore RED (`<L2>/test-3` EXIT=1) proving the new
  restoration assertion catches the round-1 gap. No sleeps, no wall clock: synchronous
  `move()`/`resize()` events, `processEvents()` only.
- **Fix at the cause, siblings consistent**: watcher follows `window()` (`ToolWindowMemory.cpp`),
  `detach()` restores then remembers (same order as `floatOut()`, MDI fallback preserved); checked
  `floatOut`, `attach`, `ShellFloating`, `placeRemembered`, `store` format — table above. No new
  public function, no new file, no control command.
- **No collateral damage**: saved `ui/tools.geometry` format unchanged; old places load and fit as
  before (`aToolWindowOnARemovedMonitorOpensOnTheNearestScreen` passes); non-tool windows still get
  no watcher (`aWindowThatIsNoToolFloatsAsBefore` passes); hidden/maximised windows still not stored
  (asserted in the detach test).
- **Realtime/undo/commands**: untouched paths; GUI-thread filter only; no command added (snapshot
  canary unmoved).
- **Registration and gates**: `ToolWindowMemory.cpp`/`.h` already fork-NEW; `SubWindow.cpp` entry
  extended in the same commit; `feature_check.py` 8/8 PASS EXIT=0 (`gates-3.log`), no FAIL left.
- **Skipped**: none. One evidence note: an intermediate RED iteration ran a stale binary after a
  failed build (`test-12-red.log`); it was discarded and re-run clean (`test-14-red.log` onward).
- **TSan**: not run (unavailable on this box, per brief). Race reasoning: watcher, filter install,
  `store()` and `ConfigManager` writes are all GUI-thread; `ParentChange` handling only moves the
  filter between windows on that thread; `QPointer` guards a wrapper/content dying in any order;
  no shared state crosses threads.

## Other findings

- No production path today hosts a listed tool inside a window wrapper, and `placeRemembered()`
  still places the *content* (`content->setGeometry(...)`, `ToolWindowMemory.cpp:160`): if a future
  wrapper-hosting of a tool lands (the `ShellFloating` pattern applied to tools), restore should
  place the wrapper (`content->window()`) instead. Noted, not fixed here — out of this finding's
  scope, and changing restore without a caller would alter behaviour for no live path.
- (Round 1 note, resolved in round 2: `detach()` restoring its saved place was deferred as beyond
  scope; the reviewer sent it back as not-fixed, and `detach()` now restores via `placeRemembered()`
  with the MDI-derived fallback, covered by the re-detach assertion.)
