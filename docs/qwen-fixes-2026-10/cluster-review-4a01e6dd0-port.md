ALREADY-FIXED

review-4a01e6dd0-port: "Nonmutating outer dispatch suppresses a mutating child transaction" (`src/core/ControlRegistry.cpp`).

## What the finding says and what the tree does

The finding says the recording guard suppresses a nested record whenever ANY outer dispatch is running, so a
mutating child of a **not-mutating** wrapper (`range.consolidate` → `clip.consolidate`) loses its inverse and its
provenance change. That guard (`recordsItsOwnStep(mutating, changed, m_depth)`, i.e. "record only at depth zero") is
not in this tree. On this branch the rule keys on MUTATION ownership, not dispatch depth, and the wrapper case has a
dedicated path that holds the child's record and writes it once the wrapper's journal step is known.

Both commits that changed this are ancestors of this branch's HEAD (verified this session:
`git merge-base --is-ancestor 019544a326 HEAD` -> EXIT=0, `git merge-base --is-ancestor 46e1c56e2d HEAD` -> EXIT=0;
HEAD `c0482f9ec4`):

| Commit | What it settled |
| --- | --- |
| `019544a326` "fix(rework 4a01e6dd0): the depth-zero guard dropped the records of commands a non-mutating wrapper runs" | `recordsItsOwnStep()` takes `enclosedByMutating` (mutating ancestors only, `m_mutatingDepth`) instead of the dispatch depth; `m_foldedNestedRecords` flags a nested change folded into an outer step |
| `46e1c56e2d` "fix(rework 019544a32): wrapper children are one record per journal step; fold is flagged; undo adds no record" | the wrapper's children are held in `m_nestedRecords` and flushed as ONE record for the one journal step (`flushNestedRecords`), the aggregate names the wrapper and lists `inverse.children` |

## Evidence (file:line, branch bugs/qwen-review-4a01e6dd0-port-port)

| Claim | Evidence |
| --- | --- |
| The recording rule is about mutating ancestors, not depth | `src/core/ControlRegistry.cpp:392-395` — `recordsItsOwnStep(bool mutating, bool changed, bool enclosedByMutating) { return mutating && changed && !enclosedByMutating; }`; its contract comment at `:386-391` names exactly `range.consolidate`, `arrangement.nudge`, `workflow.run` and says "each mutating command it runs still records itself" |
| The two counters are kept apart | `src/core/ControlRegistry.cpp:506` `enclosedByMutating = m_mutatingDepth > 0`, `:507` `enclosedByWrapper = m_wrapperDepth > 0`, `:509-510` both counters updated; members at `include/ControlRegistry.h:341-344` (`m_depth` = all handlers, `m_mutatingDepth` = mutating only, `m_wrapperDepth` = non-mutating only) |
| A throwing handler cannot leak the counts (the other way the bug used to reappear) | `src/core/ControlRegistry.cpp:519-536` — `DepthGuard` restores all three counts on every exit, constructed at `:538` |
| A mutating child of a non-mutating wrapper records itself | `src/core/ControlRegistry.cpp:593` `ownStep = recordsItsOwnStep(...)`; `:598-604` `ownStep && enclosedByWrapper` holds the record in `m_nestedRecords` with its own descriptor and step |
| The wrapper writes ONE record for the one step - no duplicate recording | `src/core/ControlRegistry.cpp:610` flushes when the outermost non-mutating frame exits; `src/core/ControlRegistryRecords.cpp:64-88` `flushNestedRecords`: one held child keeps its own record (`:82-86`), several become one aggregate for the wrapper (`:87`), `recordAggregate` at `:124-160` sets `inverse.children` and `provenance::recordChange(wrapperId, …, nestedIds)` |
| The rows state this contract as the intended behaviour | `src/core/ControlReversibilityTableArranger.cpp:90-94` `R("range.consolidate", RC::NotMutating, …)` "one track's run is recorded as that clip.consolidate's own record, and a run of several tracks as one record named for this command (its inverse.children lists each track)"; the sibling wrappers `arrangement.nudge` (`:97-100`) and `workflow.run` (`src/core/ControlReversibilityTableCustomisation.cpp:124`) are the same pattern |
| `range.consolidate` really does run `clip.consolidate` in-process | `src/core/ControlCommandsRange.cpp:363-379` `consolidateRange()` calls `ControlRegistry::instance()->invoke("clip.consolidate", …)` per covered sample track; `clip.consolidate` is registered `mutating` |

The rework's remaining demand — "regression must exercise real mixed parent/child mutability, not only two mutating
commands" — was only covered by synthetic `test.*` commands (`ControlRegistryNestingTest.cpp`) on this branch. I added the real
pair to `tests/src/core/RangeEditsTest.cpp`, the existing file for this command family (ported from the sibling branch
`bugs/qwen-review-4a01e6dd0`, commits `51da89f459`/`faa934bf91`, adapted to this tree's extra cases):

- `rangeConsolidateRecordsTheMutatingChildItRuns` (`tests/src/core/RangeEditsTest.cpp:398`): a real `SampleTrack`
  with two clips inside the range, `range.consolidate` over it. Asserts exactly one record, `command ==
  "clip.consolidate"`, `reversible`, `inverse.op == "control.undo"`, `step != 0`, one new provenance change whose
  `command` is `clip.consolidate`, and that `control.undo` puts both source clips back.
- `rangeConsolidateOverTwoTracksIsOneRecordForOneStep` (`:436`): two real sample tracks → ONE record named
  `range.consolidate`, `commands == 2`, both `inverse.children` entries `clip.consolidate` and reversible, and the
  provenance change `command="range.consolidate" nested="clip.consolidate clip.consolidate"`.

## Commands and EXIT codes (copied from the logs in the run folder)

| # | Command | Log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RangeEditsTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ./RangeEditsTest` (fix in place) | `test-1.log` | 0 — "21 passed, 0 failed, 0 skipped"; both new slots `PASS` |
| 3 | Pre-fix guard reinstated by hand (`enclosedByMutating = m_depth > 0` at `src/core/ControlRegistry.cpp:506`), saved as `prefix-reinstate.patch` via `git diff -- src/core/ControlRegistry.cpp` | `prefix-reinstate.patch` | 0 |
| 4 | `cmake --build build --target RangeEditsTest -j4` (RED) | `build-2-red.log` | 0 (build ok; the guard compiles) |
| 5 | `cd build/tests && ./RangeEditsTest` (RED) | `test-2-red.log` | **2** — `rangeConsolidateRecordsTheMutatingChildItRuns` `Actual (registry->transactionCount()): 0 / Expected (1)` at `RangeEditsTest.cpp(418)`, same for the two-track case at `(459)`; "19 passed, 2 failed" |
| 6 | `git apply -R …/logs/prefix-reinstate.patch` | — | 0; `git status` back to only the test file |
| 7 | `cmake --build build --target RangeEditsTest -j4` (GREEN) | `build-3-green.log` | 0 |
| 8 | `cd build/tests && ctest -R "^RangeEditsTest$" --output-on-failure` (GREEN) | `test-3-green-ctest.log` | 0 (1/1 passed) |
| 9 | `cmake --build build --target ControlProjectArchiveTest ControlRegistryTest ControlRegistryNestingTest ControlResultSchemaTest ReversibilityContractTest UndoBoundsTest ClipConsolidateTest ProjectToolsTest UndoHonestyTest ProvenanceSectionTest -j4` | `build-4-family.log` | 0 |
| 10 | `cd build/tests && ctest -R "^(RangeEditsTest\|ControlRegistryTest\|ControlRegistryNestingTest\|ClipConsolidateTest\|UndoHonestyTest\|ReversibilityContractTest\|ProvenanceSectionTest\|ControlResultSchemaTest\|UndoBoundsTest\|ProjectToolsTest\|ControlProjectArchiveTest)$" --output-on-failure` | `test-4-family.log` | 0 (11/11 passed) |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 — `RESULT: PASS`, every row PASS |

Note on steps 3-8: this job changes no product code (the fix is already in the branch's ancestry), so the "product
change reverted" run is the pre-fix guard put back by hand, one line, exactly the rule commit `019544a326` replaced.
`test-2-red.log` is the FAIL run, `test-3-green-ctest.log` the PASS run, and both ran the same test source.

## Matrix covered

| Path | Test / evidence |
| --- | --- |
| normal: not-mutating wrapper + one mutating child (the finding) | `rangeConsolidateRecordsTheMutatingChildItRuns` — one record, the child's own inverse, its provenance change, one undo that restores both clips |
| normal: several children of one wrapper, one step | `rangeConsolidateOverTwoTracksIsOneRecordForOneStep` — one aggregate record, both children listed, one provenance change with `nested` naming both |
| failure / refusal | the existing `rangeConsolidateSkipsInstrumentTracks` (no sample track → no child, no record) and `withoutARangeTheEditsAreRefused` still pass in `test-1.log` |
| exhaustion | not applicable: nothing in this path has a new bound or cap; the record caps (`MaxTransactionRecords`/`MaxTransactionBytes`) are unchanged and `UndoBoundsTest` passes |
| reconfiguration | not applicable: no setting, registry state or engine flag added |
| audio thread | not applicable: `runHandler`, the record bookkeeping and both tests run on the UI/control thread; no product code changed, no allocation, lock, wait or log added |
| undo / commands | one record per journal step asserted; no command added, so `ControlCommandsSnapshot` is untouched (`fork-sources`/`all-sources-reproduce` PASS in `gate-1.log`) |
| supported platforms | test uses only `std::vector`, `std::shared_ptr`, `QTemporaryDir`, `Song::noteProjectSaved` and `Engine::framesPerTick` — the same API `ClipConsolidateTest.cpp` already uses on Qt 5/6; no Qt-6-only call |

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** No product change of
   mine: the fix is in HEAD's ancestry (`019544a326`, `46e1c56e2d`, both confirmed ancestors above). I proved the test
   catches it by reinstating the pre-fix rule (`enclosedByMutating = m_depth > 0`, the `depth == 0` rule) in
   `src/core/ControlRegistry.cpp:506`: build `build-2-red.log` EXIT 0, `./RangeEditsTest` `test-2-red.log` **EXIT 2** with
   `Actual (registry->transactionCount()): 0 / Expected (1)` for both new cases. `git apply -R` restored it
   (`EXIT=0`), build `build-3-green.log` EXIT 0, `ctest -R "^RangeEditsTest$"` `test-3-green-ctest.log` **EXIT 0** (1/1 passed).
   The patch and both logs are in the run folder
   (`prefix-reinstate.patch`, `build-2-red.log`, `test-2-red.log`, `build-3-green.log`, `test-3-green-ctest.log`).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The tests use no timer, no sleep, no thread
   and no wall clock. The values are injected by construction: `Engine::init(true)` fixes the engine rate and tempo,
   every sample clip gets a `SampleBuffer` of a constant level built from `Engine::framesPerTick(rate)` (fixed for the
   test's tempo), and the assertions are on the registry's record list, the provenance change and the clip spans —
   counts and command ids, never a timestamp. The provenance assertion is a DELTA from the size captured just before
   the call, so an accumulating section cannot make it pass or fail by order. The only file I/O is the consolidation's
   own WAV, whose path lands in the test's own `QTemporaryDir` through `Song::noteProjectSaved`, so no path or name is guessed.
3. **The fix is at the cause and complete: every caller and sibling checked.** I changed no product code, so the
   question is whether the existing rule is complete. It is one rule with three callers: `recordsItsOwnStep`
   (`ControlRegistry.cpp:593`), `foldsIntoEnclosingStep` (`:592`) and the hold/flush split (`:598-610`). The header's
   members (`include/ControlRegistry.h:341-353`) are the only state, and `DepthGuard` (`:519-536`) restores all three
   counts on the throw path, so a nested record cannot be suppressed by a leaked count either. The sibling wrappers
   that the same rows describe are `arrangement.nudge` and `workflow.run`
   (`ControlReversibilityTableArranger.cpp:97-100`, `ControlReversibilityTableCustomisation.cpp:124`); both are
   `RC::NotMutating` and both go through the same `recordsItsOwnStep`/`flushNestedRecords` path, which the existing
   `ControlRegistryNestingTest` cases (wrapper, aggregate, coalescing burst) cover and which pass in `test-4-family.log`.
4. **No collateral damage.** No product file changed, so no saved project, save format or load path moved: `git status`
   shows only `tests/src/core/RangeEditsTest.cpp` (plus this report). The existing cases in `RangeEditsTest.cpp`
   (`splitAtTheEdgesIsOneUndoStep`, `timeScaleMovesNotesOrLeadsTheSample`, `rangeConsolidateSkipsInstrumentTracks`,
   `aRangeEditAdvertisesControlUndoAsItsInverse`, …) run unchanged and pass, and the 11-binary family
   (`ControlRegistryTest`, `ControlRegistryNestingTest`, `ClipConsolidateTest`, `ProvenanceSectionTest`,
   `UndoHonestyTest`, `UndoBoundsTest`, `ReversibilityContractTest`, `ControlResultSchemaTest`,
   `ControlProjectArchiveTest`, `ProjectToolsTest`, `RangeEditsTest`) passes in `test-4-family.log` with `EXIT=0`.
   No limit or check was added.
5. **ALREADY-FIXED: the code and the contract that show it.** The code: `src/core/ControlRegistry.cpp:392-395`
   (the rule), `:506-510` (`m_mutatingDepth` vs `m_wrapperDepth`), `:593-610` (hold for the wrapper, flush once),
   `src/core/ControlRegistryRecords.cpp:64-88` (one record for the one step; a single child keeps its own). The
   intended contract: `src/core/ControlReversibilityTableArranger.cpp:90-94` for `range.consolidate`,
   `ControlRegistry.cpp:386-391` for the wrappers in general. Not "fixed by my hand": `019544a326` and
   `46e1c56e2d`, both ancestors of HEAD, and the red/green pair above pins the behaviour to that rule.
6. **Registration and gates.** No new product file, so `tests/fork-sources.txt` and
   `tests/upstream-modifications.txt` need no entry; `feature_check.py` -> EXIT=0, all eight rows
   PASS (`gate-1.log`).

## Other findings

- The finding's 0.5.0-era wording describes the registry as it was before the modular split; the
  record bookkeeping now lives in `src/core/ControlRegistryRecords.cpp`, so a reviewer grepping only
  `ControlRegistry.cpp` for `flushNestedRecords` finds the declaration and the comment, not the body.
- The sibling branch `bugs/qwen-review-4a01e6dd0` (commits `51da89f459`, `faa934bf91`) carries the same
  ALREADY-FIXED verdict with the same two tests; this `-port` branch ports them because the train base here
  (`c0482f9ec4`) does not contain that lane's merge. No product code differs between the two for this finding.
