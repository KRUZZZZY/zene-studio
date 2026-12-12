FIXED

# Cluster new-p23-69: `journalTrackMove` records a step for an out-of-range index

**Verdict: FIXED.** `control::journalTrackMove()` refused a negative index and accepted everything
above it, so a call with `toIndex >= track count` pushed a structural undo step whose replay asks
`moveTrackToIndex()` for an index that sibling refuses. The step could never do its work, yet it sat
on the undo stack: the next `control.undo` consumed it and took back no edit at all. Both indices are
now held to the song's track list, the rule `moveTrackToIndex()` already applies.

## Evidence that the defect was REAL

* `src/core/ControlStructuralSupport.cpp:241-254` (before this change): the only index checks were
  `fromIndex < 0 || toIndex < 0`. Nothing compared either index with the container's size, so
  `journalTrackMove(track, from, count)` reached `addStructuralUndoStep()` and pushed a step.
* `src/core/ControlStructuralSupport.cpp:223-239` (`moveTrackToIndex`, unchanged): `:227-228`
  refuse `index >= count` outright. Both closures the recorded step installs (`:259-264`) go through
  it, so for a past-the-end index BOTH the undo and the redo answer `false` and the container is not
  touched. The recorded pair therefore claims a reorder the engine cannot make.
* `src/core/ControlReversibility.cpp:170-177` (`addStructuralUndoStep`): returns true and calls
  `ProjectJournal::addJournalStructure()` whenever the journal is journalling, so the no-op step is
  really pushed (`undoDepth()` + 1, `topStepSerial()` moved). A step with no effect above the last
  real edit is what the reorder's "ONE honest step" rule exists to prevent
  (`src/core/ControlCommandsStructure.cpp:37-43`).
* The regression test reproduces it: with the product change reverted, the step IS recorded
  (`test-4.log`, exit 1, the assertion on `journalTrackMove(track, from, count)` returning true).

### The finding's harm sentence, corrected

The finding says "the command can report a successful reorder that never moves the track". The
command half is not reachable today, and the code says so:

* `src/core/ControlCommandsStructure.cpp:108-119`: `track.move` refuses `to < 0 || to >= count`
  before it calls `journalTrackMove()` (`:128`), so the command never passes an out-of-range index.
* `src/core/TrackContainer.cpp:386-391`: the product's own drag/arrow reorder records at the
  container, and `src/gui/editors/TrackContainerView.cpp:250-251` bounds `indexTo` to
  `[0, m_trackViews.size())` before it calls `TrackContainer::moveTrack()`.

So no shipped path reaches the helper with a bad index. What is still real is the helper's own
exported contract (`include/ControlStructuralSupport.h:140-148`): it answers "recorded" for an
inverse that is provably a no-op, and leaves a dead step in the undo history. That is the same class
of lie this file was repaired for in cluster new-p14-81 (unrecorded step reported as recorded), one
branch earlier, and the sibling in the same file already refuses the index. The fix closes it at the
recording site.

## Fix (at the cause)

* `src/core/ControlStructuralSupport.cpp:246-254`: after the existing null/negative guard, both
  indices are compared with `song->tracks().size()`; an index the song does not have answers
  `false` and records nothing. No other behaviour changes: the step is still recorded, still one
  `addStructuralUndoStep`, still payload 0.
* `include/ControlStructuralSupport.h:140-147`: the declared contract now names that refusal, so the
  header and the definition say the same thing.

## Regression test

`tests/src/core/UndoHonestyStateTest.cpp:443-501`, slot
`aTrackMoveOutsideTheContainerIsNotRecorded()` — the existing home of the journal-honesty
regressions (`aRemovalThatRecordedNoStepIsNotReportedAsReversible`,
`aRackRemovalThatRecordedNoStepIsNotReportedAsReversible`).

What it drives, in order:

1. **Premise**: `moveTrackToIndex(track, count)` answers false, so the replay of a past-the-end index
   is the sibling's refusal (this is the harm, stated in code).
2. **Failure path**: `journalTrackMove(track, from, count)` and `journalTrackMove(track, count, 0)`
   both answer false and `journal->undoDepth()` does not move — no step for an index the song does
   not have, in either direction.
3. **Normal path**: `journalTrackMove(track, from, 0)` still answers true, the depth grows by exactly
   ONE, the move lands, and `control.undo` (`REV_UNDO_OR_FAIL`) puts the track back at `from` —
   the guard did not swallow a legitimate reorder.
4. **Reconfiguration/exhaustion**: not applicable to this helper — it captures no document and has no
   snapshot bound (payload 0), so the only refusals are the two it already had plus this one.
5. **Audio thread**: the helper is UI/control thread only (it takes the engine's model-change mutex
   through `TrackContainer::moveTrack`); the change adds no allocation, lock, wait, log or signal to
   any render path.

Deterministic: no clock, no sleep, no race. The fixture is three `revtest::addTrack()` calls and the
journal's own `undoDepth()`/`topStepSerial()` counters; the undo is driven by the `control.undo`
command, never by a timer.

## Commands and exit codes (all logs in `~/.config/kads/zene/state/runs/new-p23-69.r1/logs`)

RED (test written, product unchanged):

```
$ cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-69/build --target UndoHonestyStateTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R UndoHonestyStateTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?
EXIT=8        # FAIL: ... 'aTrackMoveOutsideTheContainerIsNotRecorded()' returned FALSE
```

GREEN (fix applied):

```
$ cmake --build build --target UndoHonestyStateTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R UndoHonestyStateTest --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./UndoHonestyStateTest aTrackMoveOutsideTheContainerIsNotRecorded > logs/test-3.log 2>&1; echo EXIT=$?
EXIT=0        # PASS : UndoHonestyStateTest::aTrackMoveOutsideTheContainerIsNotRecorded()
```

Step 4b (no product change, then the change restored):

```
$ git diff -- src/core/ControlStructuralSupport.cpp include/ControlStructuralSupport.h > logs/fix.patch
EXIT=0
$ git apply -R logs/fix.patch
EXIT=0
$ cmake --build build --target UndoHonestyStateTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./UndoHonestyStateTest aTrackMoveOutsideTheContainerIsNotRecorded > logs/test-4.log 2>&1; echo EXIT=$?
EXIT=1        # FAIL: journalTrackMove recorded a step for a destination past the last track (new-p23-69)
$ git apply logs/fix.patch
EXIT=0
$ cmake --build build --target UndoHonestyStateTest -j4 > logs/build-4.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ./UndoHonestyStateTest aTrackMoveOutsideTheContainerIsNotRecorded > logs/test-5.log 2>&1; echo EXIT=$?
EXIT=0        # PASS
```

Header dependants rebuilt and the family run (the header changed, so every target that includes it
was rebuilt: `zene` plus the five test binaries that include `ControlStructuralSupport.h` and the
reorder commands):

```
$ cmake --build build --target zene UndoHonestyTest ScriptDawRemovalUndoTest AutomationLaneChildrenTest HybridTrackRoundTripTest ControlArmReversibilityTest -j4 > logs/build-5.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R "UndoHonesty|ScriptDawRemovalUndo|AutomationLaneChildren|HybridTrackRoundTrip|ControlArmReversibility" --output-on-failure > logs/test-6.log 2>&1; echo EXIT=$?
EXIT=0        # 6/6 passed (ControlArmReversibilityTest, AutomationLaneChildrenTest,
              # HybridTrackRoundTripTest, UndoHonestyTest, UndoHonestyStateTest, ScriptDawRemovalUndoTest)
$ cmake --build build --target UndoHonestyStateTest -j4 > logs/build-6.log 2>&1; echo EXIT=$?
EXIT=0
$ cd build/tests && ctest -R UndoHonestyStateTest --output-on-failure > logs/test-7.log 2>&1; echo EXIT=$?
EXIT=0        # final source state
```

Gates:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?
EXIT=0
```

```
feature-check kads-new-p23-69 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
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

Registration: no list change is needed. All three files are fork-NEW and already registered —
`include/ControlStructuralSupport.h` (`tests/fork-sources.txt:1168`),
`src/core/ControlStructuralSupport.cpp` (`:2098`), `tests/src/core/UndoHonestyStateTest.cpp`
(`:3130`). The `fork-sources` and `all-sources-reproduce` rows above are the proof.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (`git apply -R logs/fix.patch`, EXIT=0) → `test-4.log`, exit 1, FAIL on
  `!control::journalTrackMove(track, from, count)`. Restored (`git apply logs/fix.patch`, EXIT=0) →
  `test-5.log`, exit 0, PASS. Both rebuilt first (build-3.log EXIT=0, build-4.log EXIT=0).
* **Deterministic.** No wall-clock, sleeps or races: the fixture is three `revtest::addTrack()`
  commands, the observation is `ProjectJournal::undoDepth()` and `control::trackIndexIn()`, and the
  replay is driven by the `control.undo` command. Nothing waits on the audio engine, which is
  stopped in `initTestCase()` (`Engine::audioEngine()->audioDev()->stopProcessing()`).
* **At the cause and complete — callers and siblings checked.** Callers of `journalTrackMove`:
  `src/core/ControlCommandsStructure.cpp:128` (`track.move`, which validates the index itself at
  `:108-119` and whose behaviour therefore does not change) and `src/core/TrackContainer.cpp:390`
  (the product's drag/arrow path, bounded at `TrackContainerView.cpp:250-251`); neither can pass an
  out-of-range index, so neither is rejected more often than before. Siblings in the same file:
  `moveTrackToIndex` (`:223-239`) is the contract this now matches; `journalTrackRemoval`
  (`:268-...`) and `journalTrackRemovalWithLanes` derive their index from `trackIndexIn()` and
  refuse `-1`, so they cannot record a foreign index; `journalRemovalDocument` / the effect helpers
  index an effect CHAIN, not the song, and were not touched. `track.move`'s own schema and
  transaction payload are unchanged — no control command was added or altered, so the
  `ControlCommandsSnapshot` canary is untouched.
* **No collateral damage.** No save/load format, project file, or default was touched; no limit was
  added to any other caller (the only new refusal is an index the song does not have, which is
  exactly the index the replay refuses). Old projects load as before — the code path is the same for
  every in-range call, and `UndoHonestyTest`, `ScriptDawRemovalUndoTest`,
  `AutomationLaneChildrenTest`, `HybridTrackRoundTripTest` and `ControlArmReversibilityTest` all
  pass (`test-6.log`, exit 0). Reorder replay after a REMOVAL (a stale `toIndex` recorded before the
  list shrank) is unchanged: that replay still calls `moveTrackToIndex()`, which declines it
  gracefully; the new check only stops the dead step from being recorded in the first place.
* **ALREADY-FIXED / FALSE-POSITIVE clause.** Not used: the verdict is FIXED, and the evidence for
  the pre-fix behaviour is the RED run above (`test-4.log`, exit 1) against the unmodified product
  files.

## Completion check

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-69 > logs/submit-1.log 2>&1; echo EXIT=$?
EXIT=0
```

```
PRE-SUBMIT CHECK for new-p23-69
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p23-69.md
  PASS  tests added or changed - tests/src/core/UndoHonestyStateTest.cpp
  PASS  gates (feature_check.py)
...
RESULT: PASS - submit
```

Every ASK item it prints is answered in the Self-check section above (the fifth is answered as
not-applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE).

## Other findings (not fixed here)

* `src/core/TrackContainer.cpp:397-398`: `m_tracks.insert(m_tracks.begin() + indexTo, track)` is
  undefined behaviour for `indexTo > m_tracks.size()` after the erase, and `indexTo == size()` is
  not reachable through a caller today (both callers are bounded). This is the documented
  `docs/TRACK-FOLDER-DESIGN.md:104` hazard, not this finding.
* `src/core/ControlCommandsStructure.cpp:122-137`: `track.move` pushes the recorded step BEFORE
  `moveTrackToIndex()`, so a reorder the engine then refuses leaves a step behind (the comment there
  argues the opposite). Unreachable while both indices are validated, but it is the same class of
  dead step this cluster repaired.
* `tests/src/core/UndoHonestyStateTest.cpp` contains three pre-existing `QSKIP`s for the
  "no loadable built-in instrument" build; they were not added or altered by this change.
