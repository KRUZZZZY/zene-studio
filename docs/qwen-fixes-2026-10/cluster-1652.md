FIXED

# Cluster 1652 — Reverse sample bypassed the undo journal

## Verdict evidence

REAL. `SampleClipView::reverseSample()` (`src/gui/clips/SampleClipView.cpp:743-758`
before the fix) toggled `m_clip->m_sample.setReversed(...)`, rewrote the start offset
with `setStartTimeOffset(length - offset - sampleLength())`, emitted `wasReversed()`
and called `Engine::getSong()->setModified()` — with no journal checkpoint at all.
Undo therefore could not take the reversal back.

The fix takes ONE clip checkpoint before the mutation:
`m_clip->addJournalCheckPoint()` at `src/gui/clips/SampleClipView.cpp:750`
(after the edit, `reverseSample()` is at lines 743-764).

A clip checkpoint is a true inverse here because both mutated values are serialised
on the clip element and read back by `loadSettings`:

- `off` (the start offset): written by `SampleClip::saveSettings`
  (`src/core/SampleClip.cpp:1082`) and read back by `loadSettings`
  (`src/core/SampleClip.cpp:1183`, `setStartTimeOffset(_this.attribute("off").toInt())`).
- `reversed`: written only when reversed (`src/core/SampleClip.cpp:1121-1124`) and
  read back reset-on-absence (`src/core/SampleClip.cpp:1234-1241`), emitting
  `wasReversed()` when the flag changes, so the view and the Repeat/Gate transient
  refresh (`src/core/SampleClip.cpp:98`) follow an undo too.

Undo/redo therefore restore flag and offset together in one step, with no new
control command (the ControlCommandsSnapshot canary is untouched).

## Regression test (round 2: menu-driven)

`ArrangerTimelineTest::reversingASampleIsOneUndoStep`
(`tests/src/gui/ArrangerTimelineTestParts4.h:124`, slot declared in
`tests/src/gui/ArrangerTimelineTest.cpp` and registered in
`everyTimelineTestIsAPrivateSlot`). Round 1 drove `view->reverseSample()` directly;
round 2 drives the REAL interaction the reviewer asked for:

1. A right-button `QContextMenuEvent` on the clip view opens
   `SampleClipView::constructContextMenu` (`SampleClipView.cpp:114`); the helper
   `triggerReverseSampleMenu` (`ArrangerTimelineTestParts4.h:71`) finds the
   "Reverse sample" `QAction` (the entry added at `SampleClipView.cpp:127-132`)
   inside the menu's own event loop and triggers it, exactly as a click would.
2. One `Ctrl+Z` key (`QTest::keyClick` on the activated main window) takes the
   whole reversal back; redo is via the journal.

It asserts one undo step, undo (flag false, offset 0) and redo (flag true,
offset = length − sampleLength = 100) on a 200-tick clip with a 100-tick ramp
sample. Deterministic: no sleeps, no rendering timing, no threads; the only
timer is the menu's own event-loop probe (the `SampleClipContextMenuTest` seam).

RED (product hunk reverted, round-2 logs): `./ArrangerTimelineTest
reversingASampleIsOneUndoStep` EXIT=1, `Actual (journal->undoDepth()): 0,
Expected (1)` (`test-11-red.log`). GREEN: EXIT=0 PASS (`test-14-green.log`);
full family `ctest -R ArrangerTimelineTest` EXIT=0 (`test-15-full.log`).
Siblings `SampleClipWindowTest` + `SampleClipContextMenuTest` EXIT=0
(`test-9-siblings.log`).

Step 4b (product file only, from the base commit):
`git diff be86a89e2f HEAD -- src/gui/clips/SampleClipView.cpp > logs/fix.patch`
EXIT=0; `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, test EXIT=1
(`test-11-red.log`); `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0,
test EXIT=0 (`test-14-green.log`).

GUI evidence (src/gui change): with `QWEN_CAPTURE_DIR` set the test grabs the
clip view at each stage and composes them:
`1652-sequence.png` = before (ascending ramp, offset 0) | reversed (descending
ramp, offset 100) | after one Ctrl+Z undo (ascending again) — plus per-stage
grabs `1652-1-before.png`, `1652-2-reversed.png`, `1652-3-undone.png`,
`1652-4-redone.png` and the product's own `window.screenshot`
(`1652-main.png`). Driver command:
`QWEN_CAPTURE_DIR=<r2 logs>/capture1652 ./ArrangerTimelineTest
reversingASampleIsOneUndoStep` EXIT=0 (`test-14-green.log`). All images were
opened and checked: the sequence shows the ascending→descending→ascending
waveform that only the menu reverse and its undo produce. (The main-window
shot matches round 1: offscreen paints the arranger rows but not the clip, so
the readable proof is the clip-view sequence.)

## Commands and EXIT codes (round-2 logs in `/home/kruzzzzy/.config/kads/zene/state/runs/1652.r2/logs`)

- Build (menu-driven test): `cmake --build build --target ArrangerTimelineTest -j4` EXIT=0 (`build-9.log`)
- GREEN run: `QWEN_CAPTURE_DIR=.../capture1652 ./ArrangerTimelineTest reversingASampleIsOneUndoStep` EXIT=0 (`test-14-green.log`)
- RED run (hunk reverted): `./ArrangerTimelineTest reversingASampleIsOneUndoStep` EXIT=1 (`test-11-red.log`)
- Full family: `ctest -R ArrangerTimelineTest --output-on-failure` EXIT=0 (`test-15-full.log`)
- Siblings: `ctest -R 'SampleClipWindowTest|SampleClipContextMenuTest' --output-on-failure` EXIT=0 (`test-9-siblings.log`)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check-2.log`; complexity pass after splitting the helpers)

Round-1 logs (direct-slot drive) remain in the r1 log folder; the r2 runs above
supersede them for the GUI proof.

## Scope notes

- No collateral damage: no file format change (the checkpoint reuses the existing
  `off`/`reversed` attributes, so old projects load exactly as before), no new
  command, no audio-thread change (GUI thread only; the checkpoint serialises on
  the control thread exactly like every other clip edit).
- Siblings checked: the other `setReversed` writers are load/restore paths
  (`src/core/SampleClip.cpp:489` carries the flag across a source swap under the
  changes guard; `:1239` is the restore itself) and test fixtures — none is a
  user menu action bypassing the journal. `dropEvent`/`mouseDoubleClickEvent`
  in the same view also mutate without a checkpoint, but they are outside this
  finding and were left alone.
- Registration: entries added to `tests/upstream-modifications.txt` for the
  product file and the test files; no new product file, so
  `tests/fork-sources.txt` is unchanged. Gates pass (above).

## Self-check

- **RED/GREEN exit codes**: proven in round 2 with the menu-driven test.
  Without the product change: `./ArrangerTimelineTest reversingASampleIsOneUndoStep`
  EXIT=1, `Actual (journal->undoDepth()): 0, Expected (1)` (`test-11-red.log`).
  With it: EXIT=0 PASS (`test-14-green.log`); full family `ctest -R
  ArrangerTimelineTest` EXIT=0 (`test-15-full.log`). Revert/re-apply commands
  and exits are in the Regression section above.
- **Deterministic**: the test drives the real context menu synchronously in the
  GUI fixture (the `SampleClipContextMenuTest` timer-inside-the-menu-loop seam);
  the sample is a fixed ramp vector built in the test, lengths/offsets are fixed
  ticks, undo is a `QTest::keyClick` Ctrl+Z on the activated main window and
  redo a direct journal call. No sleeps, no wall clock, no threads.
- **At the cause, siblings checked**: the single missing checkpoint was added in
  `SampleClipView::reverseSample()` itself (the one caller of that slot is the
  "Reverse sample" context-menu action, `SampleClipView.cpp:127-132`; the test
  now triggers that action, not the slot). The other `setReversed` writers are
  the load/restore path (`SampleClip.cpp:1239`, reset-on-absence inverse) and the
  source-swap carry-over (`SampleClip.cpp:489`, under the changes guard) —
  neither is a user menu action, and both stay consistent. The view cache
  invalidation and `wasReversed()` emission are unchanged and still fire on the
  edit and on an undo restore.
- **No collateral damage**: no saved-format change — the checkpoint reuses the
  existing `off` and `reversed` attributes, so old projects load byte-identically
  and a checkpoint of an unedited clip serialises as before. No new limit or
  check was added. `SampleClipWindowTest` and `SampleClipContextMenuTest` still
  pass (EXIT=0, `test-9-siblings.log`); no control command was added, so the
  ControlCommandsSnapshot canary is untouched; GUI thread only, nothing new on
  the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE**: not applicable — verdict is FIXED (REAL
  bug, evidence above).

## Other findings

- The main-window `window.screenshot` under offscreen shows the arranger with the
  sample track row but the clip itself not painted (the view's own grab does show
  it); left alone as outside this finding.
- Round-2 review note addressed: the proof no longer calls `reverseSample()`
  directly nor relies on the empty main-window shot; it triggers the
  "Reverse sample" menu entry and shows before/reversed/undone.
