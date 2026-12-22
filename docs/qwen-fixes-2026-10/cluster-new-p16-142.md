FIXED

# Cluster new-p16-142: the expression lane cannot reach its minimum or maximum

Verdict: **FIXED**. The finding is REAL. `NoteLaneView::valueAtY` clamped the pointer to the lane's padded
interior `[2, h-3]` but scaled it against the full height `h`, so a drag to the top row stopped at 196 (not
200) and to the bottom row at 6 (not 0) on the 96 px velocity lane, and likewise short on every lane; while
`NoteLaneView::yOfValue` drew the limit values at the outer edges (rows 0 and `h-1`) that the pointer could
never produce. Both now use the same padded interval, so the limits are reachable and the drawing matches.

## The decision (REAL), with the code

Before the fix (`src/gui/noteeditor/NoteEditorParts.cpp:304-323` on this branch, the finding's line 279 in
historical numbering):

```cpp
int NoteLaneView::valueAtY(int y) const
{
	const NoteLaneSpec spec = notelanes::spec(m_state.lane);
	const double low = centred(spec) ? -spec.drawRange / 2.0 : spec.minimum;
	const int h = std::max(1, height());
	const int top = height() >= 5 ? 2 : 0;
	const int bottom = height() >= 5 ? h - 3 : h - 1;
	const double t = 1.0 - std::clamp(y, top, bottom) / static_cast<double>(h);   // scaled by FULL h
	return notelanes::clamp(m_state.lane, static_cast<int>(std::lround(low + t * spec.drawRange)));
}

int NoteLaneView::yOfValue(int value) const
{
	// ...
	return static_cast<int>((1.0 - t) * (height() - 1));                          // outer edges 0..h-1
}
```

At the declared height 96: `valueAtY(0)` clamps to row 2, `t = 1 - 2/96`, velocity 196; `valueAtY(95)`
clamps to row 93, `t = 1 - 93/96`, velocity 6. `yOfValue(200) = 0` and `yOfValue(0) = 95` — rows the pointer
can never map back. The sibling `ControllerLaneView` (`src/gui/noteeditor/ControllerLaneView.cpp:72-83`)
does not have the defect: it clamps to `[0, h-1]` and scales by `h-1`, so its inverse pair is consistent,
each end reachable. The short-lane guard in `valueAtY` (from cluster new-p9-309) made the clamp bounds
valid below five rows but kept the full-height denominator, so the mismatch survived there too.

## The fix (at the cause)

One interval, shared by both functions (`src/gui/noteeditor/NoteEditorParts.cpp:304-330`):

```cpp
	const int span = std::max(1, bottom - top);
	const double t = 1.0 - (std::clamp(y, top, bottom) - top) / static_cast<double>(span);  // valueAtY
	// ...
	return static_cast<int>(top + (1.0 - t) * (bottom - top));                              // yOfValue
```

- `valueAtY` now scales the clamped pointer across the padded interval `[top, bottom]` it already clamped
  to, so the top row reads the drawn maximum and the bottom row the drawn minimum, on every lane (for the
  centred lanes — pan, pitch — the drawn span, exactly as `LaneScale::forNoteLane` reports it).
- `yOfValue` maps onto that same interval, so a stem at the limit sits at the padded edge the pointer
  reaches it at (rows 2 and `h-3` at 96 px), with room for the head above and the foot below the lane.
- The five-row boundary degenerates to `span = 1` and `t = 1` (maximum) at that single row; a zero-height
  lane still answers its maximum and never divides by zero. Both are pinned by the tests below.
- Nothing else changed: no header, no command, no undo step, no serialisation. `notelanes::clamp` still
  bounds every written value to the lane's range, so pitch's drawn +-200 is unchanged (the lane's full
  +-4800 was already unreachable by drawing, by design — keyboard entry covers it).

Every caller and sibling checked:

| Place | What it is | Effect |
| --- | --- | --- |
| `NoteEditorParts.cpp:374` `drawAt` | stroke writes `valueAtY(pos.y())` | fixed by the one change; commits through the same `note.edit` / `note.expression_set` |
| `NoteLanePaint.cpp:143` `pointerReadout` | hover readout via `valueAtY(m_hover.y())` | same fixed mapping |
| `include/NoteEditorParts.h:140-141` | the only declarations, both private | no other translation unit calls them |
| `NoteLanePaint.cpp:78` | `yOf` lambda handing `yOfValue` to the scale painters | now paints mark lines/labels and stems inside the padded interval |
| `NoteLanePaint.cpp:80` | `baseY = scale.low < 0 ? yOfValue(0) : height() - 1` | centred lanes' neutral row now sits inside the interval; uncentred lanes still grow from `h-1` |
| `NoteLanePaint.cpp:103` | stem head `yOfValue(value)` | limit stems sit at rows 2 / `h-3` — reachable and drawable at once |
| `ControllerLaneView.cpp:72-83` | sibling lane, unpadded | already consistent; deliberately unchanged (`LaneReadoutTest::theControllerLaneReadsOutItsCurve` still passes: top row reads 127, bottom row 0) |

## Regression tests (deterministic)

`tests/src/gui/LaneReadoutTest.cpp`:

- `theLaneReachesItsMinAndMax` (new, line 206): for each of the nine lanes, at the declared height, a real
  `QMouseEvent` press at the stem's x and the top row (y=0) must give the drawn maximum, and at the bottom
  row (y=`height()-1`) the drawn minimum — velocity 200/0, pan 100/-100, pitch 200/-200 (the drawn span),
  repeats 16/0, and so on. Read through `shownValue`, the value the stroke would write. Height and pointer
  are injected (`setFixedHeight` is not even needed here — the shipped layout height is asserted
  `>= 5`); no timers, sleeps, threads or sockets.
- `aCollapsedLaneReadsAcrossTheRowsItHas` (updated, line 168, from new-p9-309): its expectations are the
  corrected mapping — 4 px lane: y=0 -> 200, y=3 -> 0 (was 50 under the old full-height scaling); 5 px:
  both ends 200 (the one padded row is the maximum); 0 px: 200; 96 px: y=0 -> 200, y=95 -> 0 (was 196/6).

| Path | Covered by |
| --- | --- |
| normal | all nine lanes at 96 px, both ends (`theLaneReachesItsMinAndMax`) |
| failure | the collapsed 4 px lane, both ends; the 5 px degenerate window |
| exhaustion | the 0 px lane (no rows, no division by zero) |
| reconfiguration | 96 -> 4 -> 5 -> 0 -> 96 in one case, each height asserted |
| audio thread | not applicable: a widget's pixel-to-value map; nothing runs on the render thread |
| platform | `int`/`double`/`std::lround`/`std::clamp` only; no Qt 6-only API, no filesystem |

## Commands run (logs in `~/.config/kads/zene/state/runs/new-p16-142.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (tests updated, product unchanged) | `cmake --build build --target LaneReadoutTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target zene LaneReadoutTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN (first run: one stale expectation in the collapsed case, fixed in the test) | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 8 |
| GREEN build after the test correction | `cmake --build build --target LaneReadoutTest -j4 > logs/build-3-green2.log 2>&1` | 0 |
| GREEN | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-3-green.log 2>&1` | 0 |
| GREEN, the two cases alone | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest theLaneReachesItsMinAndMax aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-4-green-cases.log 2>&1` | 0 |
| Family build | `cmake --build build --target NoteEditorTest -j4 > logs/build-4-noteeditor.log 2>&1` | 0 |
| Family | `cd build/tests && ctest -R 'NoteEditorTest\|LaneReadoutTest' --output-on-failure > logs/test-5-family.log 2>&1` | 0 |
| 4b: save the product patch | `git diff -- src/gui/noteeditor/NoteEditorParts.cpp > logs/fix.patch` | 0 |
| 4b: revert the product patch | `git apply -R logs/fix.patch` | 0 |
| 4b: build reverted | `cmake --build build --target LaneReadoutTest -j4 > logs/build-5-reverted.log 2>&1` | 0 |
| 4b: RED again | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest theLaneReachesItsMinAndMax aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-6-red-after-revert.log 2>&1` | 2 |
| 4b: restore the patch | `git apply logs/fix.patch && cmake --build build --target zene LaneReadoutTest -j4 > logs/build-6-restored.log 2>&1` | 0 |
| 4b: GREEN again | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LaneReadoutTest theLaneReachesItsMinAndMax aCollapsedLaneReadsAcrossTheRowsItHas > logs/test-7-green-after-restore.log 2>&1` | 0 |
| Socket driver (app-level, before the widget driver) | `QT_QPA_PLATFORM=offscreen python3 tests/control-note-editor.py build/zene logs/lane-shot/shots > logs/gui-1-control-note-editor.log 2>&1` | 1 (pre-existing `plugin.list` gap, see Other findings) |
| Widget driver build (fixed) | `bash logs/lane-shot/build_lane_shot.sh > logs/build-9-lane-shot.log 2>&1` | 0 |
| Widget driver, fixed | `LANE_SHOT_LABEL=after QT_QPA_PLATFORM=offscreen logs/lane-shot/lane_endpoint_shot > logs/gui-2-lane-after.log 2>&1` | 0 |
| Widget driver, revert for "before" | `git apply -R logs/fix.patch` (0), `cmake --build build --target LaneReadoutTest -j4 > logs/build-10-reverted-for-gui.log 2>&1` (0), `bash logs/lane-shot/build_lane_shot.sh > logs/build-11-lane-shot-reverted.log 2>&1` (0) | 0 |
| Widget driver, reverted | `LANE_SHOT_LABEL=before QT_QPA_PLATFORM=offscreen logs/lane-shot/lane_endpoint_shot > logs/gui-3-lane-before.log 2>&1` | 0 |
| Restore + final build | `git apply logs/fix.patch` (0), `cmake --build build --target zene LaneReadoutTest -j4 > logs/build-12-restored-final.log 2>&1` | 0 |
| Final | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure > logs/test-8-final-green.log 2>&1` | 0 |
| Final family | `cd build/tests && ctest -R 'NoteEditorTest\|LaneReadoutTest' --output-on-failure > logs/test-9-final-family.log 2>&1` | 0 |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-feature-check.log 2>&1` | 0 |

The RED failure, verbatim (`logs/test-1-red.log`, product unchanged):

```
FAIL!  : LaneReadoutTest::aCollapsedLaneReadsAcrossTheRowsItHas() Compared values are not the same
   Actual   (pointerValueAt(lane, *note, x, 0)): 120
   Expected (200)                              : 200
FAIL!  : LaneReadoutTest::theLaneReachesItsMinAndMax() Compared values are not the same
   Actual   (pointerValueAt(lane, *note, x, 0)): 196
   Expected (c.high)                           : 200
Totals: 10 passed, 2 failed, 0 skipped, 0 blacklisted, 824ms
```

The 4b RED again (`logs/test-6-red-after-revert.log`, `EXIT=2`): `theLaneReachesItsMinAndMax` actual 196,
expected 200; `aCollapsedLaneReadsAcrossTheRowsItHas` at the 4 px lane bottom row actual 50, expected 0.
Restored: `EXIT=0` (`logs/test-7-green-after-restore.log`); final ctest and family both `EXIT=0`
(`logs/test-8-final-green.log`, `logs/test-9-final-family.log`). Gates: all eight rows PASS, `RESULT: PASS`,
`EXIT=0` (`logs/gates-1-feature-check.log`).

## GUI evidence: the real lane widget driven to both ends

The control socket has no lane-drag command, and `tests/control-note-editor.py` drives the editor through
commands (`window.note_editor_set`, `note.edit`) — it renders the editor but never drags the lane, so it
cannot show this fix (it also exits 1 on the pre-existing `plugin.list` instruments gap; see Other
findings). The decisive evidence drives the widget itself, out of tree, in the log folder:

- **driver**: `logs/lane-shot/lane_endpoint_shot.cpp`, built by `logs/lane-shot/build_lane_shot.sh` from
  this worktree's own `LaneReadoutTest` compile flags and link line (the same product objects, minus the
  test's own `main`). It builds the real `NoteEditor` with two notes (C5 velocity 100 at tick 0, E5
  velocity 80 at tick 192), sends real `QMouseEvent`s to the real `NoteLaneView`: press at the top row
  over C5's stem, release (the stroke commits through `note.edit`), hover; then press at the bottom row
  over E5's stem, release, hover. It prints the widget's own public `readout()` and the velocities the
  strokes wrote, and saves `lane->grab()` and `editor->grab()`. Nothing in the repository changes for it.
- **measured on the widget**, same pointer positions, the two builds (`logs/gui-2-lane-after.log`,
  `logs/gui-3-lane-before.log`, both `EXIT=0`):

| Pointer | `readout()`, fix reverted | `readout()`, fixed | velocity written, reverted | velocity written, fixed |
| --- | --- | --- | --- | --- |
| C5 stem, top row (y=0) | `C5: 196 % (pointer at 196 %)` | `C5: 200 % (pointer at 200 %)` | 196 | 200 |
| E5 stem, bottom row (y=95) | `E5: 6 % (pointer at 6 %)` | `E5: 0 % (pointer at 0 %)` | 6 | 0 |

- **captures** (`logs/lane-shot/shots/`; opened and checked this session, sha256 in the proof manifest):

| File | What it shows |
| --- | --- |
| `lane-top-after.png` | the lane after the top-row drag: readout `C5: 200 % (pointer at 200 %)`, the C5 stem reaching the padded top (200 % mark) |
| `lane-top-before.png` | the identical capture from the reverted build: `C5: 196 % (pointer at 196 %)` |
| `lane-bottom-after.png` | the lane after the bottom-row drag: readout `E5: 0 % (pointer at 0 %)` |
| `lane-bottom-before.png` | the reverted build: `E5: 6 % (pointer at 6 %)` |
| `editor-both-after.png` | the real editor window with both endpoint strokes in place and the bottom-row hover readout showing `E5: 0 % (pointer at 0 %)` |

## Files

- `src/gui/noteeditor/NoteEditorParts.cpp` — the fix (fork file, already registered).
- `tests/src/gui/LaneReadoutTest.cpp` — the regression case and the corrected short-lane expectations
  (existing file, already registered).
- `docs/qwen-fixes-2026-10/cluster-new-p16-142.md` — this report.

No new product file, no header change, no command, no undo step: nothing was added to the audio path or the
ControlCommandsSnapshot.

## Self-check

1. **The regression test FAILS without the fix and PASSES with it.** RED before the fix:
   `logs/test-1-red.log` (actual 196/120, expected 200, `EXIT=8`). 4b: patch reverted with
   `git apply -R logs/fix.patch` (0), rebuilt (0), the two cases fail on both (`logs/test-6-red-after-revert.log`,
   `EXIT=2`); patch restored (`git apply`, 0), rebuilt (0), both pass (`logs/test-7-green-after-restore.log`,
   `EXIT=0`), and again on the final binary (`logs/test-8-final-green.log`, `logs/test-9-final-family.log`, `EXIT=0`).
2. **The test is deterministic.** No wall clock, sleeps, waits, threads or sockets. Heights are injected
   with `setFixedHeight()` (4, 5, 0, declared) and pointer positions are the `QMouseEvent`'s local point;
   each assertion also pins the lane height or asserts it `>= 5`, so a resize that did not take cannot
   silently test the wrong size.
3. **The fix is at the cause and complete.** One mismatched scaling in `valueAtY` and its inverse in
   `yOfValue`; both now share the padded interval. Every caller (`drawAt`, `pointerReadout`/`readout()`,
   the `yOf` painters, the stem heads, `baseY`) is inside the lane's own class or file, the declarations
   are private (`include/NoteEditorParts.h:140-141`), and the sibling `ControllerLaneView` was checked and
   needed nothing. The two pre-existing expectations that encoded the old shortfall (5 px: 120/120;
   96 px: 196/6; 4 px bottom: 50) were corrected to the endpoints the contract requires — they are part of
   the same test this fix updates, not a weakened check: each new expectation is strictly the lane's limit.
4. **No collateral damage.** Only the pixel-to-value map changed; mid-lane values shift by at most the
   padding proportion (e.g. velocity 100 now sits 2 px lower than before at 96 px — the stem and the
   pointer still agree, which is the point). No serialisation, save format, command, undo or audio path
   changed: values still leave through `note.edit` / `note.expression_set` clamped by `notelanes::clamp`,
   so old projects load and render as before, and a note already at 200 still draws at the padded top.
   The rest of `LaneReadoutTest` (including the controller-lane case) and `NoteEditorTest` pass
   (`logs/test-9-final-family.log`, `EXIT=0`). Gates all PASS (`logs/gates-1-feature-check.log`, `EXIT=0`).
5. **The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, because the pre-fix code scaled the
   clamped pointer by the full height (`NoteEditorParts.cpp` before this commit), and the RED runs above
   show 196/120 where the limit 200 is required, on this branch. (This answers the check's fifth ASK item,
   which applies only to ALREADY-FIXED/FALSE-POSITIVE verdicts: neither holds here.)
6. **The GUI proof drives the changed entry point, not a command.** The driver sends `QMouseEvent`s to
   the real `NoteLaneView`, reads the widget's own `readout()` and the velocities its strokes write, and
   captures `lane->grab()`/`editor->grab()` before (`logs/gui-3-lane-before.log`) and after
   (`logs/gui-2-lane-after.log`) the fix, both `EXIT=0`; the captures are listed above with their sha256
   in `logs/proof.json`. The completion check (`logs/check-1-submit.log`) reports every mechanical row
   PASS and `RESULT: PASS - submit`, `EXIT=0`; its five ASK items are items 1-5 of this Self-check.

## Other findings

- `tests/control-note-editor.py` cannot pass on this build tree: its conversion check needs
  `plugin.list {kind: instrument, loadable_only: true}` to name an instrument and gets `devices: []`
  (`logs/gui-1-control-note-editor.log`, `EXIT=1`). Pre-existing, unrelated to this diff, and already
  recorded under `docs/qwen-fixes-2026-10/cluster-new-p9-309.md`. Not fixed here.
- No other problems noticed in the code this job touched.
