FIXED

# Cluster new-p15-201: Enter immediately released Gate and Repeat clips (round 2)

Round 1 fixed the reported bug (one Enter synthesized a whole click, so a Gate/Repeat cell was let go in
its launch's event). Round 2 answers the two review points on top of that commit:

1. **not-fixed - a held cell was not the one released after a focus change.** Round 1 released "the button
   that received the key-up", so `Right` during a hold left the launched cell playing. Now the grid
   remembers *which* cell Enter pressed (`include/SessionGridView.h:188-191`) and lets go of that cell
   wherever the focus is (`src/gui/SessionGridKeys.cpp:86-102`). A focus-out (`:50-54`) and a rebuild
   (`src/gui/SessionGridView.cpp:166`) let it go as well, because in both the key-up can no longer arrive.
2. **test-proves-nothing - the capture did not exercise Enter.** It now does:
   `tests/src/gui/SessionGridEnterHoldTest.cpp:121` drives the real application (`GuiTestApplication`,
   the shell a person uses) with real `QKeyEvent`s on the real cell button and captures both states through
   the `window.screenshot` command - no `session.launch_slot` from the driver. The log records the painted
   state each capture shows: `held cell: Track 1, scene 1: kick, playing`, then
   `released cell: Track 1, scene 1: kick`.

## What was wrong (evidence)

- `src/gui/SessionGridView.cpp:210` connects a cell's `pressed` to `launchCell` (`session.launch_slot`) and
  `:211-215` connects its `released` to `session.release_slot` plus a redraw: a hold is a press followed,
  later, by a release.
- The pre-fix handler called `button->click()` on Enter (the patrol's line), which emits `pressed` and
  `released` together, so `session.launch_slot` was immediately followed by `session.release_slot`.
  `src/core/ControlCommandsSessionPerform.cpp:286-287` registers `session.release_slot` as "the release half
  of a press, which stops a Gate cell and ends a Repeat cell's retriggering", and
  `src/core/SessionScheduler.cpp:113-118` / `:134-160` show the held launch that never gets an audio period.
  Verdict: REAL.
- The review's second defect, reproduced in this session before any fix: with round 1 in place, pressing
  Enter on gate cell (0,0), moving the focus with `Right`, then releasing Enter emitted `released` on the
  newly focused cell and none on (0,0) - the launched cell stayed playing. The new case failed with
  `'gateReleased.count() == 1' returned FALSE` (`tests/src/gui/SessionGridViewTest.cpp:307`, log `004`).

## The fix

- `src/gui/SessionGridKeys.cpp:48-65` (`keyboardButton`): Return/Enter is the two halves of one press, as
  Space already is for a `QAbstractButton`. Key-down records the cell and presses it; key-up lets go of
  *that* cell; auto-repeat of either half is swallowed. A `FocusOut` lets the held cell go and is passed on
  (the button still hears its own focus-out). Scene and stop buttons - whose whole action is a click - keep
  `button->click()` on the key-down.
- `src/gui/SessionGridKeys.cpp:68-83` (`pressKey`): a press whose key-up was lost lets the stale hold go
  first, straight through the command and with no redraw (a refresh there could rebuild the grid and
  invalidate the iterator mid-press), then records the new cell.
- `src/gui/SessionGridKeys.cpp:86-102` (`releaseHeldCell`): clears the record *before* acting, so no path
  can release twice; emits the held cell's own `released` signal, which is the same connection the mouse
  runs (its handler sends the command and redraws). The command is used directly only when there is no
  button left to hear it, and a rebuild passes `throughButton=false` precisely so the button on its way out
  cannot refresh from inside the rebuild it is part of.
- `src/gui/SessionGridView.cpp:166` (`rebuild`): lets the held cell go at the top, before any button is
  replaced, so a grid resize or a size change cannot strand a held clip. `:496-506` (`eventFilter`) hands
  focus and key events to the helper; its path for other keys is unchanged.
- `include/SessionGridView.h:142-146` declares the three helpers and `:188-191` the held-cell address.
- `src/gui/SessionGridKeys.cpp` is a new file because Gate 7's per-file length ratchet went red with the
  round-2 code in place (`NEW: new file over 500 lines: src/gui/SessionGridView.cpp (526)`, log `022`);
  splitting is the remedy the codebase already uses (`SessionGridSelect.cpp`, `SessionGridDrop.cpp`,
  `SessionGridCells.cpp`). The file holds only this round's functions; no existing code moved. Registered in
  `src/gui/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt` and the divergence ledger.

## Regression tests

- `tests/src/gui/SessionGridViewTest.cpp:273` `enterReleasesTheHeldCellWhereverTheFocusWent` - the focused
  regression for the review's sequence, on a standalone grid, deterministic:
  * Enter down on gate cell (0,0) → `released == 0`;
  * `Right` moves the focus to (1,0) → **`gateReleased == 1`** (the cell Enter pressed lets go), and (1,0)
    got no release; the real key-up then lands on (1,0) and releases nothing more;
  * focus to a scene button (leaves the grid) while (1,0) is held → `nextReleased == 1`;
  * Enter down on (0,0) again, then `session.set_grid` 2 x 3 and `refresh()` (a rebuild) → the engine's
    column goes idle (`QTRY playingScene(0) == -1`), so the held clip really stops.
- `tests/src/gui/SessionGridViewTest.cpp:216` `enterHoldsACellUntilTheKeyComesUp` (round 1, unchanged) -
  the hold itself: press, auto-repeat swallowed, release, engine held then idle, and the mouse's own halves.
- `tests/src/gui/SessionGridEnterHoldTest.cpp:121` `enterHoldsAndReleasesTheCellItPressed` - the real
  application: a real Enter key press holds the real cell (`pressed == 1`, `released == 0`, engine playing,
  painted name ends ", playing"), the capture is taken, the key-up releases it (`released == 1`, engine
  idle, painted name without "playing"), the second capture is taken.

Test matrix:

| Path | Covered by |
|---|---|
| normal hold and release | `enterHoldsACellUntilTheKeyComesUp`; `enterHoldsAndReleasesTheCellItPressed` |
| focus change during a hold (the review's sequence) | `enterReleasesTheHeldCellWhereverTheFocusWent`, first block |
| focus leaves the grid / loss of focus | same case, second block (focus to a scene button) |
| reconfiguration: grid rebuild | same case, third block (`set_grid` 2 x 3, then `refresh()` → rebuild) |
| release without a press | `src/core/SessionScheduler.cpp:371-374` ("a Gate release never seen by a press" is a no-op); the key-up on the newly focused cell asserts it releases nothing |
| exhaustion | unchanged: `session.launch_slot`/`release_slot` still answer `Refused` "the session command queue is full"; this fix adds no queue traffic |
| audio thread | no change: GUI-thread event handling that emits widget signals whose handlers invoke the existing lock-free command queue |
| supported platforms | Qt 5/Qt 6: `QKeyEvent::isAutoRepeat`, `Qt::Key_Return/Enter`, `QEvent::FocusOut`, a signal emission; no Qt-6-only API |

## Commands and exit codes

Every command below was run in this session; the log named is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-201.r2/logs/` and ends with the recorded `EXIT=` line.
CTest commands ran from `build/tests`.

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| RED build, first attempt | `cmake --build build --target zene SessionGridViewTest -j4` | 2 | `001-build-red.log`: the test itself did not compile yet - `SessionGridViewTest.cpp:303:47: error: invalid conversion from 'const QEvent*' to 'QEvent*'` (a cast in the new test); fixed in the test, not the product |
| RED build, second attempt | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | `003-build-red.log` |
| RED run | `ctest -R '^SessionGridViewTest$' --output-on-failure` | **8** | `004-test-red.log`: `enterReleasesTheHeldCellWhereverTheFocusWent` FAILS at `SessionGridViewTest.cpp:307`; 17 other cases pass |
| GREEN build | `cmake --build build --target zene SessionGridViewTest SessionGridEnterHoldTest -j4` | 0 | `008-build-green.log` |
| GREEN run | `ctest -R '^(SessionGridViewTest\|SessionGridEnterHoldTest)$' --output-on-failure` | 0 | `009-test-green.log`: 2/2 targets, 620 and 621 Passed |
| reversal 4b: reverse the product patch | `git diff HEAD -- src/gui/SessionGridView.cpp src/gui/SessionGridKeys.cpp include/SessionGridView.h src/gui/CMakeLists.txt > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `027-reverse-apply.log`; `git status` shows the worktree hunks reversed |
| rebuild without the fix | `cmake --build build --target zene SessionGridViewTest SessionGridEnterHoldTest -j4` | 0 | `028-build-red4b.log` |
| run without the fix | `ctest -R '^(SessionGridViewTest\|SessionGridEnterHoldTest)$' --output-on-failure` | **8** | `029-test-red4b.log`: the same case, same assertion, `Loc 307`; 621 (hold/release, fixed in round 1 and still committed) passes |
| restore | `git apply .../logs/fix.patch` | 0 | `030-reapply.log`; `git status` shows the tree restored |
| rebuild with the fix | `cmake --build build --target zene SessionGridViewTest SessionGridEnterHoldTest -j4` | 0 | `031-build-green4b.log` |
| run with the fix | `ctest -R '^(SessionGridViewTest\|SessionGridEnterHoldTest)$' --output-on-failure` | 0 | `032-test-green4b.log`: both targets Passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `026-feature-check.log`: all eight rows PASS (`complexity`, `file-length`: "no new item in your files") |

## GUI evidence (this change is under `src/gui`)

The control surface has no verb that injects a keystroke, so the Enter interaction is driven inside the
real application by the new test, and the images come from the same `window.screenshot` command an agent
would use. Both states are asserted in words from the painted widget before each capture.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| GUI harness: real shell, real Enter, both captures | `cd build/tests && QT_QPA_PLATFORM=offscreen ZENE_CLUSTER_SHOT_DIR=.../logs ./SessionGridEnterHoldTest` | 0 | `025-gui-capture.log`: `held cell: Track 1, scene 1: kick, playing`, `capture ...hold.png: ok=true bytes=129570`, `released cell: Track 1, scene 1: kick`, `capture ...release.png: ok=true bytes=133741`, `Totals: 3 passed, 0 failed` |
| Control-socket session transcript on the rebuilt `zene` | `cd <worktree> && QT_QPA_PLATFORM=offscreen python3 tests/control-session-lifecycle-transcript.py build/zene` | 0 | `037-gui-harness-session.log`: `PASS: session.* slot lifecycle control-surface transcript (every check held)`, `EXIT=0` |

- `logs/cluster-new-p15-201-hold.png`: 1600x1000, 129570 bytes, sha256
  `e97cd9ce2449e4a1c12c1c1c4a1fa348e5f2da7d651c9bef8e963c83b932864c` - Enter down: the main window with the
  kick cell of scene 1 painted as playing (the test asserted `..., playing` on the painted name and the
  engine's column at scene 0 before taking it).
- `logs/cluster-new-p15-201-release.png`: 1600x1000, 133741 bytes, sha256
  `1a6100b0f044168fce0e68af4ad55b8412c73b4ee62828095a474ad5b5cdf460` - Enter up: the same window with the
  cell's playing state gone (asserted: the painted name no longer contains "playing" and the engine's
  column is idle) before taking it.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** The
  focused case `enterReleasesTheHeldCellWhereverTheFocusWent` failed before any fix (`004-test-red.log`,
  exit **8**), failed again with the product hunks reversed (`029-test-red4b.log`, exit **8**, same
  assertion, `Loc 307`), and passed restored (`032-test-green4b.log`, exit **0**). The reversal patch and
  both `git apply` calls exited 0. Note stated plainly: the reversal covers the round-2 product change
  only - the round-1 fix is already committed on this branch, which is why the hold/release GUI test
  (621) passes in the reversed run while the review's focus sequence (620) fails.
- **The test is deterministic: no wall-clock timing, sleeps or races (the seam it uses is QTest's
  key/focus delivery into the widget plus bounded polls of the engine's published column).** Every assertion that separates the
  defect from the fix is synchronous: `QApplication::sendEvent`/`QTest::keyClick` deliver the key or focus
  event, and the `QSignalSpy` counts on the real buttons are read immediately afterwards - the released
  cell is either the pressed one or it is not. The remaining steps are bounded polls of the real engine's
  published column (`QTRY_COMPARE_WITH_TIMEOUT(playingScene(...), ..., 3000)`, the file's established
  synchronisation hook; the engine renders on the Dummy device's own thread, so a GUI test cannot read its
  period synchronously) and `QTRY_VERIFY(next->hasFocus())` for the focus handover. No sleep, no fixed
  delay, no timestamps are injected because none is needed for the widget contract under test.
- **The fix is at the cause and complete.** Cause: the release was addressed to whoever had the focus
  instead of to the cell that was pressed. The pressed cell is now recorded once (`pressKey`), cleared
  before any release action (`releaseHeldCell`), and released through its own `released` signal - the same
  connection the mouse runs - so there is one path, not two. Siblings and callers checked: the mouse's
  press/release lambdas (`SessionGridView.cpp:210-215`) are unchanged and still run their own halves; the
  scene/stop/Stop All buttons (which connect `clicked`) still act once on the key-down; the arrow-key focus
  path still moves once per press (key-up of an arrow falls through to the base filter); `rebuild()` is the
  only place buttons die, and it lets the held cell go first; the auto-repeat swallow from round 1 is kept
  and covered. No command, id, schema or reversibility class changed, so the `ControlCommandsSnapshot`
  canary is not moved.
- **No collateral damage: old projects and saved data load as before, and no limit or check was added that
  could hit other callers.** No project file, save/load, schema, command or persistence code was touched, so
  nothing stored changes shape. No limit or check was added at all. The targets that include the changed
  header are the two launcher tests, and both pass (`009-test-green.log`, `032-test-green4b.log`); the
  control-socket session transcript that drives `session.*` through the socket was run again on the rebuilt
  binary and passed (`037-gui-harness-session.log`). Nothing new runs on the audio thread: the change is GUI-thread signal emission
  into the existing lock-free command queue (no allocation, lock, wait, I/O or logging on the audio path).
  Undo is untouched: launching and releasing are not project edits (`session.release_slot` is registered
  `mutating: false`), so no undo step is added, split or coalesced. Gate 7's file-length ratchet forced the
  keyboard half into `src/gui/SessionGridKeys.cpp`; that is a move of this round's own code, registered in
  both scope manifests and the divergence ledger, and the gates are green (`026`).
- **Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The historical line is now
  `src/gui/SessionGridKeys.cpp:48-65`; the code that showed both defects is exercised by the RED runs above.

## Other findings

- None fixed here. The reviewer noted an untracked `Testing/` directory that predates the review; it is not
  part of this change and was left untouched (`git status` lists only this cluster's files).

## Files committed

- `include/SessionGridView.h`
- `src/gui/SessionGridView.cpp`
- `src/gui/SessionGridKeys.cpp` (new: this round's keyboard half, split for Gate 7)
- `src/gui/CMakeLists.txt`
- `tests/src/gui/SessionGridViewTest.cpp`
- `tests/src/gui/SessionGridEnterHoldTest.cpp` (new: the real-application Enter capture)
- `tests/CMakeLists.txt`
- `tests/fork-sources.txt`
- `tests/all-sources.txt`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p15-201.md`
