FALSE-POSITIVE

# cluster new-p16-251 — "Track hit testing ignores the new spacer height"

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-251`, branch
`bugs/qwen-new-p16-251`. No product change was made: `TrackContainerView::trackViewAt()` already counts every
row's spacer, and the gap a spacer opens belongs to the row that draws it. Both halves of the finding — "the
method advances by each view's height but not `spacerPixels()`" and "a click in the gap lands on the following
row" — are answered below with the code and with a run in the real application.

## The code the finding points at

`src/gui/editors/TrackContainerView.cpp:470-487`, `trackViewAt()`:

```cpp
for (const auto& trackView : m_trackViews)
{
    if (trackView->parentWidget() != m_scrollArea->widget()) { continue; } // E21: a pinned row
    if (!trackView->isVisible()) { continue; }
    const int y_cnt1 = y_cnt;
    y_cnt += trackView->height();          // :483 — the WHOLE row, spacer included
    if (abs_y >= y_cnt1 && abs_y < y_cnt) { return trackView; }
}
```

The `+ spacerPixels()` the finding asks for is already inside `trackView->height()`.

## Why the row height contains the spacer

- `src/gui/tracks/TrackView.cpp:324-331` `applySpacer()`:
  `layout()->setContentsMargins(0, 0, 0, spacer)` (`:329`) and
  `setFixedHeight(std::max(scaledPixels(m_track->getHeight()), trackLaneHeight()) + spacer)` (`:330`).
  `setFixedHeight` sets minimum and maximum, so the row is exactly the track plus its spacer.
- The early return at `:328` cannot swallow a spacer: it fires only when there is no spacer *and* the bottom
  margin is already 0, and a `TrackView` always has a layout (`QHBoxLayout` in the constructor,
  `src/gui/tracks/TrackView.cpp:147-149`).
- `src/gui/tracks/TrackView.cpp:753-759` `resizeToHeight()` keeps the same invariant (`+ spacer` at `:758`,
  and the track keeps `height() - spacer` at `:759`); `modelChanged()` re-applies it (`:388-389`).
  `realignTracks()` calls `applySpacer()` for every row (`src/gui/editors/TrackContainerView.cpp:426`), and
  every spacer change ends there (`TrackSpacers::changed` → `realignTracks`,
  `src/gui/editors/TrackContainerView.cpp:157-158`).
- The spacer is not a separate layout item: it is a bottom band inside the row's own widget — the contents
  margin above, and `paintEvent()` paints it at `QRect(0, height() - spacer, width(), spacer)`
  (`src/gui/tracks/TrackView.cpp:613-616`). The scroll layout itself has no spacing and no margins
  (`src/gui/editors/TrackContainerView.cpp:116-120`), so consecutive rows touch and the only gap is that band.
- The contract is stated where the feature lives: `include/TrackSpacers.h:38-44` — "the track list draws it
  as a band at the bottom of the track's row (TrackView::applySpacer)"; `include/TrackView.h:116-119` — "the
  row is the track's own height plus its spacer ... a band at the bottom where the row's widgets do not
  reach"; `include/TrackView.h:163-164` — `laneHeight()` is `height() - spacerPixels()`, i.e. the row's
  widgets shrink, the row does not.

## Why `totalHeightOfTracks()` needs `+ spacerPixels()` and `trackViewAt()` does not

`src/gui/editors/TrackContainerView.cpp:676-683` sums the **model** height,
`scaledPixels(trackView->getTrack()->getHeight()) + trackView->spacerPixels()` (`:681`). The model does not
carry the spacer, so that function has to add it. `trackViewAt()` sums the **view** height, which already
has it — so the two agree. That asymmetry is the finding's misreading: commit `009f591b27` (the spacer
feature) added the `+ spacerPixels()` to `totalHeightOfTracks` and left `trackViewAt` alone, correctly.

## Run in the real application (temporary probe, not shipped)

A temporary case in the existing GUI test `AutomationLaneChildGuiTest` (real `MainWindow`, one instrument row
plus its automation-lane row) set a 24 px spacer on the owner through
`TrackSpacers::instance().setSpacer()`, called `realignTracks()` and then read the two rows and the hit test.
The case was reverted afterwards: `git status --porcelain` printed nothing, and the untouched test file was
rebuilt and re-run (all cases pass).

```
QINFO  : AutomationLaneChildGuiTest::spacerGapBelongsToItsOwnerRow() PROBE before: owner row 32 px, spacer 0 px, lane row 32 px at y=32
QINFO  : AutomationLaneChildGuiTest::spacerGapBelongsToItsOwnerRow() PROBE after: owner row 56 px, spacer 24 px, lane row 32 px at y=56; trackViewAt(55)=owner trackViewAt(56)=lane
PASS   : AutomationLaneChildGuiTest::spacerGapBelongsToItsOwnerRow()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 2765ms
```

y=55 is inside the gap and hits the **owner**; the following row starts at 56, where the owner's row ends —
not at 32, which is what the finding predicts. The same case asserted `m_laneView->y() == m_ownerView->height()`
(the layout, not just the arithmetic), that the lane row's own height did not change, and that the owner's row
grew by exactly `spacerPixels()`.

The suggested "fix" — skip the spacer in the y arithmetic and leave the gap without a track hit — would make
the hit test disagree with the widget that receives the click (the owner's own `TrackView` holds and paints
that band) and would make `SongEditor::trackIndexFromSelectionPoint()`
(`src/gui/editors/SongEditor.cpp:848-856`) answer "past the last row" for a click in a spacer, because it
turns `nullptr` into `trackViews().count()` (`:853-855`).

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-251.r1/logs/`.

| command | log file | exit |
|---|---|---|
| `cmake --build build --target AutomationLaneChildGuiTest -j4` (probe in place) | `build-1-probe.log` | 0 |
| `ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` (probe in place) | `test-1-probe.log` | 0 — `1/1 Test #541 ... Passed`, `100% tests passed out of 1` |
| `./AutomationLaneChildGuiTest spacerGapBelongsToItsOwnerRow` | `test-2-probe-single.log` | 0 — `PASS : ...::spacerGapBelongsToItsOwnerRow()` |
| `cmake --build build --target AutomationLaneChildGuiTest -j4` (probe with measured values) | `build-2-probe.log` | 0 |
| `./AutomationLaneChildGuiTest spacerGapBelongsToItsOwnerRow` (measured run) | `test-3-probe-numbers.log` | 0 — the `PROBE before` / `PROBE after` lines above |
| probe reverted, `cmake --build build --target AutomationLaneChildGuiTest -j4` | `build-3-restored.log` | 0 |
| `ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` (restored file, whole class) | `test-4-restored.log` | 0 — `100% tests passed out of 1` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 — `RESULT: PASS` (8 gates PASS) |
| `git status --porcelain` | — | printed nothing (clean before the report was written) |

The probe was applied with the `edit` tool against a copy of the file kept at
`logs/backup-AutomationLaneChildGuiTest.cpp` and restored from that copy; `git status --porcelain` printed
nothing after the restore, so the tree holds no probe code.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable, and no claim is made: there is no product change to revert. Step 4b exists to prove a fix's
  test, and a FALSE-POSITIVE verdict has no fix; the "product change" the finding proposes was deliberately
  not made, because it would introduce the mis-hit it claims to remove (see the last paragraph before the
  commands). What was run instead is the strongest available check of the claim: the temporary probe measured
  the live geometry and hit test and exited **0** (`test-3-probe-numbers.log`), and the untouched test class
  was rebuilt and re-run after the probe was removed and also exited **0** (`test-4-restored.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe used no clock and no sleep.
  It set the spacer through `TrackSpacers::instance().setSpacer()`, called `realignTracks()` — the function
  every spacer change ends in (`src/gui/editors/TrackContainerView.cpp:426`) — and read the resulting
  geometry and hit test directly; `QCoreApplication::processEvents()` drains the queued realign, the same seam
  the file's other cases use.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** There is no fix to place. All three callers of `trackViewAt()` were read and none needs a
  spacer term: `TrackView::mouseMoveEvent` (`src/gui/tracks/TrackView.cpp:529-532`, drag target),
  `SongEditor::trackIndexFromSelectionPoint` (`src/gui/editors/SongEditor.cpp:848-856`, rubber band) and the
  tests. The sibling hit paths agree with it: pinned rows are skipped by the parent check at
  `src/gui/editors/TrackContainerView.cpp:480` and are replaced in the scroll layout by zero-height
  placeholders (`src/gui/TrackPinStrip.cpp:88-95,97-102`), hidden rows are skipped at `:481` and are not laid
  out, and `totalHeightOfTracks()` (`:676-683`) adds the spacer to the model height so that it matches the
  same sum.
- **No collateral damage.** No product file changed, so no project, save file, command, undo step, limit or
  check is touched, and old projects load exactly as before. Nothing on the audio thread is involved:
  `trackViewAt()` is read by the UI thread from mouse and rubber-band handlers only.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `src/gui/editors/TrackContainerView.cpp:483` sums `trackView->height()`;
  `src/gui/tracks/TrackView.cpp:330` makes that height the track plus the spacer;
  `src/gui/tracks/TrackView.cpp:616` paints the band inside the row; `include/TrackSpacers.h:38-44` and
  `include/TrackView.h:116-119` state the contract ("a band at the bottom of the track's row"); and
  `src/gui/editors/TrackContainerView.cpp:681` shows the model-height sum that does need the spacer term.

## Other findings

- `TrackContainerView::totalHeightOfTracks()` (`src/gui/editors/TrackContainerView.cpp:676-683`) sums the
  model height, while a row is `max(scaledPixels(track height), trackLaneHeight()) + spacer`
  (`src/gui/tracks/TrackView.cpp:330`). Those agree in standard mode (`MINIMAL_TRACK_HEIGHT ==
  DEFAULT_TRACK_HEIGHT == 32`, `include/Track.h:71-72`) but not in accessible mode, where `trackLaneHeight()`
  is taller (`src/gui/tracks/TrackView.cpp:71-79`): the arranger's position line
  (`src/gui/editors/SongEditor.cpp:766-767`) would then be short by that difference per track. Not verified
  at runtime in this session and unrelated to this finding — recorded only, not fixed here.
