ALREADY-FIXED

# Cluster 5189: Paint strokes suppress notes on different rows at the same time

5189: ALREADY-FIXED

## Finding

Luna's patrol (historical line 75 in `src/gui/noteeditor/NoteCanvasGestures.cpp`):
the duplicate check for a paint stroke compared only the start tick, although a
painted cell is identified by both key and start tick. During one paint drag the
pointer crosses two pitch rows within the same grid column; only the first row
gets a note. Fix suggested: treat a cell as taken only when both key and start
tick match.

## Decision and evidence

ALREADY-FIXED on this branch by commit
`0711eee8fa18be4d782f40c091333048e1d0ce76`
("fix(gui): a paint stroke down a column lost every row after the first",
message names "Luna cluster 5189"). This session:

- `git merge-base --is-ancestor 0711eee8fa18be4d782f40c091333048e1d0ce76 HEAD; echo EXIT=$?`
  gave EXIT 0.
- `git log --oneline -20 -- src/gui/noteeditor/NoteCanvasGestures.cpp` shows
  that commit in this file's history.
- Current code on `bugs/qwen-5189` (HEAD before this report `8e48d6bd35`):
  - `src/gui/noteeditor/NoteCanvasGestures.cpp:53-60` `appendPaintCell()`:
    `cell.first == key && cell.second == start` — both halves of the
    `(key, start)` cell are compared; `key < 0` is rejected first.
  - `src/gui/noteeditor/NoteCanvasGestures.cpp:107-113` `extendPaint()`
    routes through `appendPaintCell(m_painted, key, start)`.
  - `src/gui/noteeditor/NoteCanvasGestures.cpp:115-144` `paintAlong()`
    (the sparse/fast-stroke path added later) also routes every crossed
    cell through `appendPaintCell` at `:130` and `:141`, ending with
    `extendPaint(to)` at `:143`. No other duplicate check for painted
    cells exists (fff search for `m_painted`/`appendPaintCell`: only
    these callers plus `commitPaint` at `:173-185` and the preview at
    `:246-252` consuming the already-deduped list).
  - `include/NoteCanvas.h:260`: `m_painted` is documented as
    "key, start tick" pairs.

So both entry paths into the dedupe (direct move events via
`extendPaint`, and sparse events via `paintAlong`) apply the
`(key, start)` comparison. This commit changes documentation only;
there is no product change and no `fix.patch` of our own.

## Regression tests already on the branch

- `tests/src/gui/NoteEditorFlTest.cpp:298`
  `aPaintDragDownAColumnPaintsEveryRowItCrosses`: presses the Paint tool,
  drags straight down one grid column from key 66 to key 70, asserts notes
  at both `(396, 66)` and `(396, 70)`, then that one undo removes the
  stroke (3 notes). Added by the original 5189 fix commit.
- Sibling covering `paintAlong`:
  `tests/src/gui/NoteEditorTest.cpp:803`
  `aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses`:
  one sparse move from key 60 to key 66 in a single column must paint
  every row 60..66 at tick 300.

### Test matrix

| Path | Case | Covering test |
|---|---|---|
| Normal | Drag down one column across two rows, same start tick | `aPaintDragDownAColumnPaintsEveryRowItCrosses` |
| Failure (the bug) | Start-only dedupe suppresses the second row | same test, RED below |
| Exhaustion / sparse | One sparse move crossing 7 rows in one column, no event lands on the middle rows | `aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses` |
| Reconfiguration | Keep-in-scale: `scaleKey()` is applied before `appendPaintCell` on both paths (`:110`, `:130`, `:141`), so dedupe is on the scaled key actually painted — no extra path to fix | code read, above |
| Audio thread | None: GUI-thread gesture code only; nothing added on the audio thread | no product change |
| Platform | Qt offscreen test harness (`QT_QPA_PLATFORM=offscreen` already set); no Qt-6-only API touched | test runs below |

Deterministic: `QTest` mouse press/move/release at fixed points; no
wall-clock timing, sleeps or races.

## RED / GREEN proving the existing test catches the bug

No product change of ours exists to revert, so RED was produced by
temporarily mutating `:57-58` back to the historical start-only check
(`[start](...) { return cell.second == start; }`), rebuilding, and
running the test; the mutation was then restored byte-identically
(`git status --short` empty, `git diff --stat` empty) and rebuilt.
The mutation patch was saved as
`/home/kruzzzzy/.config/kads/zene/state/runs/5189.r1/logs/red-simulation.patch`
(`git diff -- src/gui/noteeditor/NoteCanvasGestures.cpp > .../red-simulation.patch; echo EXIT=$?` -> EXIT 0).
The RED run reaches the assertion about the reported behaviour, not a
build failure:

- `FAIL! : NoteEditorFlTest::aPaintDragDownAColumnPaintsEveryRowItCrosses() 'noteAt(m_clip, 396, 70) != nullptr' returned FALSE. (and the row it crossed into)` at `NoteEditorFlTest.cpp(311)` (test-3-red.log)
- Sibling: `FAIL! : NoteEditorTest::aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses() 'noteAt(m_clip, 300, key) != nullptr' returned FALSE. (no painted note on key 61)` at `NoteEditorTest.cpp(815)` (test-4-red-sparse.log)

## Commands run this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5189.r1/logs`.
Builds run from the worktree, ctests/binaries from `build/tests`.

| Step | Command | EXIT |
|---|---|---|
| ancestry | `git merge-base --is-ancestor 0711eee8fa18be4d782f40c091333048e1d0ce76 HEAD` | 0 |
| build-1 (HEAD) | `cmake --build build --target zene NoteEditorFlTest NoteEditorTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| test-1 | `ctest -R '^NoteEditorFlTest$' --output-on-failure > .../logs/test-1.log 2>&1` (in build/tests) | 0 |
| test-2 | `./NoteEditorFlTest aPaintDragDownAColumnPaintsEveryRowItCrosses > .../logs/test-2.log 2>&1` | 0 |
| red patch | `git diff -- src/gui/noteeditor/NoteCanvasGestures.cpp > .../logs/red-simulation.patch` | 0 |
| build-2 (start-only mutation) | `cmake --build build --target zene NoteEditorFlTest NoteEditorTest -j4 > .../logs/build-2.log 2>&1` | 0 |
| test-3-red | `./NoteEditorFlTest aPaintDragDownAColumnPaintsEveryRowItCrosses > .../logs/test-3-red.log 2>&1` | 1 |
| test-4-red-sparse | `./NoteEditorTest aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses > .../logs/test-4-red-sparse.log 2>&1` | 1 |
| build-3 (mutation restored) | `cmake --build build --target zene NoteEditorFlTest NoteEditorTest -j4 > .../logs/build-3.log 2>&1` | 0 |
| test-5-green | `ctest -R '^(NoteEditorFlTest\|NoteEditorTest)$' --output-on-failure > .../logs/test-5-green.log 2>&1` | 0 (2/2 passed) |
| test-6-green-specific | `./NoteEditorFlTest aPaintDragDownAColumnPaintsEveryRowItCrosses` and `./NoteEditorTest aSparseVerticalPaintStrokeInOneColumnPaintsEveryKeyRowItCrosses` > .../logs/test-6-green-specific.log | 0 / 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` (before report) and `> .../logs/gates-2.log 2>&1` (with report written) | 0 / 0 (`RESULT: PASS`, all 8 gates PASS in both) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  This cluster makes no product change of its own, so there is nothing of
  ours to revert. Evidence instead: temporarily restoring the historical
  start-only check made both tests fail at their reported-behaviour
  assertions (RED EXIT 1, test-3-red.log and test-4-red-sparse.log);
  restoring the `(key, start)` check made them pass (GREEN EXIT 0,
  test-5-green.log 2/2 families, test-6-green-specific.log). The original
  fix commit `0711eee8fa` records the same RED/GREEN pair.
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  Both tests drive `QTest` mouse events at fixed coordinates through
  the real canvas widget (`NoteEditorFlTest.cpp:298-314`,
  `NoteEditorTest.cpp:803-820`); no clocks, sleeps or threads.
- **The fix is at the cause and complete: every caller and sibling checked.**
  I changed nothing. I checked every caller of the dedupe: `pressPaint`
  (`:102`), `extendPaint` (`:112`), and `paintAlong` (`:130`, `:141`,
  plus `extendPaint(to)` at `:143`) all go through `appendPaintCell`;
  fff search shows no second painted-cell duplicate check anywhere.
  `commitPaint` and the preview consume the deduped list unchanged.
- **No collateral damage.** Documentation-only commit; no saved data,
  limits or checks changed. Old projects load exactly as before.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  `src/gui/noteeditor/NoteCanvasGestures.cpp:57-58` compares both
  `cell.first == key && cell.second == start`;
  `git merge-base --is-ancestor 0711eee8fa... HEAD` EXIT 0 this session;
  regression test at `tests/src/gui/NoteEditorFlTest.cpp:298` passes
  (EXIT 0) on this branch and fails (EXIT 1) under the temporary
  start-only mutation.
- **Undo / commands / audio thread (from the brief's definition of done 5).**
  No product change: no new commands, no control-snapshot movement, no
  audio-thread code touched. The existing test asserts the paint stroke
  is one undo step (`undo()` then note count back to 3,
  `NoteEditorFlTest.cpp:312-313`).

## Other findings

None. The RED mutation experiment also confirmed the sibling sparse
vertical stroke test catches the same defect through `paintAlong`;
no separate defect was found there.
