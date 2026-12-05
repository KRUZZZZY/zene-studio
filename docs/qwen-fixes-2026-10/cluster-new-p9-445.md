FIXED

# cluster new-p9-445 — a clip can be destroyed while the step recorder retains its pointer

Verdict: REAL (at the `StepRecorder` level named by the finding), fixed in the recorder itself.

## Evidence for the verdict

Before the fix:

- `include/StepRecorder.h:101` held `MidiClip* m_midiClip;` — an unowned raw pointer.
- `src/core/StepRecorder.cpp` `applyStep()` dereferenced it unconditionally
  (`m_midiClip->addJournalCheckPoint()`, `addNote`, `rearrangeAllNotes`, `updateLength`,
  `dataChanged`) with no null or lifetime check; that was the only dereference site.
- `StepRecorder::setCurrentMidiClip()` (old `src/core/StepRecorder.cpp:290-298`) only
  assigned the pointer (dismissing a pending step when the clip changed). It connected
  nothing, so nothing in the recorder cleared the pointer when the clip died.

The integrated GUI path was partially mitigated by the piano roll, which is why this
needed checking rather than assuming: `src/gui/editors/PianoRoll.cpp:921` connects
`MidiClip::destroyedMidiClip` to `PianoRoll::hideMidiClip`, `:941-946` makes that call
`setCurrentMidiClip(nullptr)`, and `:866-877` stops the recorder and calls
`m_stepRecorder.setCurrentMidiClip(nullptr)`. `PianoRoll::startRecordNote`
(`:4518`, `:4547-4550`) and `finishRecordNote` (`:4559`, `:4621-4624`) also gate on
`hasValidMidiClip()` before reaching the recorder. But that defence lives entirely in
the piano roll's side channel: the recorder's own public `setCurrentMidiClip` contract
retained a dangling pointer after clip destruction (proven deterministically by the
RED test below, which drives the recorder exactly as the pre-existing recorder tests in
the same file already do), and a piano-roll-cleared (null) clip would have been
dereferenced by `applyStep()` if a step completed. `MidiClip::~MidiClip` emits the
signal first (`src/tracks/MidiClip.cpp:76-78`, declared `include/MidiClip.h:175`), so
the recorder can now subscribe itself.

## Fix

- `include/StepRecorder.h:72` — declare the `onMidiClipDestroyed(MidiClip*)` slot.
- `src/core/StepRecorder.cpp:298-320` — `setCurrentMidiClip()`: re-setting the same
  clip is a no-op (as before, and now also avoids a duplicate connection); when the
  clip changes, disconnect the recorder from the old clip's `destroyedMidiClip` and
  dismiss the pending step (unchanged behaviour), then connect to the new clip.
- `src/core/StepRecorder.cpp:322-332` — `onMidiClipDestroyed()`: null the recorder's
  clip pointer, stop step recording, and dismiss the pending step.
- `src/core/StepRecorder.cpp:249-255` — `applyStep()`: if there is no clip (none set,
  or destroyed/cleared), dismiss the step and return instead of dereferencing it.

Callers/siblings checked: the only product caller of `StepRecorder::setCurrentMidiClip`
is `src/gui/editors/PianoRoll.cpp:877` (fff grep `setCurrentMidiClip`), and its
behaviour is preserved — clip switch still dismisses a pending step, same-clip re-set
still does nothing (now also without duplicating the new connection). Ordering on clip
destruction stays consistent: the recorder connects at
`PianoRoll.cpp:877`'s call, before the piano roll connects its own
`destroyedMidiClip` slot at `:921`, so on destruction the recorder slot runs first,
clears/stops/dismisses, and the piano roll's subsequent
`setCurrentMidiClip(nullptr)` then finds the recorder already null. `notePressed` /
`noteReleased` / key / step-movement paths never dereferenced the clip; `applyStep()`
was the sole site and is now guarded. No other product file sets the recorder's clip.

Realtime/undo: `StepRecorder` is a GUI-thread `QObject` driven by
`PianoRoll` slots; the new connect/disconnect/slot run on clip assignment/destruction
on that thread, not per audio period — nothing new allocates, locks, waits or logs on
the audio thread. No control commands were added. Undo stays one honest step: an
applied step still takes exactly the one existing `addJournalCheckPoint()` in
`applyStep()`; a step dismissed because its clip died was never applied and creates no
undo step. All recorder entry points are GUI-thread and the destruction signal is
emitted synchronously by the clip destructor, so no new race is introduced (local
TSan does not run on this box, per the run brief).

## Regression tests

In the existing recorder-lifetime test file `tests/src/gui/PianoRollBenchmarkTest.cpp`
(it already drives `StepRecorder` directly and carries the pending-note lifetime
regressions; no new test file, so no `tests/fork-sources.txt` change):

- `completingStepAfterClipDestroyedIsSafe` (`:235`) — recorder given a clip directly
  (bypassing `PianoRoll::setCurrentMidiClip`/`hideMidiClip`, isolating the recorder's
  own handling), a 192-tick step pressed, then the owning track deleted (destroying
  the clip, as arranger delete/undo would). Asserts the recorder's clip is null, the
  pending step is dismissed/empty, releasing the held note is safe, and completing a
  fresh step with no clip is safe.
- `completingStepAddsNoteToLiveClip` (`:269`) — normal path unchanged: press/release
  on a live clip adds exactly one note (key 60, length 192); switching clip mid-step
  dismisses the pending step; press/release then adds to the new clip only.

Deterministic: no sleeps, wall-clock or races. The seam is the recorder's direct API
plus synchronous track deletion (the clip destructor emits `destroyedMidiClip`
synchronously on the same thread); step length (192) and keys (60/62/64/65) are fixed
injected values, and `noteReleased` applies synchronously when all notes are released,
so the 70 ms released-note timer is never waited on.

## Commands and EXIT codes (all output in the run log folder)

RED (tests added, no product change):

- `cmake --build build --target PianoRollBenchmarkTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` → EXIT=0
- `QT_QPA_PLATFORM=offscreen ./PianoRollBenchmarkTest completingStepAfterClipDestroyedIsSafe > .../logs/test-1-red.log 2>&1; echo EXIT=$?` (run from `build/tests`) → EXIT=1,
  `FAIL! ... 'recorder.m_midiClip == nullptr' returned FALSE` at
  `PianoRollBenchmarkTest.cpp(252)` — the recorder retained the destroyed clip.
- Same run for `completingStepAddsNoteToLiveClip` (pre-fix) → EXIT=0
  (`.../logs/test-1-red-normal.log`), confirming the normal path already worked.

GREEN (with the fix):

- `cmake --build build --target PianoRollBenchmarkTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` → EXIT=0
- `./PianoRollBenchmarkTest completingStepAfterClipDestroyedIsSafe completingStepAddsNoteToLiveClip > .../logs/test-2-green.log 2>&1; echo EXIT=$?` → EXIT=0 (4 passed, 0 failed)
- `ctest -R PianoRollBenchmarkTest --output-on-failure > .../logs/test-3-ctest.log 2>&1; echo EXIT=$?` (from `build/tests`) → EXIT=0, 1/1 passed
- `cmake --build build --target zene -j4 > .../logs/build-3-zene.log 2>&1; echo EXIT=$?` → EXIT=0 (header changed; every includer rebuilt via the library/test/zene targets)

Proof the test catches the bug (procedure 4b):

- `git diff -- include/StepRecorder.h src/core/StepRecorder.cpp > .../logs/fix.patch; echo EXIT=$?` → EXIT=0
- `git apply -R .../logs/fix.patch; echo EXIT=$?` → EXIT=0
- rebuild (`.../logs/build-4-reverted.log`) → EXIT=0; reverted test run
  (`.../logs/test-4-reverted.log`) → EXIT=1, same FAIL at `PianoRollBenchmarkTest.cpp(252)`
- `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` → APPLY_EXIT=0
- rebuild (`.../logs/build-5-reapplied.log`) → EXIT=0; reapplied test run
  (`.../logs/test-5-reapplied.log`) → EXIT=0

Final state re-checks:

- `ctest -R PianoRollBenchmarkTest --output-on-failure > .../logs/test-6-final-ctest.log 2>&1; echo EXIT=$?` → EXIT=0
- `cmake --build build --target StepRecorderWidgetTest -j4 > .../logs/build-6-widget.log 2>&1; echo EXIT=$?` → EXIT=0;
  `ctest -R StepRecorderWidgetTest --output-on-failure > .../logs/test-7-widget.log 2>&1; echo EXIT=$?` → EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` → EXIT=0, RESULT: PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS).
- Registration: entries for `include/StepRecorder.h`, `src/core/StepRecorder.cpp` and
  `tests/src/gui/PianoRollBenchmarkTest.cpp` added to `tests/upstream-modifications.txt`
  (same commit; file ends with a newline). No new product file, so no
  `tests/fork-sources.txt` entry.
- `python3 .../submit_check.py <worktree> new-p9-445` was run before the report/commit
  existed → EXIT=1 with only the expected missing-commit/report/clean-tree items and
  the ASK list answered below; the final rerun after committing is recorded in
  `.../logs/submit-check-final.log` and `proof.json` (this report is committed before
  that rerun, so its exit code is not claimed here).

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it:
  Yes — 4b above: reverted run EXIT=1 (`'recorder.m_midiClip == nullptr' returned
  FALSE`, `PianoRollBenchmarkTest.cpp(252)`), reapplied run EXIT=0; also the original
  RED run before any product change EXIT=1 and GREEN run EXIT=0.
- The test is deterministic (no wall-clock timing, sleeps or races): Yes — fixed
  step length/keys injected through the direct recorder API; clip destruction is a
  synchronous `delete track` whose destructor emits `destroyedMidiClip` on the same
  thread; step completion is synchronous in `noteReleased`. No timing seam is used or
  needed.
- The fix is at the cause and complete (every caller and sibling checked): Yes — the
  cause was the recorder retaining an unowned pointer with no invalidation and an
  unguarded dereference in `applyStep()`. Checked every `setCurrentMidiClip` caller
  (only `PianoRoll.cpp:877`), every `m_midiClip` dereference (only `applyStep()`),
  the piano roll's own destruction chain (`PianoRoll.cpp:866-877,921,941-946`) and its
  recording guards (`:4518,4559`), and the same-clip re-set path (now an explicit
  no-op, so no duplicate connection). The recorder-outside-piano-roll and null-clip
  cases are both covered by the new tests.
- No collateral damage: Yes — no project/save format code is touched
  (`StepRecorder` holds no persisted state), no limit or check was added that could
  reject legitimate callers, and the live-clip path is proven unchanged by
  `completingStepAddsNoteToLiveClip` (note added with key/length intact, mid-step
  clip switch still dismisses) plus the full `PianoRollBenchmarkTest` family passing.
- If the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code/contract that shows it:
  Not applicable — verdict is FIXED (REAL). The piano-roll mitigation cited above
  explains why the integrated GUI usually did not crash, but it did not make the
  recorder's own pointer lifetime-safe, which the RED test demonstrated.
- Realtime/undo/commands: covered above — GUI-thread only, no audio-thread
  allocation/lock/log, no control commands added, undo unchanged (one existing
  journal checkpoint per applied step; never-applied dismissed steps add none).

## Other findings

- None. (The piano roll's destruction handling at `PianoRoll.cpp:921,941-946` is
  correct and now redundant-but-consistent with the recorder's own slot; no change
  was needed there.)
