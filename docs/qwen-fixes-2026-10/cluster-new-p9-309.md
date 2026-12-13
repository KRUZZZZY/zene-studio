FIXED

# Cluster new-p9-309: a very short expression lane gives `std::clamp` an invalid range

Verdict: **FIXED**. The finding is REAL: `NoteLaneView::valueAtY` handed `std::clamp` a reversed range at any
lane height below five pixels, and divided by a height of zero. It now reads across the rows a short lane has, and
the declared height maps exactly as before.

Round 2 answers the send-back that the GUI proof did not show the short lane: an out-of-tree driver now
drives the real lane widget at 4, 5 and 0 px with real mouse events, before and after the fix, and captures
it. See "GUI evidence" below.

## The decision (REAL), with the code

The reported line 274 is today `src/gui/noteeditor/NoteEditorParts.cpp:275-286`; before this job the offending call
sat at line 279 of the same file. It read:

```cpp
int NoteLaneView::valueAtY(int y) const
{
	const NoteLaneSpec spec = notelanes::spec(m_state.lane);
	const double low = centred(spec) ? -spec.drawRange / 2.0 : spec.minimum;
	const double t = 1.0 - std::clamp(y, 2, height() - 3) / static_cast<double>(height());
	return notelanes::clamp(m_state.lane, static_cast<int>(std::lround(low + t * spec.drawRange)));
}
```

1. **The reversed range.** `std::clamp` requires `!(hi < lo)`. At `height()==4` the bounds are `2` and `1`, at
   `height()==0` they are `2` and `-3`: the precondition is broken, so the call is undefined behaviour, exactly as the
   finding says. The wrongness is observable on this machine: the RED run in `logs/test-4-red-after-revert.log` reads
   150 at row 0 of a 4 px lane, where the top row is 200.
2. **The division.** `static_cast<double>(height())` is zero for a widget Qt has not laid out, so the quotient is
   ±infinity and `std::lround` of that is undefined as well.
3. **It is reachable code, not dead code.** `NoteLaneView` is a `QWidget`; Qt owns its height. `NoteEditor::buildBody`
   (`src/gui/noteeditor/NoteEditor.cpp:189`) fixes it at `lanescale::laneHeight()` (96 px) once, but the widget is built
   with height 0 and the mapping is used by the public `readout()` (`src/gui/noteeditor/NoteLanePaint.cpp:143`) and by
   every stroke (`NoteEditorParts.cpp:345`). The sibling lane already guards for the same reason:
   `ControllerLaneView::valueAtY` (`src/gui/noteeditor/ControllerLaneView.cpp:72-78`) clamps into
   `[0, std::max(1, height() - 1)]`. Its guard is the intended contract; the note lane lacked it.

## The fix (at the cause)

`src/gui/noteeditor/NoteEditorParts.cpp:275-286`:

```cpp
	// The head and foot padding (2 and 3 rows) needs five rows to sit in, and a height of zero cannot divide:
	// a shorter lane - collapsed, or not yet given its height - reads across the rows it has.
	const int h = std::max(1, height());
	const int top = height() >= 5 ? 2 : 0;
	const int bottom = height() >= 5 ? h - 3 : h - 1;
	const double t = 1.0 - std::clamp(y, top, bottom) / static_cast<double>(h);
```

- `height() >= 5` is the bug's exact boundary: at 5 px the padded window `[2, 2]` is still valid, at 4 px it crossed.
  From 5 px up the expression is the old one, term for term (`top = 2`, `bottom = h - 3`, denominator `h`), so no
  normal-height pixel changes.
- Below 5 px the padding has nowhere to sit, so the window is the whole widget `[0, h-1]` — which is what the mapping's
  own inverse, `yOfValue` (`NoteEditorParts.cpp:288-294`), already assumes at every height: its rows span
  `0 .. height()-1`, unpadded.
- `h = std::max(1, height())` removes the division by zero.

Every caller and sibling checked:

| Place | What it is | Effect |
| --- | --- | --- |
| `NoteEditorParts.cpp:345` `drawAt` | stroke: `valueAtY(pos.y())` | fixed by the one change; the value written is the one the test reads |
| `NoteLanePaint.cpp:143` `pointerReadout` | hover readout, via the public `readout()` | same |
| `include/NoteEditorParts.h:137` | the only declaration, private | no other translation unit can call it |
| `NoteEditorParts.cpp:288-294` `yOfValue` | the inverse | divides nothing, multiplies by `height()-1`; safe at 0, unchanged |
| `ControllerLaneView.cpp:72-78` | the sibling lane | already clamps to a positive bound; deliberately unchanged |
| `LaneScale.cpp:119` | existing upper-bound idiom `std::max(area.top(), ...)` | same idea, precedent for the guard |

No header changed, so nothing beyond the `lmmsobjs` consumers needed rebuilding; I rebuilt `zene`,
`LaneReadoutTest` and `NoteEditorTest`.

## Regression test (deterministic)

`tests/src/gui/LaneReadoutTest.cpp:168` `aCollapsedLaneReadsAcrossTheRowsItHas`, with the helper `pointerValueAt`
at `tests/src/gui/LaneReadoutTest.cpp:299`. It drives the real `NoteLaneView` with a `QMouseEvent` press at
(stem x, y) and reads the value the stroke would write (`shownValue`), i.e. through `drawAt -> valueAtY`. The height is
injected with `setFixedHeight()` (no timers, sleeps, threads or timing of any kind), and each assertion also pins the
height it ran at, so a resize that did not take cannot silently test the wrong size.

| Lane height | Pointer row | Expected | Why |
| --- | --- | --- | --- |
| 4 (collapsed) | y=0 | 200 | the lane's maximum; was 150 |
| 4 | y=3 | 50 | `1 - 3/4` of the 0..200 velocity range (not reached in the RED run, which stops at the first assertion) |
| 5 (smallest padded) | y=0 | 120 | unchanged: `clamp(y,2,2)`, `t = 1 - 2/5` |
| 5 | y=4 | 120 | unchanged |
| 0 (no rows) | y=0 | 200 | no division by zero (not reached in the RED run) |
| 96 (declared) | y=0 | 196 | unchanged: `1 - 2/96` |
| 96 | y=95 | 6 | unchanged: `1 - 93/96` |

Test matrix:

| Path | Covered by |
| --- | --- |
| normal | rows of the 96 px lane (y=0, y=95), plus the h=5 boundary |
| failure | the 4 px lane, both ends |
| exhaustion | 0 px (no rows at all) |
| reconfiguration | 96 -> 4 -> 5 -> 0 -> 96 in one case, each height asserted |
| audio thread | not applicable: a widget's pixel-to-value map, nothing runs on the render thread |
| platform | `int`/`double`/`std::lround` only; no Qt 6-only API, no filesystem; builds for Qt 5/MSVC |

## Commands run (round 1 in `~/.config/kads/zene/state/runs/new-p9-309.r1/logs`, round 2 in `...new-p9-309.r2/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (product unchanged, new test) | `cmake --build build --target LaneReadoutTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target zene LaneReadoutTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| GREEN, the case alone | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-3-green-case.log 2>&1` | 0 |
| 4b: save the product patch | `git diff -- src/gui/noteeditor/NoteEditorParts.cpp > logs/fix.patch` | 0 |
| 4b: revert the product patch | `git apply -R logs/fix.patch` | 0 |
| 4b: build reverted | `cmake --build build --target LaneReadoutTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| 4b: RED again | `QT_QPA_PLATFORM=offscreen ./build/tests/LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-4-red-after-revert.log 2>&1` | 1 |
| 4b: restore the patch | `git apply logs/fix.patch` | 0 |
| 4b: build restored | `cmake --build build --target zene LaneReadoutTest -j4 > logs/build-4-restored.log 2>&1` | 0 |
| 4b: GREEN again | `QT_QPA_PLATFORM=offscreen ./build/tests/LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-5-green-after-restore.log 2>&1` | 0 |
| Family build | `cmake --build build --target NoteEditorTest -j4 > logs/build-5-NoteEditorTest.log 2>&1` | 0 |
| Family | `cd build/tests && ctest -R 'NoteEditorTest|LaneReadoutTest' --output-on-failure > logs/test-6-family.log 2>&1` (2/2 passed) | 0 |
| Final rebuild | `cmake --build build --target LaneReadoutTest -j4 > logs/build-6-final.log 2>&1` | 0 |
| Final ctest | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-7-final.log 2>&1` | 0 |
| Final case | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-8-final-case.log 2>&1` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-note-editor.py <worktree>/build/zene <logs>/gui-shots > logs/gui-1-control-note-editor.log 2>&1` | 1 (see below) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-feature-check.log 2>&1` | 0 |

### Round 2 (send-back) commands

| Step | Command | EXIT |
| --- | --- | --- |
| product patch from the fix commit | `git diff 34b5e30a24 ea2cdd6ce1 -- src/gui/noteeditor/NoteEditorParts.cpp > logs/fix.patch` | 0 |
| reverse the product hunk | `git apply -R logs/fix.patch` (line 279 becomes the old `std::clamp(y, 2, height() - 3)`; `logs/proof-1-steps.log`) | 0 |
| build reverted | `cmake --build build --target LaneReadoutTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| RED again | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-1-red.log 2>&1` | 1 |
| driver, reverted build | `bash logs/lane-shot/build_lane_shot.sh > logs/build-9-lane-shot-reverted.log 2>&1` then `LANE_SHOT_LABEL=before ./lane_short_shot > logs/gui-6-short-lane-before.log 2>&1` (the first pass, with the earlier driver, is `logs/build-4-lane-shot-reverted.log` and `logs/gui-2-short-lane-before.log`) | 0, 0 |
| restore the hunk | `git apply logs/fix.patch` (line 279 the fixed comment again) | 0 |
| build restored | `cmake --build build --target zene LaneReadoutTest -j4 > logs/build-5-restored.log 2>&1` | 0 |
| GREEN again | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-2-green.log 2>&1` | 0 |
| GREEN, ctest | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-3-green-ctest.log 2>&1` | 0 |
| driver, fixed build | `bash logs/lane-shot/build_lane_shot.sh > logs/build-11-lane-shot-restored.log 2>&1` then `LANE_SHOT_LABEL=after ./lane_short_shot > logs/gui-7-short-lane-after.log 2>&1` (the first pass is `logs/build-6-lane-shot-restored.log` and `logs/gui-3-short-lane-after.log`) | 0, 0 |
| tree after the cycle | `git status --porcelain --untracked-files=all` (empty, `logs/proof-5-status.log`) | 0 |

The round-2 RED, verbatim from `logs/test-1-red.log`:

```
FAIL!  : LaneReadoutTest::aCollapsedLaneReadsAcrossTheRowsItHas() Compared values are not the same
   Actual   (pointerValueAt(lane, *note, x, 0)): 150
   Expected (200)                              : 200
   Loc: [../../tests/src/gui/LaneReadoutTest.cpp(176)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 1281ms
EXIT=1
```

`logs/proof-1-steps.log` also keeps the first, aborted attempt of this round: `git diff` against an unmodified
working tree is empty, so `git apply -R` refused it (`error: No valid patches in input`, exit 128) and nothing was
reverted; the patch is taken from the commit range instead, and the entries after that (`APPLY_REVERSE_EXIT=0`,
`APPLY_EXIT=0`) are the proof.

The RED failure, verbatim from `logs/test-4-red-after-revert.log`:

```
FAIL!  : LaneReadoutTest::aCollapsedLaneReadsAcrossTheRowsItHas() Compared values are not the same
   Actual   (pointerValueAt(lane, *note, x, 0)): 150
   Expected (200)                              : 200
   Loc: [../../tests/src/gui/LaneReadoutTest.cpp(175)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 1205ms
EXIT=1
```

and with the patch restored (`logs/test-5-green-after-restore.log`): `Totals: 3 passed, 0 failed, 0 skipped,
0 blacklisted`, `EXIT=0`; the latest binary, rebuilt after the last comment edit, in `logs/test-8-final-case.log`,
`EXIT=0`.

Gates (`logs/gates-1-feature-check.log`, and again with this report in the tree in
`logs/gates-2-feature-check-after-report.log`): fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures PASS (exit 0); complexity and file-length PASS ("no new item in your files");
`RESULT: PASS`, `EXIT=0` both times.

Completion check (`logs/check-1-submit.log`): `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
new-p9-309` -> every mechanical row PASS (commits on the branch, working tree clean, report, tests added or changed,
gates), `RESULT: PASS - submit`, `EXIT=0`.

Round 2 re-ran both on the updated branch: gates `logs/gates-1-feature-check.log` (8/8 PASS, `RESULT: PASS`,
`EXIT=0`) and completion `logs/check-1-submit.log` (every row PASS, `RESULT: PASS - submit`, `EXIT=0`).

## GUI evidence: the live lane widget driven at 4, 5 and 0 px

The shipped editor fixes the lane at `lanescale::laneHeight()` px (`src/gui/noteeditor/NoteEditor.cpp:189`) and the
control surface has no lane-height command, so neither a user action nor a `window.*` command can produce a lane
shorter than five pixels. The state is reachable only by giving the widget a height, so the evidence drives the real
`NoteLaneView` itself, out of tree:

- **driver**: `logs/lane-shot/lane_short_shot.cpp`, built by `logs/lane-shot/build_lane_shot.sh` with this worktree's
  own LaneReadoutTest compile flags and link line (the same product objects, minus the test's own `main`). It builds
  the real `NoteEditor` with a clip of four notes, sets the lane to 4, 5, 0 and 96 px, sends real `QMouseEvent`s to
  the lane, prints the widget's own public `readout()` and the velocity its stroke writes through `note.edit`, and
  saves `lane->grab()` and `editor->grab()`. Nothing in the repository changes for it: source and script live in the
  log folder. It was rebuilt against the reversed product object for the "before" captures and against the fixed one
  for the "after" captures.
- **measured on the widget**, same pointer (the lane's top row), the two builds:

| Lane height | `readout()`, fix reversed | `readout()`, fixed | velocity written, reversed | velocity written, fixed |
| --- | --- | --- | --- | --- |
| 4 px | `C5: 100 % (pointer at 150 %)` | `C5: 100 % (pointer at 200 %)` | 150 | 200 |
| 5 px | `C5: 100 % (pointer at 120 %)` | same | 120 | 120 |
| 0 px | `C5: 100 % (pointer at 0 %)` | `C5: 100 % (pointer at 200 %)` | 0 | 200 |
| 96 px | `C5: 100 % (pointer at 196 %)` | same | 196 | 196 |

The 5 px and 96 px rows are identical in both builds: the fix changes nothing at or above the height where the
padding fits. Sources: `logs/gui-6-short-lane-before.log`, `logs/gui-7-short-lane-after.log`.

Captures (`logs/lane-shot/shots/`; sha256 in the proof manifest):

| File | What it shows |
| --- | --- |
| `lane-h96-showing-write-of-h4-after.png` | the same lane re-grabbed at its shipped height right after the 4 px stroke: its readout names the value the stroke wrote, `C5: 200 %`, and the first stem sits at 200 % |
| `lane-h96-showing-write-of-h4-before.png` | the identical capture from the reversed build: `C5: 150 %`, the stem at 150 % |
| `lane-h96-showing-write-of-h0-before.png`, `lane-h96-showing-write-of-h0-after.png` | the 0 px stroke: `C5: 0 %` before, `C5: 200 %` after |
| `editor-lane-h4-after.png` | the real editor with the lane at 4 px after the stroke - the driven short-lane state in place |
| `lane-h4-hover-after.png`, `lane-h4-hover-x8-after.png` | the lane widget itself at 4 px with the pointer on it, 1x and 8x nearest-neighbour; `lane-h4-hover-before.png` is the same capture from the reversed build |

At four pixels the readout badge is clamped inside the widget (`src/gui/noteeditor/LaneScale.cpp:225-230`), so its
text can only be a glyph sliver in a 4 px capture - that is the widget's own behaviour, not the capture's limit. The
pair above therefore re-grabs the same lane at 96 px immediately after the short-lane stroke, where the readout and
the stem show exactly what the 4 px stroke wrote.

The app-level socket driver from round 1 still ran as well (`QT_QPA_PLATFORM=offscreen python3
tests/control-note-editor.py build/zene logs/gui-shots`, `EXIT=1`, `logs/gui-1-control-note-editor.log`): it rendered
the Edit view with the note editor at the shipped lane height
(`logs/gui-shots/note-editor-edit-view.png`, 1600x1000, sha256
`835fb106749e09d364cff3dd6feb0cabec63ca8ad6d60b59791838bef8482f4a`) and its only failing check is the pre-existing
`plugin.list` gap noted under "Other findings".

## Files

- `src/gui/noteeditor/NoteEditorParts.cpp` — the fix (fork file, already declared at `tests/fork-sources.txt:2536`).
- `tests/src/gui/LaneReadoutTest.cpp` — the regression case (existing file, registered at `tests/CMakeLists.txt:1372`).
- `docs/qwen-fixes-2026-10/cluster-new-p9-309.md` — this report.

No new product file, no header change, no command, no undo step: nothing was added to the audio path or the
ControlCommandsSnapshot. Round 2 changed no product or test file at all — only this report — and its evidence
driver lives in the log folder, not in the repository.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R logs/fix.patch` (0), `cmake --build build --target LaneReadoutTest -j4` (0),
   `./build/tests/LaneReadoutTest aCollapsedLaneReadsAcrossTheRowsItHas` -> `Actual 150, Expected 200`,
   `EXIT=1` (`logs/test-4-red-after-revert.log`). Restored: `git apply logs/fix.patch` (0),
   `cmake --build build --target zene LaneReadoutTest -j4` (0), the same case -> 3 passed, `EXIT=0`
   (`logs/test-5-green-after-restore.log`), and again on the final binary (`logs/test-8-final-case.log`, `EXIT=0`).
2. **The test is deterministic.** No wall clock, sleeps, waits, threads or sockets. It injects the lane height with
   `setFixedHeight()` (4, 5, 0, then the declared 96) and injects the pointer position as the `QMouseEvent`'s local
   point, so the only inputs to the mapping are the two integers under test; each assertion also pins `lane->height()`.
3. **The fix is at the cause and complete.** The reversed bounds and the zero denominator both came from one line;
   both are fixed at that line. Every caller (`drawAt`, `pointerReadout`/`readout()`) is inside the class and uses the
   fixed mapping, the declaration is private (`include/NoteEditorParts.h:137`), the inverse `yOfValue` needs nothing,
   and the sibling `ControllerLaneView::valueAtY` was checked and is already guarded — the fix adopts its contract.
4. **No collateral damage.** From 5 px upward the expression is term-for-term the old one, so the shipped 96 px lane
   maps each row exactly as before (the test pins y=0 -> 196 and y=95 -> 6 and both pass), and the h=5 boundary pins
   120/120. No serialisation, save format, command or undo path changed: the value still goes out through the same
   `note.edit` / `note.expression_set` arguments, so old projects load and render as before. The guard is a height
   condition only — it rejects no caller and no value. `NoteEditorTest` and the other ten `LaneReadoutTest` cases pass
   (`logs/test-6-family.log`, `logs/test-7-final.log`).
5. **The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, because the pre-fix line was
   `std::clamp(y, 2, height() - 3) / static_cast<double>(height())` at `src/gui/noteeditor/NoteEditorParts.cpp:279` of
   this branch (`git diff` of this commit) and the RED run above shows the wrong value on this machine.
6. **The GUI proof drives the changed entry point, not a command.** The driver sends `QMouseEvent`s to the real
   `NoteLaneView` (a `NoteEditor`'s lane), reads the widget's own `readout()` and the velocity its stroke writes
   through `note.edit`, and captures `lane->grab()`/`editor->grab()` at 4, 5, 0 and 96 px before and after the fix
   (`logs/gui-6-short-lane-before.log`, `logs/gui-7-short-lane-after.log`, EXIT 0 both; captures listed above).
7. **Round 2 re-proved red and green on this branch**: RED `EXIT=1` (`logs/test-1-red.log`), GREEN `EXIT=0`
   (`logs/test-2-green.log`, `logs/test-3-green-ctest.log`), with the product line checked either side of the
   revert and the restore in `logs/proof-1-steps.log`.

## Review items from the round-1 send-back

1. **The GUI proof did not show the short lane.** It does now: "GUI evidence" above drives the real lane widget at 4,
   5 and 0 px with real mouse events, prints the widget's own readout, and captures it before and after the fix,
   including the value the stroke wrote shown in the same lane at 96 px.
2. **The proof directory was read-only during review.** The round-2 folder is writable:
   `chmod -R a+rwX ~/.config/kads/zene/state/runs/new-p9-309.r2/logs` (EXIT 0); `ls -ld` shows `drwxrwxrwx` on the
   folders and `-rw-rw-rw-`/`-rw-rw-r--` on the files.
3. **An untracked `Testing/` directory.** `git status --porcelain --untracked-files=all` is empty in the worktree
   (`logs/proof-5-status.log`). The only `Testing/` present was ctest's own scratch (`build/Testing` and
   `build/tests/Testing`, each holding an empty `Temporary/`) inside the ignored `build/` tree; both were removed
   (`rm -rf`, EXIT 0). ctest recreates `build/tests/Testing` whenever it runs - by design.

## Other findings

- `tests/control-note-editor.py` cannot pass on this build tree: its `conversion_setup` needs
  `plugin.list {kind: instrument, loadable_only: true}` to name `tripleoscillator`, and the reply is `devices: []`
  (`logs/gui-1-control-note-editor.log`). Pre-existing and unrelated to this diff; already recorded in
  `docs/qwen-fixes-2026-10/cluster-gui-1105-main-delete.md:89-92`. Not fixed here.
- No other problems noticed in the code this job touched.
