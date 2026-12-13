FIXED

# Cluster new-p10-132: a folder drag can act on a different span after concurrent edits

## Verdict: REAL

`FolderSummaryLane` kept the dragged summary clip as an index (`int m_dragged`). `mouseReleaseEvent` recomputed
`spans()` and took `all[m_dragged]`. A control command that moves, resizes or deletes a span between press and
release (`track.folder_move`, `range.delete`, ...) reorders the list, so the release moved, copied, resized or
deleted a different span. Before the fix the only guard was `index >= all.size()` (the old
`FolderSummaryLane.cpp:381`), which cannot tell that the span at the index changed.

## Fix

- `include/FolderSummaryLane.h`: `m_dragged` is now `std::optional<FolderSpan>`, the span as it was at the press.
- `src/gui/tracks/FolderSummaryLane.cpp`: new `sameSpan()` in the anonymous namespace (`sameSpans` uses it); `mousePressEvent`
  stores `spans()[index]`; `mouseReleaseEvent` takes and clears `m_dragged`, finds an equal span in the fresh
  `spans()` and cancels (`update()`, no command) when none matches, otherwise uses the matched span for
  `clickSpan`/`finishDrag`; `paintEvent` marks the dragged span by `sameSpan`; the `m_dragged < 0` checks are `!m_dragged`.
- `FolderSummary.h` is untouched. No control command added; nothing here is on the audio thread (GUI-thread widget code).
- Siblings checked: `m_dragged` has no other readers (`paintEvent`, `mouseMoveEvent`, release only). `contextMenuEvent`
  copies the `FolderSpan` by value at the menu, not an index, so it has no stale-index window.

## Regression test

`tests/src/gui/FolderSummaryLaneTest.cpp` slot `aDragCancelsWhenAnotherEditReorderedTheSpans`: press on span 0, run
`track.folder_move` (start 0, end 288, delta 1000) through the registry so the 768..960 span becomes index 0, release
with a one-bar delta, assert the layouts of both tracks are unchanged by the release, then undo the control edit.
No timing: the edit is injected synchronously between the press and release events.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-132.r2/logs)

- Product change reversed (`git diff -- include/FolderSummaryLane.h src/gui/tracks/FolderSummaryLane.cpp > fix.patch && git apply -R fix.patch`, EXIT=0):
  - `cmake --build build --target FolderSummaryLaneTest -j4 > build-red.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R FolderSummaryLaneTest --output-on-failure > test-red.log 2>&1` EXIT=8: `Totals: 15 passed, 2 failed`.
    The new slot fails at `FolderSummaryLaneTest.cpp:455`: layout was `[(960,1152), (1000,1192)]`, expected
    `[(768,960), (1000,1192)]`: the release moved the span that had become index 0. The second failure
    (`aLockedChildRefusesTheGroupEdit`, `:154` `startsOf(m_a)` `[960, 1000]`) is leftover state from the first, because the
    failing slot never reached its undo.
- `git apply fix.patch` EXIT=0, then:
  - `cmake --build build --target FolderSummaryLaneTest -j4 > build-green.log 2>&1` EXIT=0
  - `ctest -R FolderSummaryLane --output-on-failure > test-green.log 2>&1` EXIT=0: `100% tests passed out of 1`; the
    Qt `Totals: 17 passed, 0 failed, 0 skipped` line is in `build/tests/Testing/Temporary/LastTest.log`.
  - `cmake --build build --target zene -j4 > build-zene.log 2>&1` EXIT=0
- `python3 .../feature_check.py <worktree> > feature-check.log 2>&1` EXIT=0: fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS; `RESULT: PASS`.

- Screenshot (round 2): the regression slot writes the lane with `QWidget::grab()` when `ZENE_FOLDER_DRAG_SHOT` is set (after the
  cancelled release, before the undo). `cmake --build build --target FolderSummaryLaneTest -j4` EXIT=0 (`build-shot.log`);
  `ZENE_FOLDER_DRAG_SHOT=<logs>/folder-drag-cancel.png ctest -R FolderSummaryLane --output-on-failure` EXIT=0 (`test-shot.log`).
  The image shows the lane with the two summary clips at their post-control-edit places (the release did not move either).
  `feature_check.py` re-run after this change: EXIT=0, `RESULT: PASS` (`feature-check2.log`).

## Not verified

- Only the offscreen QTest of the lane was run; the screenshot is a widget grab from that test, not a `window.screenshot` of a running app.
- No TSan (not available locally); the lane is single-threaded GUI code, and a control command from the socket
  runs on the GUI thread between events, which is the interleaving the test forces.

## Other findings

- `mouseReleaseEvent` does not check which button was released (a right-button release during a left drag would end it). Not changed.
- The test run prints `QObject::connect: No such slot lmms::SampleClip::updateLength()` warnings in other slots; not investigated.

Delegation: Haiku ran the red build+ctest, the green build+ctest and the zene build, and reported exit codes and failing slots; I read `test-green.log` and the red failure details myself.

## Self-check

- Red/green: with the product change reversed the new slot failed (ctest EXIT=8, `FolderSummaryLaneTest.cpp:455`); with it applied ctest EXIT=0 (`test-red.log`, `test-green.log`).
- Deterministic: no timers or sleeps. The only "concurrent" edit is `track.folder_move` called synchronously via `ControlRegistry` between `QTest::mousePress` and `QTest::mouseRelease`, with fixed ticks (delta 1000, release one bar of pixels).
- Cause and completeness: the cause was the index identity of `m_dragged`; it is now the span value and every use of it (press, move, release, paint) was converted. `contextMenuEvent` already captures the span by value. `finishDrag`/`clickSpan` receive the matched span from the fresh list, so they act on current bounds.
- Collateral: no saved data, command, schema or header API other than the private `m_dragged` member changed. A drag whose span is unchanged behaves as before (same index/span, same commands); other existing slots (drag, ctrl-drag copy, edge resize, selected-span move) still pass (17 passed, 0 failed). The new cancel only triggers when no equal span (start, end, clip count) remains. Residual: an edit that changes the span's content but leaves start/end/clip count identical is not detected; that span is still the same stretch, so acting on it is the intended target.
- Verdict is FIXED (not ALREADY-FIXED / FALSE-POSITIVE).
