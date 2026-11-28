FIXED

# Cluster new-p15-201: Enter immediately released Gate and Repeat clips

## What was wrong (evidence)

- `src/gui/SessionGridView.cpp:206` connects a cell's `pressed` to `launchCell` (`session.launch_slot`), and
  `src/gui/SessionGridView.cpp:207-211` connects its `released` to `session.release_slot` plus a redraw. A cell's
  hold is therefore a press signal followed, later, by a release signal - what the mouse delivers.
- Before this fix `SessionGridView::eventFilter` handled Enter with
  `if (!keyEvent->isAutoRepeat()) { button->click(); }` (the line the patrol cites at :501). `QAbstractButton::click()`
  emits `pressed` and `released` in the same call, so one Enter key-down produced `session.launch_slot` immediately
  followed by `session.release_slot`: the cell could never be held.
- The command contract says what that costs: `src/core/ControlCommandsSessionPerform.cpp:286-287` registers
  `session.release_slot` as "Let go of a cell: the release half of a press, which stops a Gate cell and ends a Repeat
  cell's retriggering", and `src/core/SessionScheduler.cpp:113-118` (press: `state.held = true`) with
  `src/core/SessionScheduler.cpp:134-160` (release from `LaunchPending` cancels the launch, from `Playing` stops it)
  show a Gate/Repeat launch that never gets its audio period. Verdict: REAL.

## The fix

- `src/gui/SessionGridView.cpp:505-524` (new `SessionGridView::enterKey`) and `include/SessionGridView.h:137-140`
  (its declaration): Return/Enter is now the two halves of one press, as Space already is for a `QAbstractButton`.
  Key-down emits the cell's own `pressed`; key-up emits its `released`; auto-repeat of either half is swallowed, so
  one hold is one press. A cell's press/release therefore run the same connections the mouse runs, and a Gate or
  Repeat cell plays for the whole hold. Scene and stop buttons - whose whole action is a click, not a press and a
  release - keep `button->click()` on the key-down (`src/gui/SessionGridView.cpp:517-521`).
- `eventFilter` (`src/gui/SessionGridView.cpp:492-502`) delegates Enter/Return to that helper before its KeyPress-only
  path, so a key-up no longer falls through to `neighbour()` (focus movement stays one step per press) and other keys
  are untouched. The helper's CCN is 8 and `eventFilter`'s is 9 (was 10), both under the gate's 10.

## Regression test

`tests/src/gui/SessionGridViewTest.cpp:216` `enterHoldsACellUntilTheKeyComesUp` (16 lines of assertions, three
helpers from the file's own namespace). It sets cell (0,0) to `mode: gate`, `quantisation: none`, constructs the real
`SessionGridView` (the test binary runs the real engine: `Engine::init(true)` starts the Dummy device), and then:

1. sends a real `QKeyEvent` KeyPress/Return to the real cell button and asserts, synchronously, `pressed == 1` and
   `released == 0` - the failure the patrol describes;
2. sends the auto-repeat KeyPress and asserts neither count moved;
3. polls the engine's published column (`session.get_state`'s `columns`, the same reading `theGridLaunchesAndStops…`
   uses) until track 0 reports scene 0 `playing` - the held clip really plays;
4. sends the KeyRelease and the auto-repeat KeyRelease, asserts `released == 1` (not two) and that the column goes idle;
5. drives the mouse's press and release on the same cell and asserts its own two halves still count 1 each.

Test matrix (what was confirmed to exist, and what the test covers):

| Path | Covered by |
|---|---|
| normal path (gate cell held, then let go) | steps 1-4 above; `playingScene(0)` is 0 while held, -1 after |
| failure path (release without a press) | `SessionScheduler.cpp:371-374`: "a release or stop is a no-op … in particular a Gate release never seen by a press"; the key-up path therefore cannot corrupt another cell's hold |
| exhaustion (command queue full) | unchanged: `session.launch_slot`/`release_slot` still answer `Refused` "the session command queue is full" (`ControlCommandsSessionPerform.cpp:69-72`); this fix adds no queue traffic |
| reconfiguration (grid rebuild) | `rebuild()` re-creates every button through `makeButton()`, which installs this filter; the helper resolves a cell by identity in `m_cells`, so a rebuilt grid works the same |
| audio thread | no change: the filter is GUI-thread code that only emits widget signals whose handlers invoke the existing lock-free command queue |
| supported platforms | Qt 5/Qt 6: only `QKeyEvent::isAutoRepeat`, `Qt::Key_Return/Enter` and a signal emission are used; no Qt-6-only API |

## Commands and exit codes

Every command below was run in this session; the log named is in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-201.r1/logs/` and ends with the recorded `EXIT=` line. CTest
commands ran from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| RED build (test in, product unfixed) | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | `015-build-red.log` |
| RED run | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 8 | `016-test-red.log`: `enterHoldsACellUntilTheKeyComesUp` FAILS at `released.count() == 0`; the other 16 cases pass |
| GREEN build | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | `017-build-green.log` |
| GREEN run | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 0 | `018-test-green.log` (1/1 target) |
| the new case alone | `./SessionGridViewTest enterHoldsACellUntilTheKeyComesUp` | 0 | `019-test-case-green.log`: `PASS`, totals 3 passed / 0 failed |
| family build (every target that includes the changed header) | `cmake --build build --target zene SessionGridViewTest SessionGridRecordTest SessionLibrarySaveTest SessionCellPlaybackMenuTest SessionSubSceneGridTest AccessibilityWalkTest TouchWorkspaceTest -j4` | 0 | `020-build-family.log` |
| family run | `ctest -R '^(SessionGridViewTest\|SessionGridRecordTest\|SessionLibrarySaveTest\|SessionCellPlaybackMenuTest\|SessionSubSceneGridTest\|AccessibilityWalkTest\|TouchWorkspaceTest)$' --output-on-failure` | 0 | `021-test-family.log`: 7/7 targets passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `028-feature-check.log`: all eight rows PASS (`complexity` and `file-length`: "no new item in your files") |

## Reversal proof (4b)

The product diff (header + source, not the test) was saved and reversed, the target rebuilt, and the same test run:

| Step | Command | EXIT | Log / result |
|---|---|---:|---|
| save and reverse | `git diff -- src/gui/SessionGridView.cpp include/SessionGridView.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `022-reverse-apply.log`; `git status` then showed only the test modified |
| rebuild without the fix | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | `023-build-red4b.log` |
| run without the fix | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 8 | `024-test-red4b.log`: 16 passed, 1 failed - `enterHoldsACellUntilTheKeyComesUp` again at `released.count() == 0` |
| restore | `git apply .../logs/fix.patch` | 0 | `025-reapply.log` |
| rebuild with the fix | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | `026-build-green4b.log` |
| run with the fix | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 0 | `027-test-green4b.log` (1/1 target) |

## GUI evidence (this change is under `src/gui`)

The changed entry point is a widget keyboard handler; the control socket has no verb that injects a keystroke (the
whole `window.*` group was listed: `get_state`, `screenshot`, `focus_panel`, … and no key/click command), so the
keystroke is driven by the Qt test above, against the real `QToolButton` in `SessionGridViewTest`, and the harness
below shows the state that press produces in the real binary.

| Step | Command | EXIT | Log |
|---|---|---:|---|
| GUI harness over the real binary and `window.screenshot` | `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-launcher-shot.py build/zene .../logs/cluster-new-p15-201-launcher.png` | 0 | `032-gui-screenshot.log`: every reply ok, `session.get_state` reports `columns: [{track 0, scene 0, phase "playing"}]` while held, screenshot 1600x1000 |
| the session.* GUI harness that already covers these ids | `QT_QPA_PLATFORM=offscreen python3 tests/control-session-lifecycle-transcript.py build/zene` | 0 | `033-gui-harness-session.log`: "PASS: session.* slot lifecycle control-surface transcript (every check held)" |

Screenshot: `logs/cluster-new-p15-201-launcher.png`, 140392 bytes, 1600x1000,
sha256 `c85ce26f1f5808332b720743118eb4582473ffc2a352a7815b81925251536e15`. It shows the Clip Launcher with "2 tracks,
2 scenes", the gate cell "kick" playing (its filled play mark) and no release having run.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reversal proof
  above: `git apply -R` exited 0, rebuild exited 0, `ctest` exited **8** (`024-test-red4b.log`, failing on
  `released.count() == 0`); restored with `git apply` (exit 0), rebuild (exit 0), `ctest` exited **0**
  (`027-test-green4b.log`). The RED run before any fix is independent evidence: `016-test-red.log`, exit 8.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The assertion that separates the bug from the
  fix is synchronous: `QApplication::sendEvent` delivers the key event, and `QSignalSpy` counts on the button itself
  (`pressed`/`released`) immediately afterwards - either the press and release were one click or they were not. The
  two `QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), …)` steps are bounded polls of the real engine's published column
  (`session.get_state`'s `columns`, the reading the existing cases in this file already poll); they are a
  synchronisation wait, not a sleep, and they are the only way a GUI test can see the Dummy device's audio period.
  No timestamp is injected because the widget contract under test (which signals fire, and when) needs none.
- **The fix is at the cause and complete.** The cause is that Enter synthesized a whole click; the fix replays the
  two halves on the same button whose `pressed`/`released` connections the mouse already uses, so there is one code
  path, not two. Checked siblings/callers: the cell's release lambda (`src/gui/SessionGridView.cpp:207-211`) is
  unchanged and still runs `session.release_slot` + redraw; the scene and stop buttons (which connect `clicked`, not
  the halves) still get one `click()` on the key-down; the arrow-key path still moves focus once per press (its
  KeyRelease now falls through to the base filter, as before); `SessionGridView::eventFilter` is the only caller of
  the new helper. The command family is untouched - no command, id, schema or reversibility class changed - so the
  `ControlCommandsSnapshot` canary is not moved.
- **No collateral damage.** No project file, save/load path, schema or command changed; the launcher's persisted data
  is untouched, so old projects load exactly as before (the seven-target family above, including `SessionLibrarySaveTest`,
  passes unchanged). No limit or check was added, so nothing that legitimately exceeds one is rejected. Nothing new runs on the
  audio thread: the change is GUI-thread signal emission into the existing lock-free command queue (no allocation,
  lock, wait, I/O or logging added on the audio path). Undo is not touched: launching and releasing are not project
  edits (`session.release_slot` is registered `mutating: false`), so no undo step is added or split.
- **Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The historical line is now
  `src/gui/SessionGridView.cpp:510-523`; the code that showed the defect was the pre-fix `button->click()` on Enter,
  which the RED runs above execute.

## Other findings

- None fixed here. The earlier branch fix `docs/qwen-fixes-2026-10/cluster-new-p12-179.md` added the auto-repeat
  suppression to the same handler; it is preserved (the new case asserts an auto-repeat press and release change
  nothing) and was not the defect this cluster reports.

## Files committed

- `include/SessionGridView.h`
- `src/gui/SessionGridView.cpp`
- `tests/src/gui/SessionGridViewTest.cpp`
- `tests/upstream-modifications.txt` (the modified inherited test's reason gains the cluster)
- `docs/qwen-fixes-2026-10/cluster-new-p15-201.md`
