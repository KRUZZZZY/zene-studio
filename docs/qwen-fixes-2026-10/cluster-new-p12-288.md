FALSE-POSITIVE

# cluster new-p12-288 - "Hit testing misses the space occupied by pinned-row placeholders"

Finding (Luna's patrol), `src/gui/editors/TrackContainerView.cpp:~360` (`trackViewAt`): "Hit testing skips
pinned views without advancing `y_cnt`. The pin strip keeps placeholders in the scroll layout, so rows below
a pinned folder are offset from the hit-test coordinates." Reproduce: "Pin a folder and click a row below its
placeholder. The click can resolve to the wrong track." Proposed fix: "Include placeholder height in
hit-test position accounting."

## Decision: FALSE-POSITIVE

The premise does not hold in this tree: the placeholder the pin strip keeps in the scrolling layout is
**zero-height by design**, the scrolling layout has no margins and no spacing, so a pinned row leaves no space
behind and the rows below it are drawn exactly where they always were. `trackViewAt` skips the pinned row
without advancing `y_cnt` *because* its slot measures nothing - that is what keeps the hit test in step with
the drawn rows. Adding the pinned row's height to `y_cnt`, which is what the proposed fix amounts to when the
placeholder measures 0, is what would introduce the misalignment the finding describes (mutation M2 below).

### Code evidence (read this session)

- `src/gui/TrackPinStrip.cpp:86-94` - `TrackPinStrip::placeholderFor()`: `placeholder = new QWidget;`
  `placeholder->setFixedHeight(0);` (`:92`). The widget that stands in the scrolling list for a pinned row is
  0 px tall, so the rows below it are not offset.
- `src/gui/editors/TrackContainerView.cpp:116-120` - the scrolling layout that holds the rows:
  `m_scrollLayout->setContentsMargins(0, 0, 0, 0); m_scrollLayout->setSpacing(0);`. No margins and no spacing
  are added between rows either.
- `include/TrackPinStrip.h:47-49` - the intended contract, in the class's own documentation: "The scrolling
  list keeps a zero-height placeholder where each pinned row was, so its layout index of every row still
  equals the row's index in TrackContainerView's track list (moveTrackView inserts by that index)."
- `src/gui/editors/TrackContainerView.cpp:470-487` - `trackViewAt()`: `y_cnt` advances by the `height()` of
  every visible row that is a child of the scroll area (`:480` skips a pinned row, `:482-484` accumulate and
  compare). Since a pinned row's slot in that layout is a zero-height placeholder, skipping it without
  advancing `y_cnt` is exactly the accounting that matches the drawn layout.
- `tests/src/gui/TrackFolderMenuTest.cpp:395` - the pin test that already existed asserts the same thing:
  `QCOMPARE(rows->itemAt(index)->widget()->height(), 0);` ("a placeholder that takes no room, so every row
  below keeps its index", `:391`).

### Runtime evidence, on the unchanged product code

The measurement drove the real song editor with `QT_QPA_PLATFORM=offscreen`, pinned a folder through the
registered command (`track.set_pinned`, the Folder menu's Pinned), and compared every drawn row's geometry
with what `trackViewAt` returns for its first and last pixel:

- `logs/test-3.log` - a diagnostic build printed, for a 59-row list with a pinned folder in the middle:
  `rows seen 59, mismatches 0, acc 1888, content height 1888`. The scrolling list's height equals the sum of
  the visible rows exactly (no room is reserved for the placeholder), and the hit test names the correct row
  at each row's first, middle and last pixel.
- `logs/test-2.log` - the per-row table: the pinned row (index 12) reports `parentIsContent=0, y=0` (it is in
  the strip), the first row below it is drawn at `y=352`, and that is exactly where `trackViewAt` stops
  looking for it (`accTop=352`, `midHit=13`). Row index 1 in that list is a hidden row and takes no space on
  either side.
- `logs/test-5.log` and `logs/test-8.log` - the committed regression case
  `TrackFolderMenuTest::aPinnedRowsPlaceholderDoesNotShiftHitTesting`
  (`tests/src/gui/TrackFolderMenuTest.cpp:479-519`, helper `scrollingRowsHeight` at `:92-100`) passes on the
  unchanged product code, with the whole family green (`1/1` test, 12 cases).

### The test does catch the bug - mutation runs

The committed test asserts the invariant the finding says is broken. To prove it is sensitive, the finding's
premise was injected twice, rebuilt, and run against the same test:

| run | mutation | result |
|---|---|---|
| M1 | `src/gui/TrackPinStrip.cpp:92` `setFixedHeight(0)` -> `setFixedHeight(8)` (`logs/mutation-1-placeholder-height.patch`): the placeholder occupies space | `logs/test-6.log` EXIT=8 - the new test fails on `QCOMPARE(...widget()->height(), 0)` (`:495`), and so does the existing pin test (`:395`) |
| M2 | `src/gui/editors/TrackContainerView.cpp:480` deleted - the hit test counts the pinned row, i.e. the finding's "include the placeholder height in hit-test accounting" applied to a zero-height placeholder (`logs/mutation-2-count-pinned-row.patch`) | `logs/test-7.log` EXIT=8 - `FAIL! : aPinnedRowsPlaceholderDoesNotShiftHitTesting 'editor->trackViewAt(view->y()) == view' returned FALSE. (the hit test misses row 13 (y 352, h 32) at its first pixel)` |
| restored | both files copied back from the originals kept in the log folder | `logs/build-10.log`, `logs/test-8.log` EXIT=0 - family green; `git diff --stat` shows only the test file |

So the rows *would* be off - by the placeholder's height, or by the pinned row's height - if either premise
were true, and this test says so. Neither is true in this tree.

## Commands and exit codes (all logs in `~/.config/kads/zene/state/runs/new-p12-288.r1/logs`)

```
# build of the test target, from the worktree (chained runs record the test's exit code in the test log)
cmake --build build --target TrackFolderMenuTest -j4 > logs/build-10.log 2>&1     # EXIT=0
# test family, from build/tests
ctest -R TrackFolderMenuTest --output-on-failure > logs/test-8.log 2>&1; echo EXIT=$?   # EXIT=0, 1/1 passed
python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?           # EXIT=0
```

Gate table (`logs/gates-1.log`, unpiped `EXIT=0`):

```
feature-check kads-new-p12-288 (base e7d694fc0, 1 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Development runs of the measurement itself, kept for honesty (they are probe artefacts, not product
failures): `build-1` EXIT=2 and `build-2` EXIT=2 (the probe called a private method / a `QVERIFY2` in a
non-void helper), `test-1` EXIT=8 (the probe's measurement was not settled - the same measurement with
one more event-loop turn is clean, `test-2`/`test-3`), `test-4` EXIT=8 (an earlier version of the committed
test did not reset the scrollbar that the neighbouring pin case leaves scrolled; `trackViewAt` takes a
viewport position and adds the scrollbar's value itself, so the committed test sets the bar to 0 and asserts
it, `:502-504`). Each of these was fixed in the measurement, never in the product.

No product file was changed. The only change in this commit is the regression case in
`tests/src/gui/TrackFolderMenuTest.cpp` (an inherited test file already registered in
`tests/upstream-modifications.txt`).

Completion check (`logs/submit-1.log`, unpiped `EXIT=0`):

```
PRE-SUBMIT CHECK for new-p12-288
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p12-288.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Rerun after the report was committed (`logs/submit-2.log`, unpiped `EXIT=0`): the same five PASS rows and
`RESULT: PASS - submit`, no FAIL.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There is
  no product change to revert: the verdict is FALSE-POSITIVE and the product files are at HEAD
  (`src/gui/TrackPinStrip.cpp` and `src/gui/editors/TrackContainerView.cpp` show no diff). The test passes on
  that unchanged code (`logs/test-5.log`, `logs/test-8.log` EXIT=0) and fails when the finding's premise is
  injected: M1 `logs/test-6.log` EXIT=8, M2 `logs/test-7.log` EXIT=8, with the failure naming row 13 at y 352
  under M2 - the row below the pinned folder's placeholder.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** No sleep and no clock. The two
  synchronisation points are Qt's own: `QTRY_VERIFY(pinStrip()->pinnedViews().contains(view))` for the
  queued re-layout, and `QTRY_COMPARE(scrollingRowsHeight(editor), content->height())` for the layout to
  settle. The values compared are injected by the test itself (the folder it pins, the four rows it adds);
  the hit-test positions are derived from the widgets' own geometry.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** No
  product code changed. Both product callers of `trackViewAt` were read: `src/gui/editors/SongEditor.cpp:848-856`
  (`trackIndexFromSelectionPoint`, which passes `yPos - contentWidget()->y()` - the viewport coordinate, below
  the pin strip, so the strip's own height is not part of the list's coordinates) and
  `src/gui/tracks/TrackView.cpp:530-533` (a drag-move, which passes
  `contentWidget()->mapFromGlobal(...).y()` - a scrolling-list coordinate). Both are correct against a
  zero-height placeholder, and the mutation M2 shows the accounting would break for the rows below if it
  changed.
- **"No collateral damage: old projects and saved data still load as before."** Nothing in the product or in
  the persisted format changed; the pinned flag is read exactly as before. The new case only observes the
  song editor and leaves the folder pinned in the test song like the neighbouring pin case does.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** `src/gui/TrackPinStrip.cpp:92` (`setFixedHeight(0)`), `include/TrackPinStrip.h:47-49` (the
  documented zero-height placeholder), `src/gui/editors/TrackContainerView.cpp:118-119` (no margins, no
  spacing in the scrolling layout) and `:480` (`trackViewAt` skips the pinned row), plus the runtime
  measurement in `logs/test-3.log` (59 rows, 0 mismatches, list height == sum of rows).
- **Realtime, undo and commands.** No audio-path code, no undo step and no control command is touched; the
  only new code is a test. The pinned flag is set through the existing `track.set_pinned`, so the
  ControlCommandsSnapshot canary is unchanged.
- **GUI harness / screenshot.** Not applicable: no file under `src/gui` changed. The evidence is the GUI test
  itself, which drives the real song editor (`getGUI()->songEditor()->m_editor`, the live pinned command) and
  reads the real widgets' geometry.
- **Registration.** No new file; `tests/src/gui/TrackFolderMenuTest.cpp` is already listed in
  `tests/upstream-modifications.txt`. `fork-sources`, `all-sources-reproduce` and `no-upstream-regression`
  all pass (`logs/gates-1.log`).

## Other findings

- `TrackContainerView::totalHeightOfTracks()` (`src/gui/editors/TrackContainerView.cpp:676-685`) sums **every**
  row, including rows the list does not draw (hidden rows and a pinned row), and `SongEditor` uses it to size
  the position line (`src/gui/editors/SongEditor.cpp:767`). `docs/TRACK-FOLDER-DESIGN.md:177` says it must
  skip hidden rows. That is a different function from the one this finding names, so it is reported here, not
  changed.
