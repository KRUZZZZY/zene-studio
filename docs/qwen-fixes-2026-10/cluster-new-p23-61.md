FIXED

Cluster new-p23-61: "scene follow plan keeps an uninitialised/zero clip length when the row has no cells" (src/core/ControlCommandsSessionSceneFollow.cpp:69)

## Decision (evidence)

The line computes `std::max` over the row's `loopLength()` values into `plan->clipLengthTicks`. The plan is a fresh local (`FollowPlan plan;`, ControlCommandsSessionSceneFollow.cpp:107) and the field is default-initialised (`tick_t clipLengthTicks = 0;`, include/SessionFollow.h:100), so the max never reads an indeterminate value — the "uninitialised" half of the finding is not real.

The zero itself is deliberate and load-bearing: SessionFollow.h:96-99 documents 0 as "the cell has no length the model knows about, and Linked falls back to one bar — never to 0, which would fire on every audio period", and `followActionTicks` (SessionFollow.h:174-177) implements exactly that fallback. The engine side is already correct, and was proven this session: `aZeroLengthLinkedScenePlanFiresOneBarAfterStart` (tests/src/core/SessionSceneFollowTest.cpp) drives `SessionScheduler::processAudio` with a 0-length Linked scene plan and it fires one bar after the start line. Freezing one bar into the plan at arm time (the finding's suggested fix) would be worse: the audio clock re-reads `ticksPerBar()` every period (src/core/Song.cpp:478), so a plan armed under 4/4 and left installed across a change to 3/4 would fire at the OLD bar while the reply claimed the new one. The 0 sentinel is what keeps the fallback dynamic.

What was actually wrong is the reply: `row_length_ticks` reported the raw plan field, i.e. 0 for an empty row, while `step_ticks` in the same reply correctly reported one bar. A reader of the reply sees a zero-length row whose step is 192 — the documented "one bar when none has one" (ControlCommandsSessionSceneFollow.cpp:134-135, 147) is invisible in the one field named for the row's length.

## Fix

`src/core/ControlCommandsSessionSceneFollow.cpp:145-146`, via the new helper `reportedRowLength` at :94-108: `row_length_ticks` now reports the length the chain actually follows — for an enabled Linked chain with no model length (`clipLengthTicks <= 0`), one bar of the current clock (`clockOf(*song).ticksPerBar`, the same value already used for `step_ticks`); otherwise the raw longest cell loop. The plan sent to the audio thread is unchanged (still the 0 sentinel), so timing, the dynamic fallback, and save/load are untouched. No command was added and no schema changed: `row_length_ticks` was already declared (ControlCommandsSessionSceneFollow.cpp:171), so the ControlCommandsSnapshot canary still passes.

Siblings checked and left consistent, deliberately:
- `session.follow_set` reports the same raw field as `clip_length_ticks` (ControlCommandsSessionFollow.cpp:454-455) next to a `step_ticks` that falls back identically. It has the identical reporting wart. Not changed here: the finding names only the scene path, and changing the cell command's reply in the same commit would blur which command the fix belongs to; listed under "Other findings" below.
- `session.follow_get_state`'s one-cell reading reports no length field at all, only `chain_step_ticks` (ControlCommandsSessionFollow.cpp:549-550), which already carries the fallback. Consistent, untouched.

## Regression test

New slots in the existing `tests/src/core/SessionSceneFollowTest.cpp` (target already registered at tests/CMakeLists.txt:2197):
- `emptySceneRowReportsOneBarAsTheRowLength` — drives the real socket path (`ControlRegistry`, `Engine::init`): empty row + Linked inline actions reports `row_length_ticks == step_ticks == 192`; empty row + Unlinked reports `0` / `384`; a row with a 64-tick cell loop reports `64` / `64`; `enabled:false` reports the raw `64` / `0`; then the song's meter is changed to 3/4 (144 ticks), the loop cleared, and the same arm reports `144` / `144` — pinning that the fallback follows the current bar rather than a frozen literal. Deterministic: no wall clock, no sleeps; the meter is set directly on the model.
- `aZeroLengthLinkedScenePlanFiresOneBarAfterStart` — the engine half: a 0-length Linked scene plan driven through `SessionScheduler::processAudio` fires exactly one bar after the start line. This passed both before and after the fix (it pins the pre-existing sentinel behaviour the fix must not break).

RED (product change reverted, test kept): `ctest -R SessionSceneFollowTest` EXIT=8 — `emptySceneRowReportsOneBarAsTheRowLength` fails, actual `row_length_ticks` 0 vs expected 192 (logs/test-red.log, logs/test-red-proof.log). GREEN (fix restored): EXIT=0, 100% passed (logs/test-green-proof.log).

## Commands run

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-61.r1/logs`. Every build/test/gate command below was run this session with its EXIT code read back; none was piped.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionSceneFollowTest -j4` (first, test includes incomplete before Song.h/TimePos.h added) | 2 | build-1.log |
| 2 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-2.log |
| 3 | `ctest -R SessionSceneFollowTest --output-on-failure` from build/tests (RED, run 1) | 8 | test-red.log |
| 4 | `cmake --build build --target SessionSceneFollowTest -j4` (fix in place) | 0 | build-3.log |
| 5 | `ctest -R SessionSceneFollowTest --output-on-failure` | 8 | test-green.log (see note below) |
| 6 | `cmake --build build --target SessionSceneFollowTest -j4` (test clock seam corrected) | 0 | build-4.log |
| 7 | `ctest -R SessionSceneFollowTest --output-on-failure` | 0 | test-green2.log |
| 8 | `cmake --build build --target SessionFollowTest -j4` | 0 | build-5.log |
| 9 | `ctest -R SessionFollow --output-on-failure` from build/tests | 0 | test-family.log |
| 10 | `git diff -- src/core/ControlCommandsSessionSceneFollow.cpp > logs/fix.patch` | 0 | fix.patch |
| 11 | `git apply -R logs/fix.patch` | 0 | — |
| 12 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-red-proof.log |
| 13 | `ctest -R SessionSceneFollowTest --output-on-failure` (RED proof) | 8 | test-red-proof.log |
| 14 | `git apply logs/fix.patch` | 0 | — |
| 15 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-green-proof.log |
| 16 | `ctest -R SessionSceneFollowTest --output-on-failure` (GREEN proof) | 0 | test-green-proof.log |
| 17 | `cmake --build build --target zene -j4` | 0 | build-zene.log |
| 18 | `ctest -R ControlCommandsSnapshot --output-on-failure` from build/tests | 0 | test-snapshot.log |
| 19 | `python3 feature_check.py <worktree>` | 0 | gates-1.log: RESULT PASS, all 8 rows PASS |
| 20 | `python3 submit_check.py <worktree> new-p23-61` | 1 | submit-check-1.log: FAIL complexity, `sceneFollowSet` CCN 11 (new) |
| 21 | (fix restructured: length computation extracted to `reportedRowLength`, CCN ≤ 3) | — | — |
| 22 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-6.log |
| 23 | `ctest -R SessionSceneFollowTest --output-on-failure` | 0 | test-green3.log |
| 24 | `git diff HEAD~1 -- src/core/ControlCommandsSessionSceneFollow.cpp > logs/fix-all2.patch`; `git apply -R logs/fix-all2.patch` | 0 | fix-all2.patch |
| 25 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-red3.log |
| 26 | `ctest -R SessionSceneFollowTest --output-on-failure` (RED proof, final patch) | 8 | test-red3.log |
| 27 | `git apply logs/fix-all2.patch` | 0 | — |
| 28 | `cmake --build build --target SessionSceneFollowTest -j4` | 0 | build-green4.log |
| 29 | `ctest -R SessionSceneFollowTest --output-on-failure` (GREEN proof, final patch) | 0 | test-green4.log |
| 30 | `python3 feature_check.py <worktree>` | 0 | gates-2.log: RESULT PASS, all 8 rows PASS |

One honesty note on row 5: that run failed (`sceneFollowFires` 0 vs 1 at the added dynamic-block assertion, then a segfault on Engine teardown). Cause was in my test, not the product: the block set the song's meter to 3/4 but drove the standalone scheduler with `runTo`, whose injected clock is a fixed 192-tick bar, so the plan could only fire at 192. Corrected to drive the injected 192-tick clock (and labelled as such), after which #7/#16 pass. The RED failure at rows 3/13 is the row-length assertion itself, unaffected by that. Rows 24-29 repeat the RED/GREEN proof against the final (restructured) patch so the proof matches the committed product code exactly.

Gate table (gates-2.log):

```
feature-check kads-new-p23-61 (base 7c6da9819, 4 changed files)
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

## Self-check

- **Regression test FAILS reverted / PASSES restored (exit codes)?** Yes, twice — once against the first shape of the fix (test-red-proof.log EXIT=8 / test-green-proof.log EXIT=0) and again against the final committed shape after the complexity extraction (row 24-29 above: test-red3.log EXIT=8, actual 0 vs expected 192; test-green4.log EXIT=0). The other new slot (`aZeroLengthLinkedScenePlanFiresOneBarAfterStart`) passes in both states by design — it pins the pre-existing engine fallback, and is not the regression proof.
- **Deterministic?** Yes. Socket slots drive `ControlRegistry::run` synchronously after `Engine::init(true)`; the engine slot injects `SessionClockContext` ticks into `processAudio`. No wall clock, sleeps, threads or races. The meter change is a direct model set (`setNumerator(3)`), read back through `ticksPerBar()`.
- **Fix at the cause and complete?** The cause was the reply reporting the plan's raw sentinel instead of the effective length. The fix is in that one reporting line (extracted to `reportedRowLength` at ControlCommandsSessionSceneFollow.cpp:94-108 after the complexity gate pushed `sceneFollowSet` to CCN 11; both functions are now within target); the plan value itself is unchanged, so every consumer of `clipLengthTicks` (`followActionTicks` SessionFollow.h:176, both scheduler evaluators) behaves exactly as before. Siblings `session.follow_set` (`clip_length_ticks`, ControlCommandsSessionFollow.cpp:454) and `follow_get_state` were checked — see above; the former carries the same wart and is listed as an other finding rather than silently widened.
- **No collateral damage?** No saved-data path is touched (plans are engine state, never persisted; the `<session>` block is untouched), no limit added, no command added, no schema changed (snapshot canary EXIT=0, test-snapshot.log). Rows with a real loop, Unlinked chains and disarmed plans report exactly what they reported before — pinned in the test. `SessionFollowTest` family: EXIT=0 (test-family.log).
- **ALREADY-FIXED / FALSE-POSITIVE evidence?** Not applicable — verdict is FIXED. For the record: the "uninitialised" half is refuted by include/SessionFollow.h:100 (`tick_t clipLengthTicks = 0;`) plus the fresh-local caller at ControlCommandsSessionSceneFollow.cpp:107, and the "no length to follow" half is refuted by followActionTicks' fallback (SessionFollow.h:176) proven by the engine slot above. The remaining real defect (reply reporting 0) is what was fixed.
- **Realtime / undo / commands?** The change is in a model-thread command handler (`sceneFollowSet`): one `clockOf` read (already taken for `step_ticks`) and one integer compare. Nothing new on the audio thread; nothing allocates. `scene_follow_set` is `mutating = false` and records no transaction (unchanged); no undo step is involved. No new command id, so the snapshot canary is untouched (verified, EXIT=0).
- **Sibling commands (submit-check ASK)?** `session.follow_set` reports `clip_length_ticks` raw (0 on a length-less cell) beside a fallback-corrected `step_ticks` — same wart, same reasoning; left unchanged as beyond this finding's scope and noted below. `session.follow_get_state` reports only `chain_step_ticks`, already fallback-corrected. `session.set_follow_actions` toggles the engine only and reports no lengths.

## Other findings

- `session.follow_set` has the identical reporting wart: on a cell with no `loopLength`, its reply's `clip_length_ticks` is 0 while `step_ticks` is one bar (src/core/ControlCommandsSessionFollow.cpp:452-455). Same one-line reporting fix applies if the owner wants the twin command for consistency; not changed here because the finding names only the scene path.
- `session.follow_get_state`'s one-cell reading (src/core/ControlCommandsSessionFollow.cpp:549-550) reports no length field at all, so a length-less cell's persisted Linked chain shows `chain_step_ticks` = one bar with no way to see the raw 0. Consistent with its `step_ticks`-only design; noted for completeness. No LOCAL TSan run was performed on this box (per brief, TSan does not run here); the change touches no shared state, so no race analysis beyond that applies.
