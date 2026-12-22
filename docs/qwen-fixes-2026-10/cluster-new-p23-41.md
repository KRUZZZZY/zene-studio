FALSE-POSITIVE

# Cluster new-p23-41 — `warp.move` leaves a journal checkpoint on `applyMarkers` failure

Finding (Luna patrol, BUG 9, `clef_tier: new:needs_context`, confidence low):
`src/core/ControlCommandsWarpEdit.cpp:241-243` calls `addJournalCheckPoint()`
before `applyMarkers()`; "a failed apply leaves a checkpoint with no state
change", "yielding a phantom undo entry". Line 241-243 is still that exact
call on this branch.

## Verdict: the failure named cannot occur in shipped `warp.move`, and if it did, the dispatcher already removes the step

Two independent facts, each sufficient:

| # | Fact | Where |
|---|---|---|
| 1 | `warp.move` refuses an out-of-neighbours offset **before** the checkpoint, with exactly the engine's monotonicity rule (`low`/`high` from `offsetBounds`, `wanted < low \|\| wanted > high` -> `InvalidArgs`), so on every path that reaches `applyMarkers` the moved marker is strictly between its neighbours | `src/core/ControlCommandsWarpEdit.cpp:222-234`, `src/core/ControlCommandsWarp.cpp:240-246` |
| 2 | The stored set is valid by construction: every write of `m_warp` goes through `WarpMarkers::set` (sorted, strictly increasing in both coordinates, capacity ≤ 128) or publishes the empty map. `warp.move` only rewrites one marker's `offsetTicks`, keeping its `sourceFrame`, so fact 1 is the whole of `WarpMarkers::set`'s refusal for the new set | `include/WarpMarkers.h:284-305`, `src/core/SampleClip.cpp:711-725`, `src/core/Clip.cpp:849-854, 861, 869-875`, `src/core/SampleClip.cpp:511, 731` |
| 3 | Even if `applyMarkers` did fail after the checkpoint, the control dispatcher takes the step back: `settledStepSerial` rolls back the failed mutating call's top step (`rollBackTopStep`) before coalescing, leaving no phantom and no transaction record | `src/core/ControlRegistry.cpp:411-421`, called at `:554-559`; `src/core/ProjectJournalStructural.cpp:102-119`; contract at `include/ProjectJournal.h:189-193` |
| 4 | `applyMarkers` returns false only when `candidate.set(wanted)` fails or `SampleClip::setWarpMarkers` returns false, and the latter fails only on the same `set` predicate — so facts 1-2 exhaust its refusal | `src/core/ControlCommandsWarp.cpp:248-261`, `src/core/SampleClip.cpp:711-725` |

`warp.move`'s bounds check is the same predicate as `WarpMarkers::set`
applied to the one coordinate it changes: strictly increasing offsets
(`prev.offsetTicks < wanted < next.offsetTicks`, unbounded at the ends) plus
the unchanged, already-strictly-increasing source frames. Same thread, same
buffer, pure predicate: whenever `applyMarkers`'s internal check would fail,
the check at `:226` has already returned `InvalidArgs`. The checkpoint at
`:242` is reached only with a set the engine accepts, so the "failed apply
leaves a phantom undo entry" outcome cannot occur from any caller through
the registry.

## Negative controls (run here, reverted)

Rather than trust the reading, I measured the journal depth around a failed
`warp.move` with a temporary diagnostic test (deleted after; `undoDepth()` at
`include/ProjectJournal.h:221`). Fixture each time: `44100/24` + `176400/96`,
then a crossing move of `176400` to `12`. Depth before is 4 in every run.

| Run | Change | Result |
|---|---|---|
| shipped + bounds check disabled (`if (wanted < low \|\| wanted > high)` -> `if (false)`, so the move reaches `applyMarkers` and fails there) | `logs/exp1.log` | `ok=false, kind=3, depthBefore=4 depthAfter=4, offset=96` — **no phantom**: the dispatcher rollback removed the step |
| shipped + merge disabled only (rollback kept) | `logs/exp2.log` | `depthBefore=4 depthAfter=4` — the rollback alone suffices; the merge is not what saves it |
| shipped + bounds disabled + rollback disabled (`journal->rollBackTopStep()` commented out) | `logs/exp3.log` | `depthBefore=4 depthAfter=5` — **the phantom appears**, exactly the finding's symptom, reached only by deleting two guards |
| restored shipped code | `logs/exp4-shipped.log` | `depthBefore=4 depthAfter=4, offset=96`, and the full `ControlWarpCommandsTest` passes (`logs/test-2.log`) |

So the finding's premise ("`applyMarkers` fails after the bounds check
passes") is satisfiable only by removing the code that exists to refuse
first and to roll back after. All experiment edits were reverted with
`git checkout -- src/core/ControlCommandsWarpEdit.cpp src/core/ControlRegistry.cpp tests/src/core/ControlWarpCommandsTest.cpp`
(exit 0); `git status --short` is empty, and this branch's commit carries no
product change.

## Commands run in this session

Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-41`,
build tree `build/`, log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-41.r1/logs`.
Every row is copied from the session's logs; `ctest` rows ran from
`build/tests`.

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target ControlWarpCommandsTest -j4 > logs/build-1.log 2>&1` | 0 |
| 2 | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure > logs/test-1.log 2>&1` | 0 (`1/1 ... Passed`) |
| 3 | experiment 1 (bounds disabled): build `logs/build-exp1.log`, run `expFailedMoveLeavesStep` (`logs/exp1.log`) | 0, `depth 4->4` |
| 4 | experiment 2 (merge disabled): build `logs/build-exp2.log`, run (`logs/exp2.log`) | 0, `depth 4->4` |
| 5 | experiment 3 (bounds + rollback disabled): build `logs/build-exp3.log`, run (`logs/exp3.log`) | 0, `depth 4->5` (phantom) |
| 6 | `git checkout -- <3 files>` then rebuild `logs/build-exp4.log`, run diagnostic on shipped code (`logs/exp4-shipped.log`) | 0, `depth 4->4` |
| 7 | restore test file, rebuild `logs/build-2.log`, `ctest -R '^ControlWarpCommandsTest$' > logs/test-2.log` | 0 (`1/1 ... Passed`) |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | see log |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-41 > logs/submit-1.log 2>&1` | see log |

Rows 8-9 were run after the report was committed and are recorded in their
logs; the exit codes quoted there are the ones this session observed.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES
   with it (exit codes)."** There is no product change to revert — the verdict
   is FALSE-POSITIVE and the only committed file is this report. The
   equivalent controls, run here: with the bounds check deleted,
   `warp.move`'s crossing move reaches `applyMarkers` and fails after its
   checkpoint, yet leaves no step (`logs/exp1.log`, depth 4->4); only with
   the dispatcher rollback also deleted does the phantom appear
   (`logs/exp3.log`, depth 4->5); restored, the same diagnostic and the
   group's own test pass (`logs/exp4-shipped.log`, `logs/test-2.log`, exit 0).
   Adding the suggested "validate before the checkpoint" guard would change
   no observable behaviour (evidence rows 1-4), so a test for it would pass
   with the guard reverted — a test that proves nothing, which is exactly
   what step 4b forbids. That is why it is not in this commit.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No
   new test is committed. The diagnostic used as evidence drove
   `ControlRegistry::invoke` with literal arguments on one thread and read
   `undoDepth()` immediately after; no wait, sleep or timer is involved. It
   was deleted before commit, so nothing timing-shaped ships.
3. **"The fix is at the cause and complete: every caller and sibling of what
   you changed was checked and stays consistent."** Nothing is changed, so
   nothing can drift. For completeness I walked every sibling in the files
   the finding touches: `applyMarkers` has exactly five call sites —
   `warp.add` (`src/core/ControlCommandsWarpEdit.cpp:203`),
   `warp.move` (`:243`), `warp.remove` (`:276`), `warp.set` (`:303`) and
   `warp.quantize` (`src/core/ControlCommandsWarpQuantize.cpp:117`) — all
   preceded by the same checkpoint-then-apply shape, and all covered by the
   same dispatcher rollback (`src/core/ControlRegistry.cpp:411-421`).
   `warp.add` additionally pre-validates the identical span with the
   identical predicate (`:191-199`, capacity at `:183-188`), and
   `warp.set` pre-validates via `markerSetIsWritable` (`:131-144, :294`).
   `warp.remove` removes an element from a valid set, which cannot break
   strict increasingness. `warp.move` is the case documented above.
4. **"No collateral damage: old projects and saved data still load as before,
   and any limit or check you added does not hit other callers that
   legitimately exceed it."** No code, schema, command id or limit changed,
   so nothing can be re-read differently; `git diff` for this cluster
   contains this report only. The project-file reader is untouched
   (`src/core/Clip.cpp:806-867`), which also confirms the stored-set
   invariant (invalid file maps are dropped to empty at `:849-854`).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code
   (file:line) or the intended contract that shows it."** The table above:
   `src/core/ControlCommandsWarpEdit.cpp:222-234` (bounds refused before the
   checkpoint), `src/core/ControlCommandsWarp.cpp:240-246` (that predicate),
   `src/core/ControlCommandsWarp.cpp:248-261` + `src/core/SampleClip.cpp:711-725`
   (the only refusal conditions), `include/WarpMarkers.h:284-305` (the
   predicate), `src/core/Clip.cpp:849-854, 869-875` (stored set always
   valid), and the dispatcher safety net at
   `src/core/ControlRegistry.cpp:411-421` with its contract at
   `include/ProjectJournal.h:189-193`. Together they make both the premise
   and the consequence unreachable on this branch.

## Other findings

1. **The checkpoint-before-apply shape in `warp.move` (and its siblings
   `warp.remove`, `warp.set`, `warp.quantize`) relies on the dispatcher's
   rollback to stay honest.** Today that net is complete for a single-step
   call: the merge at `src/core/ControlRegistry.cpp:554` folds the call's
   window into one step, and `rollBackTopStep` (`src/core/ProjectJournalStructural.cpp:102-119`)
   restores and drops it. Two latent limits worth knowing, neither reachable
   from `warp.move` today: (a) `rollBackTopStep` touches only the newest
   step — a future handler that pushes two checkpoints and then fails after
   a first successful write would be rolled back only once, leaving the
   earlier step (and its partial write) behind; (b) the rollback runs only
   when the handler returns an error through `runHandler`, so a handler
   invoked outside the registry (a future direct caller) would not get it.
   Whoever adds such a handler should validate before its checkpoint as
   `warp.set`'s `markerSetIsWritable` (`src/core/ControlCommandsWarpEdit.cpp:131-144`)
   already does. Not changed here: no observable behaviour would move, so
   the required failing test cannot exist.
2. `warp.quantize` builds its marker set from detected transients
   (`src/core/ControlCommandsWarpQuantize.cpp:57-97`); duplicate play frames
   are possible in principle if two distinct transients clamp to the same
   play frame on a reversed clip (`playFrameFor`, `src/core/SampleClip.cpp:998-1010`),
   which would make `applyMarkers` fail after its checkpoint. That is the
   same shape this finding names, in a sibling command; it is covered by
   the same dispatcher rollback and is not changed here for the reason
   above. No symptom was observed.
3. Nothing else was noticed in this area.
