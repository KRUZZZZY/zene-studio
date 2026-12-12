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

## Regression test

`ArrangerTimelineTest::reversingASampleIsOneUndoStep`
(`tests/src/gui/ArrangerTimelineTestParts4.h:71`, slot declared in
`tests/src/gui/ArrangerTimelineTest.cpp` and registered in
`everyTimelineTestIsAPrivateSlot`). It drives the real menu slot
`SampleClipView::reverseSample()` on a 200-tick sample clip (100-tick sample,
ramp waveform), asserts one undo step, then undo (flag false, offset 0) and redo
(flag true, offset = length − sampleLength = 100). Deterministic: no sleeps,
no rendering timing, no threads.

RED (without the product fix, `test-1-red.log` and re-proved in 4b as
`test-13-red2.log`): `FAIL! ... compared values are not the same — Actual
(journal->undoDepth()): 0, Expected (1)`, exit 1.

GREEN (`test-2-green.log`, `test-14-green2.log`): PASS, exit 0. Full family
`ctest -R ArrangerTimelineTest` exit 0 (`test-3-full-green.log`,
`test-15-full.log`). Siblings `SampleClipWindowTest` +
`SampleClipContextMenuTest` exit 0 (`test-7-siblings.log`).

Step 4b (patch revert/re-apply, product file only):
`git diff -- src/gui/clips/SampleClipView.cpp > logs/fix.patch` EXIT=0;
`git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, test EXIT=1
(`test-13-red2.log`); `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0,
test EXIT=0 (`test-14-green2.log`).

GUI evidence (src/gui change): the test drives `view->reverseSample()` (the exact
slot the "Reverse sample" context-menu action invokes,
`src/gui/clips/SampleClipView.cpp:127-132`) and, when `QWEN_CAPTURE_DIR` is set,
captures after the redo: `window.screenshot` (main window) plus the clip view's
own grab showing the descending ramp at the mirrored offset. Driver command:
`QWEN_CAPTURE_DIR=.../logs/capture1652 ./ArrangerTimelineTest reversingASampleIsOneUndoStep`
exit 0 (`test-14-green2.log`). Rendered images were opened and checked.

## Commands and EXIT codes (all logs in the run log folder)

- RED build: `cmake --build build --target ArrangerTimelineTest -j4` EXIT=0 (`build-1-red.log`)
- RED run: `./ArrangerTimelineTest reversingASampleIsOneUndoStep` EXIT=1 (`test-1-red.log`)
- GREEN build: `cmake --build build --target zene ArrangerTimelineTest -j4` EXIT=0 (`build-2-green.log`)
- GREEN run: `./ArrangerTimelineTest reversingASampleIsOneUndoStep` EXIT=0 (`test-2-green.log`)
- Full family: `ctest -R ArrangerTimelineTest --output-on-failure` (from `build/tests`) EXIT=0 (`test-3-full-green.log`)
- Siblings: `ctest -R 'SampleClipWindowTest|SampleClipContextMenuTest' --output-on-failure` EXIT=0 (`test-7-siblings.log`)
- 4b revert/apply cycle: EXIT codes as in the 4b paragraph (`build-11-red2.log`, `test-13-red2.log`, `build-12-green2.log`, `test-14-green2.log`, `test-15-full.log`)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check-1.log`)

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
  product file and the three test files; no new product file, so
  `tests/fork-sources.txt` is unchanged. Gates pass (above).

## Self-check

- **RED/GREEN exit codes**: proven twice (first run and the 4b revert cycle).
  Without the product change the regression fails: `./ArrangerTimelineTest
  reversingASampleIsOneUndoStep` EXIT=1, `FAIL! ... Actual (journal->undoDepth()):
  0, Expected (1)` (`test-1-red.log`, `test-13-red2.log`). With it: EXIT=0, PASS
  (`test-2-green.log`, `test-14-green2.log`); full family `ctest -R
  ArrangerTimelineTest` EXIT=0 (`test-15-full.log`). Revert/re-apply commands
  and exits are in the Regression section above.
- **Deterministic**: the test drives `view->reverseSample()` synchronously in
  the GUI fixture; the sample is a fixed ramp vector built in the test, the
  lengths/offsets are fixed ticks, and undo/redo are called on the journal
  directly. No sleeps, no wall clock, no threads, no timing seams needed.
- **At the cause, siblings checked**: the single missing checkpoint was added in
  `SampleClipView::reverseSample()` itself (the one caller of that slot is the
  "Reverse sample" context-menu action, `SampleClipView.cpp:127-132`). The
  other `setReversed` writers are the load/restore path
  (`SampleClip.cpp:1239`, reset-on-absence inverse) and the source-swap carry-over
  (`SampleClip.cpp:489`, under the changes guard) — neither is a user menu action,
  and both stay consistent. The view cache invalidation and `wasReversed()`
  emission are unchanged and still fire on the edit and on an undo restore.
- **No collateral damage**: no saved-format change — the checkpoint reuses the
  existing `off` and `reversed` attributes, so old projects load byte-identically
  and a checkpoint of an unedited clip serialises as before. No new limit or
  check was added. `SampleClipWindowTest` and `SampleClipContextMenuTest` still
  pass (EXIT=0, `test-7-siblings.log`); no control command was added, so the
  ControlCommandsSnapshot canary is untouched; GUI thread only, nothing new on
  the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE**: not applicable — verdict is FIXED (REAL
  bug, evidence above).

## Other findings

- The main-window `window.screenshot` under offscreen shows the arranger with the
  sample track row but the clip itself not painted (the view's own grab does show
  it); left alone as outside this finding.
