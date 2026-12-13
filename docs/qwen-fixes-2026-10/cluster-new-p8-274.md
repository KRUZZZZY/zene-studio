FIXED

# new-p8-274: Relative automation may use the previous run's automated value as its base

## Verdict evidence (REAL, reproduced, then fixed)

The finding is real. Before the fix:

- `include/AutomatableModel.h` (pre-fix `trimBase()`): on the first query of a transport run it captured `value<float>()` — the model's currently shown value, with no distinction between a value a person set and a value automation wrote.
- The only caller is `applyRelativeClips()` in `src/core/TrackContainer.cpp:485` (`model->trimBase(run)` when no absolute clip set the model this tick).
- A run's automated result stays in the model: Song's apply pass writes it with the automated flag (`src/core/Song.cpp:909`, `model->setValue(..., true)`), and `Song::stop()` only restores controller use (`src/core/Song.cpp:1342`), never the pre-run value. So manual 50 + trim 15 leaves 65 shown, and the next run captured 65 and produced 80.

Reproduction (integration form, since removed for the file-length ratchet, logs kept): a relative-only clip (+15) over a manual 50 read 65 in run 1, the model's value was then written 65 with `isAutomated=true` as Song's apply pass does, a new transport run read **80** instead of 65 (`test-1.log`: `Actual (replayRun): 80`, `Expected (65.f): 65`, EXIT=8; all 21 other tests in that binary passed).

## Fix (at the cause, in `AutomatableModel`)

The model now keeps a stable manual base, separate from its shown value:

- `include/AutomatableModel.h:617` — new `std::atomic<float> m_manualValue` (relaxed, same pattern as the existing `m_trimOffset` atomic; written under the model change guard, read on the audio thread).
- `src/core/AutomatableModel.cpp:160` — constructor seeds it with the initial fitted value, so a fresh model's base matches its shown value exactly as before.
- `src/core/AutomatableModel.cpp:544` / `:551` — `setValueInternal()` takes the existing `isAutomated` flag from `setValue()` and updates the manual base only for non-automated writes, for the model and every linked model (`setValue()` at `:496` passes the flag through the link loop). A manual write of the value already shown (the equal-value early return, `:508`) also adopts that value as manual for the model and its links — otherwise a person setting exactly the automated leftover could never re-base.
- `src/core/AutomatableModel.cpp:726` — `linkToModel()` adoption: linking copies the source's shown value into this model, so the source's whole ring adopts that shown value (fitted per model) as its manual base too; linked models cannot disagree about the trim base when the source's shown value came from an automated run. (The first version of this fix updated only the source model itself, leaving its already-linked peers on the old manual base — a third model linking into an already-linked pair then disagreed with its ring, `peer.trimBase(13)` = 10 instead of 30; the merged-ring walk at `:735` closes that, see the follow-up verification below.)
- `include/AutomatableModel.h:500` — `trimBase(run)` now captures the manual base instead of the shown value, kept for the run as before. Two deliberate exceptions, both preserving prior behaviour:
  - A model live-driven by a controller (own or linked, same test `value()` uses) still captures `value<float>()` at the run's first reach, because controller moves never pass through `setValue()` — their live value is the manual base.
  - Run 0 (stopped / export) re-reads a manual-sourced base on every query instead of keeping the first capture forever; automated writes never change the manual base, so re-reading mid-export cannot drift, and a manual move while stopped is no longer masked by a stale capture. A controller-sourced run-0 base stays cached for the export, as before.

Realtime/undo/commands: no new allocation, lock, log or wait on the audio thread (one relaxed atomic store on non-automated writes, one relaxed load in `trimBase()`); journaling and undo untouched (`setValue()`'s checkpoint logic is unchanged and the early-return adoption creates no checkpoint, exactly as the early return did before); no control commands added; sample-accurate ramps are untouched (they never called `trimBase()`).

Saved data: no serialised format change. `loadSettings()`/`setInitValue()`/`reset()` write through non-automated `setValue()`, so a loaded model's manual base is its loaded value — the same value the old capture would have taken at its first run. A project saved after a stop still saves the shown (last automated) value, exactly as it always did for absolute automation; reloading treats it as manual, also as before.
 
## Regression tests

In `tests/src/core/AutomatableModelTest.cpp` (the unit for the changed function; an identical end-to-end version of this scenario was first written in `AutomationLanesTest`, where it reproduced 80 vs 65, then moved because that file's addition crossed the 500-code-line ratchet — `gates-1.log`):

- `trimBaseIgnoresAutomatedWritesFromPreviousRuns()` — manual 50 captures 50; automated write to 65 leaves the next run's base at 50; a manual move to 70 becomes the next base; a manual write equal to the automated leftover (85) adopts it; a manual move inside a run does not re-base that run but does the next; run 0 re-reads manual and ignores automated writes.
- `trimBaseAgreesAcrossLinkedModels()` — linking adopts the source's shown 30 as both models' base even though 30 arrived by an automated write; an automated write through the link leaves both bases at 30; a manual write through the link moves both to 40. A third model linking into an already-linked pair whose shown 30 came from automation adopts 30 as the base of the whole merged ring (all three models' `trimBase(13)` = 30).

Both are deterministic: explicit run tokens passed to `trimBase()` and explicit `setValue(..., isAutomated)` writes — no wall clock, sleeps, threads or transport-state races.

## Commands and EXIT codes (logs in the run log folder)

RED (test written first, no product change):

- `cmake --build build --target tripleoscillator AutomationLanesTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomationLanesTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) → EXIT=8 (replayRun 80 ≠ 65; the only failure in the binary)

GREEN (unit tests in their final home, fix applied):

- `cmake --build build --target AutomatableModelTest -j4 > logs/build-6.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-6.log 2>&1; echo EXIT=$?` → EXIT=0

4b proof (final test file):

- `git diff -- include/AutomatableModel.h src/core/AutomatableModel.cpp > logs/fix.patch && git apply -R logs/fix.patch; echo EXIT=$?` → EXIT=0
- `cmake --build build --target AutomatableModelTest -j4 > logs/build-7-red-without-fix.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-7-red-without-fix.log 2>&1; echo EXIT=$?` → EXIT=8 (`trimBase(2)` Actual 65 ≠ Expected 50; `source.trimBase(11)` Actual 55 ≠ Expected 30)
- `git apply logs/fix.patch; echo EXIT=$?` → EXIT=0
- `cmake --build build --target zene AutomatableModelTest AutomationLanesTest -j4 > logs/build-8-green-with-fix.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-8-green-with-fix.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomationLanesTest --output-on-failure > logs/test-8b-lanes-green.log 2>&1; echo EXIT=$?` → EXIT=0

Sibling suites (header change rebuilt every target that includes it; each `ctest -R "^<name>$"` from `build/tests` → EXIT=0):

- `AutomationPreFirstValueTest` (`logs/test-9-AutomationPreFirstValueTest.log`) — covers the pre-first relative trim reading (base = initial/manual value, unchanged)
- `AutomationModesTest` (`logs/test-9-AutomationModesTest.log`)
- `AutomationRenderLockTest` (`logs/test-9-AutomationRenderLockTest.log`)
- `W3EngineTest` (`logs/test-9-W3EngineTest.log`)
- `AutomationLanesTest` is in the 4b green run above.

Gates:

- First run `python3 .../qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` → EXIT=1, sole FAIL was `file-length` on the removed lane-test placement (`tests/src/core/AutomationLanesTest.cpp (521)` code lines); the test was moved to `AutomatableModelTest.cpp` unchanged in substance.
- Re-run `python3 .../qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?` → EXIT=0, full table PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

Follow-up verification (this session; the merged-ring adoption in `linkToModel()` above — test written first, product change not yet applied):

- `cmake --build build --target AutomatableModelTest -j4 > logs/build-10-red-ring.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-10-red-ring.log 2>&1; echo EXIT=$?` (from `build/tests`) → EXIT=8 (`peer.trimBase(13)` Actual 10 ≠ Expected 30; the only failure)
- after the ring walk: `cmake --build build --target AutomatableModelTest -j4 > logs/build-11-green-ring.log 2>&1; echo EXIT=$?` → EXIT=0; `ctest -R AutomatableModelTest --output-on-failure > logs/test-11-green-ring.log 2>&1; echo EXIT=$?` → EXIT=0

4b re-proof against the pre-fix parent (full product diff, both fixes):

- `git diff be86a89e2f -- include/AutomatableModel.h src/core/AutomatableModel.cpp > logs/fix.patch; echo EXIT=$?` → EXIT=0; `git apply -R logs/fix.patch; echo EXIT=$?` → EXIT=0
- `cmake --build build --target AutomatableModelTest -j4 > logs/build-12-red-without-fix.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-12-red-without-fix.log 2>&1; echo EXIT=$?` → EXIT=8 (`model.trimBase(2)` Actual 65 ≠ Expected 50; `source.trimBase(11)` Actual 55 ≠ Expected 30)
- `git apply logs/fix.patch; echo EXIT=$?` → EXIT=0
- `cmake --build build --target zene AutomatableModelTest AutomationLanesTest -j4 > logs/build-13-green-with-fix.log 2>&1; echo EXIT=$?` → EXIT=0
- `ctest -R AutomatableModelTest --output-on-failure > logs/test-13-green-with-fix.log 2>&1; echo EXIT=$?` → EXIT=0; `ctest -R AutomationLanesTest --output-on-failure > logs/test-13b-lanes-green.log 2>&1; echo EXIT=$?` → EXIT=0
- `cmake --build build --target AutomationPreFirstValueTest AutomationModesTest AutomationRenderLockTest W3EngineTest -j4 > logs/build-14-siblings.log 2>&1; echo EXIT=$?` → EXIT=0; each `ctest -R "^<name>$"` from `build/tests` → EXIT=0 (`logs/test-14-AutomationPreFirstValueTest.log`, `logs/test-14-AutomationModesTest.log`, `logs/test-14-AutomationRenderLockTest.log`, `logs/test-14-W3EngineTest.log`)
- `python3 .../qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1; echo EXIT=$?` → EXIT=0, RESULT: PASS (full table)

## Self-check

- ? The regression test FAILS with the product change reverted and PASSES with it (exit codes). Yes — 4b above: without the fix `ctest -R AutomatableModelTest` EXIT=8 with `trimBase(2)` = 65 ≠ 50 (and linked `trimBase(11)` = 55 ≠ 30); with the fix EXIT=0. The linked-ring scenario additionally failed with only the ring hunk missing (`peer.trimBase(13)` = 10 ≠ 30, EXIT=8, `logs/test-10-red-ring.log`) and passes with it (EXIT=0). The same scenario end-to-end through a relative clip also failed before (80 ≠ 65, EXIT=8) and passed after (EXIT=0) in `AutomationLanesTest` before the test moved files for the line ratchet.
- ? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses). Yes — `trimBase()` takes the run token as an argument, so the test injects run tokens 0–5/11/12 directly and drives writes with explicit `setValue(value, isAutomated)` calls mirroring Song's apply pass (`src/core/Song.cpp:909`). No clocks, threads, sleeps or transport state.
- ? The fix is at the cause and complete: every caller and sibling checked. Yes — sole caller of `trimBase()` is `applyRelativeClips()` (`src/core/TrackContainer.cpp:485`, reached from `collectAutomatedValues` at `:623`); sample-accurate ramps never read it. Writes into the model were inventoried: construction, `setValue()` (manual and the automated flag from Song's apply pass and `ModulationLayer`'s `writeModulationBase`, which also passes `isAutomated=true` and therefore correctly does not move the manual base), `setInitValue()`/`reset()`/`loadSettings()` (all non-automated, correctly become manual), `linkToModel()` (adoption over the whole merged ring at `src/core/AutomatableModel.cpp:735`, per-model fitted), and controller values (live-read exception in `trimBase()`). Modulation bases are captured/restored by their own layer logic and its writes use the automated flag, so they keep not polluting the manual base.
- ? No collateral damage: old projects and saved data still load as before; any added limit does not hit legitimate callers. Yes — no format or limit added; loads set the manual base from the loaded value through the existing non-automated paths; the shown value after a stop is unchanged (65 stays shown, as with absolute automation) — only the next run's trim base no longer re-reads it. The full sibling suites above pass.
- ? If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract showing it. Not applicable — verdict is FIXED (REAL), backed by the RED evidence above (replay 80 ≠ 65 end-to-end; `trimBase(2)` 65 ≠ 50 at unit level, both without the fix).

## Other findings

None. (Local TSan does not run on this box; the cross-thread reasoning is: the manual base is a relaxed atomic in the same pattern as `m_trimOffset`, written under the model change guard and read lock-free in `trimBase()`; `m_trimBase`/`m_trimRun` keep their pre-existing access pattern.)
