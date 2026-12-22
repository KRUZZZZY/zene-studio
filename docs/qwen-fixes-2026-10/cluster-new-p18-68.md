FIXED

# Cluster new-p18-68 - Zoom to selection can leave selected pitches offscreen

## Verdict evidence (REAL, now fixed)

The scout's reading was verified line by line on this branch before any edit:

- `src/gui/noteeditor/NoteEditorToolbar.cpp` (pre-fix `zoomToSelection()`, then lines 478-505) computed
  `lowest`/`highest` (483-491) but only set horizontal zoom (`setPixelsPerTick`, 501), horizontal scroll
  (502) and vertical centre (`centreOnKey((lowest + highest) / 2)`, 503). No `setRowHeight` call anywhere
  in the function.
- The sibling `zoomToFit()` in `src/gui/noteeditor/NoteEditor.cpp:383` already fits vertically: folded
  rows from `rowOfKey(lowest/highest)` (416-419), `wanted = height / (rows + 2 * margin)` (421), clamped
  `setRowHeight` between 6 and 32 px (424), then `centreOnKey` (425), guarded by `height >= 60` (402) and
  preceded by `grid.setViewport(canvas width/height)` (387).
- `centreOnKey()` (`src/gui/noteeditor/NoteGrid.cpp:170-179`) only scrolls
  (`setScrollY(nearest * m_rowHeight + m_rowHeight / 2 - m_height / 2)`, 178), so at the default 14 px
  row height (`include/NoteGrid.h:180`) a 128-row span is 1792 px tall and both extremes stay offscreen.
- Contract: `include/NoteEditor.h:167` documents `zoomToSelection()` as "FL's Z: fit the selected notes
  to the view (with a little room)"; the toolbar tooltip (`NoteEditorToolbar.cpp:342`, pre-fix numbering)
  promises "Fit the selected notes in view". Centring without shrinking does not fit them.
- `tests/src/gui/NoteEditorFlTest.cpp:202` (`zZoomsToTheSelection`) only selected one note and asserted
  horizontal fit; no vertical/wide-span coverage existed.

## Fix

`src/gui/noteeditor/NoteEditorToolbar.cpp`:

- New helper `fittedRowHeight()` (line 117) computing the fit exactly as `zoomToFit()` does: visible
  (fold-aware) rows via `rowOfKey` with the `highest - lowest + 1` fallback when a selected key is
  folded away, margin `clamp((rows + 3) / 8, 1, 6)`, `wanted = height / (rows + 2 * margin)`, result
  clamped to [6, 32] px. `NoteGrid::setRowHeight` (`NoteGrid.cpp:83-88`) re-clamps to
  `[minRowHeight, 40 or 64]`, so an accessible-mode floor (52 px, `NoteGrid.h:78-81`) still wins.
- `zoomToSelection()` (line 495) now calls `grid.setViewport(canvas size)` first (519, as `zoomToFit`
  does, so centring never uses a stale/default viewport height), keeps the existing horizontal fit,
  then - when `height >= 60` - shrinks the row height to the fitted value **only if it is smaller than
  the current row height** (527-531), and only then centres (532-536).
  Shrink-only is deliberate: a span that already fits keeps the user's row height (only the buggy
  offscreen behaviour changes), while `zoomToFit`'s grow-to-fit on clip open is untouched.
- Round-2 folded-view correction (QA commit `9ff76fc7ef`, adopted and verified in round 2): the centre
  is the middle of the **visible row span**, not the pitch midpoint. Lines 532-536 take
  `rowOfKey(lowest)`/`rowOfKey(highest)`, centre on `rows()[(lowRow + highRow) / 2]` when both endpoints
  are visible, and fall back to the pitch midpoint only when an endpoint is folded away. Pitch-midpoint
  centring is wrong under uneven folds (e.g. Used fold): the pitch midpoint's row is not the visible
  span's middle, so one fitted endpoint can scroll offscreen even though the span fits.

All three entry points call this one function, so the fix covers each: toolbar QAction
(`NoteEditorToolbar.cpp:361`), the Z key (`:486`, also `handlesKey` at :471), and
`window.note_editor_set {zoom_to_selection}` (`src/gui/ControlCommandsNoteEditor.cpp:141`, bound by
`src/gui/PanelShortcuts.cpp:123-125`). The no-selection fallback still delegates to `zoomToFit()`.

## Regression tests

Added to `tests/src/gui/NoteEditorFlTest.cpp` (editor resized to 1200x640 in `init()`, line 109):

- `zFitsAWideSelectionVertically` (line 214): notes at keys 40 and 100 (61 rows; 854 px at 14 px rows,
  fits at the 6 px minimum), row height set explicitly to 14, real `QTest::keyClick(m_editor, Qt::Key_Z)`,
  then asserts `rowHeight() < 14` and both keys on screen
  (`yOfKey(100) >= 0 && yOfKey(40) + rowHeight() <= viewportHeight()`).
- `zShrinksToTheMinimumForAnUnfittableSelection` (line 253): keys 0 and 127 cannot fit any canvas even
  at 6 px (768 px), so after Z it asserts `rowHeight() == minRowHeight()`.
- `zFitsAsymmetricFoldedSelection` (line 231, QA regression from round 2): Used fold over keys
  {0..59, 60, 62, 64, 100..127} (91 unevenly distributed visible rows), keys 20 and 100 selected, row
  height 14, real Z key; asserts both endpoints on screen
  (`yOfKey(100) >= 0 && yOfKey(20) + rowHeight() <= viewportHeight()`). The visible span between the
  endpoints is 44 rows and fits once rows shrink, so both must be visible.
- Existing `zZoomsToTheSelection` (line 202) kept unchanged as the horizontal-fit regression guard.

## Commands and EXIT codes (logs in ~/.config/kads/zene/state/runs/new-p18-68.r1/logs)

Reproduction first (RED, before the fix):

- `cmake --build build --target NoteEditorFlTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^NoteEditorFlTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` (from
  `build/tests`) -> EXIT=8. Exactly the two new slots failed ("row height stayed 14 px: the wide span
  was centred, not fitted"; 24 passed, 2 failed).

Fix applied, then GREEN:

- `cmake --build build --target zene NoteEditorFlTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^NoteEditorFlTest$' --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?` -> EXIT=0

Procedure step 4b proof (revert product file only, rebuild, run; restore, rebuild, run):

- `git diff -- src/gui/noteeditor/NoteEditorToolbar.cpp > logs/fix.patch` -> EXIT=0;
  `git apply -R logs/fix.patch` -> EXIT=0
- rebuild (`logs/build-3.log`) -> EXIT=0; ctest (`logs/test-3.log`) -> EXIT=8 (same two slots fail)
- `git apply logs/fix.patch` -> EXIT=0; rebuild of `zene NoteEditorFlTest` (`logs/build-4.log`) -> EXIT=0;
  ctest (`logs/test-4.log`) -> EXIT=0

Neighbouring families:

- `ctest -R '^(NoteEditorTest|NoteGridTest)$'` (`logs/test-5.log`) -> EXIT=8 only because those two
  binaries had not been built yet ("Could not find executable ... Not Run"); after
  `cmake --build build --target NoteEditorTest NoteGridTest -j4` (`logs/build-5.log`, EXIT=0) the rerun
  (`logs/test-6.log`) -> EXIT=0.
- Registered GUI harness `ctest -R '^ControlNoteEditor$'` (`logs/test-7.log`) -> EXIT=8 with a single
  failing check, "a real instrument is available for the conversion (devices=[])" (64 checks ok): the
  `tripleoscillator` plugin binary was not built in this tree. After
  `cmake --build build --target tripleoscillator -j4` (`logs/build-6.log`, EXIT=0) the rerun
  (`logs/test-8.log`) -> EXIT=0.

GUI screenshot evidence (real `zene` binary over the control socket):

- Driver `logs/zoom-selection-driver.py` (modelled on `tests/control-note-editor.py`): opens a clip
  whose narrow opening fit grows rows to 32 px (top_key 68, bottom_key 56), adds notes at keys 40 and
  100 without a refit (both offscreen at 32 px rows; driver asserts this), selects exactly those two
  notes (`note.select`), invokes `window.note_editor_set {zoom_to_selection: true}`, then captures
  `window.screenshot`. Resulting state: `row_height=6, top_key=101, bottom_key=39, visible_rows=63`.
- Command: `QT_QPA_PLATFORM=offscreen python3 logs/zoom-selection-driver.py build/zene logs/zoom-to-selection.png > logs/gui-harness-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (all four driver checks ok).
- Screenshot `logs/zoom-to-selection.png` (sha256
  0b4fb62f03fa8712ca150718bd543946b041b8767ea24ee46300f490acef7a9a) was opened and inspected: the note
  editor shows both selected note bars - key 100 near the top of the canvas and key 40 near the bottom -
  in the small fitted rows, with the velocity lane showing the two selected notes. Before the fix the
  same centred-at-32px state left both bars outside the canvas.
- The widget-level path is driven by the unit tests above (`QTest::keyClick` Z on the real editor and
  selection made through `note.select`); the socket driver covers the `zoom_to_selection` command entry
  point in the real application and captures the resulting state with `window.screenshot`.

Gates (round 1):

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0, every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length: "no new item in your files").

### Round 2 (folded-view correction; logs in ~/.config/kads/zene/state/runs/new-p18-68.r2/logs)

QA's correction commit `9ff76fc7ef` (visible-row centring + `zFitsAsymmetricFoldedSelection`) was
already on this branch at round-2 start (HEAD `5b1f73322c` after the train-76 merge). Verified
independently this session:

- HEAD as submitted: `cmake --build build --target zene NoteEditorFlTest -j4 > r2/build-1.log` -> EXIT=0;
  `ctest -R '^NoteEditorFlTest$' --output-on-failure > r2/test-1.log` -> EXIT=0.
- RED for the folded regression (procedure 4b, round-2 product hunk = QA centring change, diffed against
  round-1 commit `d713f39f46`): `git diff d713f39f46..HEAD -- src/gui/noteeditor/NoteEditorToolbar.cpp > r2/fix.patch`
  -> EXIT=0; `git apply -R r2/fix.patch` -> EXIT=0; rebuild (`r2/build-2.log`) -> EXIT=0;
  ctest (`r2/test-2.log`) -> EXIT=8, exactly one failure:
  `zFitsAsymmetricFoldedSelection() 'g.yOfKey(20) + g.rowHeight() <= g.viewportHeight()' returned FALSE`
  (26 passed, 1 failed) - key 20 offscreen under pitch-midpoint centring, as the reviewer reported.
- Restored: `git apply r2/fix.patch` -> EXIT=0; rebuild `zene NoteEditorFlTest` (`r2/build-3.log`) -> EXIT=0;
  ctest (`r2/test-3.log`) -> EXIT=0.
- Neighbours on the restored build: `NoteEditorTest`+`NoteGridTest` build (`r2/build-4.log`) EXIT=0,
  ctest (`r2/test-4.log`) EXIT=0; `ControlNoteEditor` ctest (`r2/test-5.log`) EXIT=0.
- Folded GUI screenshot evidence: driver `r2/zoom-folded-driver.py` opens a narrow clip (row_height 32),
  adds every key except 65..99, folds to Used (91 rows; endpoints 20/100 offscreen at 32 px - asserted),
  selects keys 20 and 100, invokes `zoom_to_selection`, captures `window.screenshot`. Result:
  `row_height=6, top_key=110, bottom_key=11`. Command
  `QT_QPA_PLATFORM=offscreen python3 r2/zoom-folded-driver.py build/zene r2/zoom-folded-selection.png > r2/gui-harness-2.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (an earlier driver run, `r2/gui-harness-1.log` EXIT=1, failed only because the driver read
  note ids from the wrong field (`id` instead of `note`); fixed in the driver, not the product).
  Screenshot `r2/zoom-folded-selection.png` (sha256
  8a661d2e8684f9cdf31573505489bfb241111442d8191b581f8000046493c7f8) was opened and inspected: both
  selected note bars are inside the canvas (key 100 near the top, key 20 lower down) in the 6 px folded
  rows, velocity lane reporting "2 selected".
- Gates (round 2): `feature_check.py` rerun on the final tree -> see `r2/feature-check-1.log` (EXIT=0,
  every row PASS; recorded with the exact command in the round-2 log).

## Self-check

- **Regression test FAILS without the fix, PASSES with it.** RED before the fix: `logs/test-1.log`
  EXIT=8, exactly `zFitsAWideSelectionVertically` and `zShrinksToTheMinimumForAnUnfittableSelection`
  failing (row height stayed 14 px). Step 4b: with only `NoteEditorToolbar.cpp` reverted via
  `git apply -R logs/fix.patch` and rebuilt, `logs/test-3.log` EXIT=8 (same two failures, 24 passed);
  restored and rebuilt, `logs/test-4.log` EXIT=0. The existing `zZoomsToTheSelection` passes in both.
  Round 2 folded case: reverting only the visible-row centring hunk (`r2/fix.patch`) fails exactly
  `zFitsAsymmetricFoldedSelection` (`r2/test-2.log` EXIT=8, key 20 offscreen, 26 passed); restored,
  `r2/test-3.log` EXIT=0.
- **Deterministic, no timing/sleeps/races.** The tests inject known notes at fixed keys/ticks, set the
  row height explicitly to 14, and drive the real Z key synchronously with `QTest::keyClick`; the
  canvas size is fixed by `init()`'s `resize(1200, 640)`. No wall-clock, `QTest::qWait`, or thread
  involvement anywhere in the new tests.
- **Fix at the cause, complete across callers/siblings.** The cause was the missing vertical fit in
  `zoomToSelection()` itself. All entry points funnel into it and were checked: toolbar QAction
  (`NoteEditorToolbar.cpp:361`), Z key (`:486`), `window.note_editor_set {zoom_to_selection}`
  (`ControlCommandsNoteEditor.cpp:141`, executed by the GUI driver above), and the no-selection fallback
  to `zoomToFit()` (unchanged, still covered by `NoteEditorTest`/`ControlNoteEditor`, EXIT=0). The
  calculation mirrors `zoomToFit()` exactly (fold-aware rows with fallback, margin formula, 6/32 clamp,
  `height >= 60` guard, `setViewport` first, `centreOnKey` after any row-height change). The waveform
  editor's unrelated `SampleSelectionView::zoomToSelection()` was checked and is a different function.
- **No collateral damage.** View-only change: no project/journalled data is written (grid zoom/scroll is
  edit-view state), no saved format changes, and shrink-only means spans that already fit keep the
  user's row height. The only limits applied are `NoteGrid::setRowHeight`'s own clamps, so no caller
  that legitimately exceeds 6 px (e.g. accessible mode's 52 px floor) is rejected - it is clamped by
  the grid as before, and `centreOnKey` still centres the span. Neighbouring suites `NoteEditorTest`,
  `NoteGridTest`, `ControlNoteEditor` all pass on the final build (EXIT=0; see logs above).
- **ALREADY-FIXED / FALSE-POSITIVE?** Not applicable - verdict is REAL/FIXED. Evidence it was real:
  pre-fix `zoomToSelection()` had no `setRowHeight` call (see first section) and the new tests failed
  against it with EXIT=8 while the row height stayed at 14 px.
- **Realtime/undo/commands.** Nothing added runs on the audio thread: the change is GUI-thread view
  code executed on a key/button/command press (arithmetic plus the pre-existing `stateChanged` emit).
  No command was added (so no snapshot/canary movement), and the zoom remains view state with no undo
  step, exactly as before. Local TSan does not run on this box; the change touches only GUI-thread
  editor state already mutated by the old code.
- **Portability.** Only `std::clamp`/`std::max` from `<algorithm>` (already included) and existing
  `NoteGrid` API; no Qt-6-only API, no `std::filesystem`, no POSIX paths, no windows.h macro names.

## Other findings

- The vertical-fit calculation now exists twice (`zoomToFit()` in `NoteEditor.cpp` and the new
  `fittedRowHeight()` helper in `NoteEditorToolbar.cpp`), kept intentionally identical in this fix.
  A follow-up could factor one shared helper for both; not done here to keep the fix minimal.
- In the screenshot, the Inspector's SELECTED NOTES readout shows "0 note(s)" while the velocity lane
  reports "2 selected"; observed only, not investigated (outside this finding's scope).
- `zoomToFit()` (`src/gui/noteeditor/NoteEditor.cpp:425`) still centres by pitch midpoint
  (`(lowest + highest) / 2`) over the clip's used range. Under an uneven fold preset before opening,
  the same row-vs-pitch asymmetry can apply there in principle; QA's correction and this finding are
  scoped to the selected span, and the opening-fit path is covered by `NoteEditorTest` (EXIT=0 in
  round 2). Left as a follow-up candidate, not changed here.
- When a selected endpoint itself is folded away (`rowOfKey == -1`), the endpoint pitch cannot be
  shown at all; centring falls back to the pitch midpoint's nearest visible row (lines 534-535),
  mirroring `zoomToFit`'s fallback. Both-endpoints-visible is therefore only claimed when both
  endpoints are in the fold, which is what `zFitsAsymmetricFoldedSelection` asserts.
