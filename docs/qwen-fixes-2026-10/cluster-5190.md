FIXED

# Cluster 5190 — Fast expression-lane drags skip notes between mouse events

## Finding

`src/gui/noteeditor/NoteEditorParts.cpp` (historical line 344): `drawAt()` changes only notes
within a few pixels of the current event and does not process the path between events, so a fast
drag across several stems with sparse mouse events leaves intermediate notes at their old values.

## Verdict and code evidence

Partly already fixed on this branch, with one residual segment still broken. Both halves are
evidenced below; the verdict is FIXED for the residual this session closes.

- **Move-to-move segments were already fixed before this session.**
  `NoteLaneView::mouseMoveEvent` (`src/gui/noteeditor/NoteEditorParts.cpp:342-351`) walks
  `drawAlong(m_drawAt, event->pos())`, and `drawAlong` (`:387-394`) steps the path in 2 px
  increments calling `drawAt` at each point. Commit `928481304f` ("fix(gui): a fast velocity-lane
  stroke takes the stems it passed over") added that walk, and the regression
  `NoteEditorTest::aFastVelocityLaneStrokeTakesTheNotesItSkipsOver`
  (`tests/src/gui/NoteEditorTest.cpp:429-451`) already covers it. Baseline this session:
  whole `NoteEditorTest` family green before any edit (`test-1-baseline.log`, EXIT=0).
- **The final segment — last move to release — was still skipped (the residual bug).**
  `mouseReleaseEvent` took no event position and called `commit()` directly, so stems between
  the last drawn point and the release point, and the stem released on, kept their old values
  whenever the final move event was coalesced away. The note area's paint tool already treats
  the release as closing the last segment (`NoteCanvas::mouseReleaseEvent`,
  `src/gui/noteeditor/NoteCanvasInput.cpp:370`: `paintAlong(from, m_currentPos)` on release);
  the expression lane did not.
- **The fix** (`src/gui/noteeditor/NoteEditorParts.cpp:353-362`): `mouseReleaseEvent` now takes
  the event, walks `drawAlong(m_drawAt, event->pos())`, updates `m_drawAt`, then calls the
  unchanged `commit()`. Same pending-map, same one-commit-per-stroke write (one batched
  `note.edit` for the velocity lane), so undo behaviour is unchanged.

## Test matrix

| Path | Test | Evidence |
| --- | --- | --- |
| Normal, pre-existing | `theVelocityLaneDrawsAndIsOneUndo`, `aFastVelocityLaneStrokeTakesTheNotesItSkipsOver` | PASS in `test-3-green.log` (EXIT=0) and in the full family run `test-10-family-final.log` (EXIT=0) |
| Failure (this bug) | `aFastVelocityLaneStrokeEndingInAReleaseTakesTheNotesItCrosses` (`tests/src/gui/NoteEditorTest.cpp:459-487`): press at tick-0 stem, one move to the tick-96 stem, release alone at the tick-192 stem; notes at 96/144/192 start at velocity 100 | RED before the fix and with the fix patch reversed: `'static_cast<int>(skipped->getVolume()) > 190' returned FALSE` at line 483 (`test-2-red.log`, `test-7-red-reversed.log`, EXIT=1). PASS with the fix (`test-3-green.log`, `test-8-green-restored.log`, EXIT=0) |
| Exhaustion / reconfiguration | Clip gone mid-drag and no-stroke release are untouched paths: `drawAt` guards `m_state.clip == nullptr` (`NoteEditorParts.cpp:369`), `commit` guards again (`:398`), and a release with `m_drawing == false` (e.g. after `cancelDrag`) still returns before any walk (`:355`). Selection restriction is inside `drawAt` (`:378`) and applies to the release walk exactly as to move walks | Code inspection; no behaviour change on those paths (same guards, same order) |
| Audio thread | None: `drawAlong`/`drawAt`/`commit` run only from GUI mouse handlers on the GUI thread; no process/render/play code touched, no allocation/lock/log added beyond the pre-existing pending-map insert in `drawAt` | Diff is 6 lines in one GUI handler (`logs/fix.patch`) |
| Platforms | `QTest::mousePress/mouseMove/mouseRelease`, `QPoint` arithmetic — existing APIs already used by the sibling tests in this file; no Qt-6-only call, no POSIX name | `test-3-green.log`, `test-10-family-final.log` EXIT=0 on this Qt 6.12 box |

## Commands run (this session; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5190.r1/logs`)

| Step | Command | Result |
| --- | --- | --- |
| Baseline build | `cmake --build build --target NoteEditorTest -j4 > logs/build-1-baseline.log 2>&1; echo EXIT=$?` | EXIT=0 |
| Baseline family | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-1-baseline.log 2>&1` (from `build/tests`) | EXIT=0, 1/1 passed (move interpolation already worked) |
| RED build (new test, no product fix) | `cmake --build build --target NoteEditorTest -j4 > logs/build-2-red.log 2>&1` | EXIT=0 |
| RED run | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest aFastVelocityLaneStrokeEndingInAReleaseTakesTheNotesItCrosses > logs/test-2-red.log 2>&1` (from `build/tests`) | EXIT=1, FAIL at `NoteEditorTest.cpp:483` (`skipped->getVolume() > 190` FALSE: the tick-144 stem between last move and release kept 100) |
| GREEN build | `cmake --build build --target NoteEditorTest -j4 > logs/build-3-green.log 2>&1` | EXIT=0 |
| GREEN run | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest aFastVelocityLaneStrokeEndingInAReleaseTakesTheNotesItCrosses aFastVelocityLaneStrokeTakesTheNotesItSkipsOver theVelocityLaneDrawsAndIsOneUndo > logs/test-3-green.log 2>&1` | EXIT=0, 5 passed, 0 failed |
| Family | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-4-family.log 2>&1` | EXIT=0, 1/1 passed |
| Product binary | `cmake --build build --target zene -j4 > logs/build-4-zene.log 2>&1` | EXIT=0 |
| 4b save patch | `git diff -- src/gui/noteeditor/NoteEditorParts.cpp > logs/fix.patch` | EXIT=0 |
| 4b reverse | `git apply -R logs/fix.patch` | EXIT=0 |
| 4b RED rebuild + run | build `logs/build-6-red-reversed.log` EXIT=0; run `logs/test-7-red-reversed.log` EXIT=1 (same FAIL at line 483) | test fails without the fix |
| 4b restore | `git apply logs/fix.patch` EXIT=0; build `logs/build-7-green-restored.log` (`NoteEditorTest zene`) EXIT=0; run `logs/test-8-green-restored.log` EXIT=0 | test passes with the fix |
| Final family | `ctest -R '^NoteEditorTest$' --output-on-failure > logs/test-10-family-final.log 2>&1` | EXIT=0, 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5190 > logs/gates-1.log 2>&1; echo EXIT=$?` | EXIT=0, all 8 rows PASS (complexity and file-length: "no new item in your files") |

## GUI harness and screenshot

The regression drives the real `NoteLaneView` widget itself with `QTest::mousePress`,
`QTest::mouseMove` and `QTest::mouseRelease` (no control command stands in for the drag). The
capture step (`captureWindowIfAsked`, `tests/src/gui/NoteEditorTest.cpp:1338-1347`) grabs the
standalone `NoteEditor` window after that real drag when `QWEN_CAPTURE_DIR` is set — this
fixture has no `MainWindow`, so the socket's `window.screenshot` (which refuses without one,
`src/gui/ControlCommandsShell.cpp:406-407`) cannot render it; the grab is of the same real
widget the test drove.

Command (from `build/tests`): `QWEN_CAPTURE_DIR=<logs>/capture QT_QPA_PLATFORM=offscreen ./NoteEditorTest aFastVelocityLaneStrokeEndingInAReleaseTakesTheNotesItCrosses > logs/test-9-capture-final.log 2>&1` — EXIT=0.

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `logs/capture/velocity-lane-fast-stroke-release.png` | `9c3994c5cf31f713110af3be98c428077bbafa424eb9a6155b040cce6dbef596` | The note editor after press (tick 0) → one move (tick 96) → release alone (tick 192): four notes in the note area and all four stems at the top of the Velocity lane (~200%), including the tick-144 stem and the tick-192 stem only the release segment can reach. Pointer readout parked clear at bottom-right ("Pointer at 42 %") so it does not cover the stems. I opened the image this session and checked the four stems sit at the lane's top edge. |

## Registration

`src/gui/noteeditor/NoteEditorParts.cpp` is already in `tests/fork-sources.txt`; no new product
file. `tests/src/gui/NoteEditorTest.cpp` is an inherited file already listed in
`tests/upstream-modifications.txt`; this cluster's reason line is appended there in the same
commit. No header changed, no control command added (`ControlCommandsSnapshot` untouched).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted via `git apply -R logs/fix.patch` (EXIT=0), rebuilt (`build-6-red-reversed.log`,
  EXIT=0), reran: EXIT=1, `FAIL! ... 'static_cast<int>(skipped->getVolume()) > 190' returned
  FALSE` at `NoteEditorTest.cpp:483` (`test-7-red-reversed.log`). Restored via
  `git apply logs/fix.patch` (EXIT=0), rebuilt (`build-7-green-restored.log`, EXIT=0), reran:
  EXIT=0, PASS (`test-8-green-restored.log`).
- **The test is deterministic.** No sleeps, timers or wall-clock: `QTest` mouse events are
  delivered synchronously to the real lane widget; positions are injected from the grid
  (`g.xOfTick(tick) + 1`, y=2 for top-of-lane values) and every assertion reads note velocities
  back synchronously after the release commits.
- **The fix is at the cause and complete.** The cause for the residual skip was the release
  handler discarding its position; it now walks the same `drawAlong` path the move handler
  walks (`NoteEditorParts.cpp:347` move, `:359` release), from the `m_drawAt` the press sets
  (`:338` area, `mousePressEvent`). Siblings checked: press (sets start + draws), move (already
  walks), `cancelDrag` (clears `m_drawing`/`m_pending`, so a later release still writes nothing),
  selection restriction and clip-null guards live in `drawAt`/`commit` and apply unchanged.
- **No collateral damage.** A release at the same point as the last move walks a zero-length
  path (`steps = max(1, ...)` → one `drawAt` at that point, same value into the same pending
  entry), so ordinary drags are byte-identical. No persistence, schema or command change; old
  projects load exactly as before and the full `NoteEditorTest` family stays green
  (`test-10-family-final.log`, EXIT=0). No new limit or check was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) showing it.** The
  verdict is FIXED, not either of those: while the move-to-move walk was already in place
  (commit `928481304f`, `NoteEditorParts.cpp:342-394` today), the release segment reproduced
  RED on this branch (`test-2-red.log`, EXIT=1) and is closed by
  `NoteEditorParts.cpp:353-362` in this commit.

## Other findings

- The same release-segment pattern exists in two sibling widgets, outside this finding's
  expression lane and left untouched: `ControllerLaneView::mouseReleaseEvent`
  (`src/gui/noteeditor/ControllerLaneView.cpp:201-207`) does not `drawTo` the release position
  (its move interpolates, `:209-226`), and the note area's Erase/Mute `strokeAlong`
  (`src/gui/noteeditor/NoteCanvasGestures.cpp:146-171`, called from move only at
  `NoteCanvasInput.cpp:296`) does not walk on release either — only Paint closes its segment
  there (`NoteCanvasInput.cpp:370`). Candidates for their own units.
- Nothing else changed: no unrelated refactor, no new control command, no gate or baseline edit.
