ALREADY-FIXED

# Cluster new-p12-269: Slip arithmetic can overflow during take lookup

The finding names the historical `src/core/TakeLane.cpp:374`, where `tick + slip` was
evaluated as signed `int` both for the clip-end test and for the source frame handed to
`sourceFrameAt()`. That expression no longer exists: the same arithmetic is done once, in a
64-bit type with a range check, and both lookup paths plus the selection guard call it. The
fix is commit `c20f92ea59ed5b81937db4535c1c4c83e2f51a81` ("fix: guard take lane slip tick
overflow (cluster new-p8-234)", 2026-10-07), an ancestor of this branch's HEAD
`8e48d6bd35`. This session changed no product code; it re-proved the guard by reverting it
locally (uncommitted), rebuilding, and running the regression tests that ship with it.

## Code evidence

- `src/core/TakeLane.cpp:139-146` — `addSlipToTick()` adds in `std::int64_t` and returns
  `false` when the result is outside `tick_t`. `tick_t` is `std::int32_t`
  (`include/LmmsTypes.h:35`), so the range check is exactly the supported tick range.
- `src/core/TakeLane.cpp:559` — `takeAt()` rejects an unrepresentable slipped tick before
  it looks at any clip, and `:565` performs the clip-end test on the checked `sourceTick`.
- `src/core/TakeLane.cpp:545` and `:548` — `resolveSource()` computes the slipped tick with
  the same helper and only then builds `TimePos(sourceTick)` for `sourceFrameAt()`.
- `src/core/TakeLane.cpp:379` — `canSelect()` rejects a proposed slip whose last active
  tick (`endTick - 1`) would leave the tick range, so an out-of-range slip cannot enter the
  model through `selectSegment()`.
- `git merge-base --is-ancestor c20f92ea59ed5b81937db4535c1c4c83e2f51a81 HEAD` →
  `ANCESTOR=YES` (run this session, see below).
- Regression tests added by that commit and still present:
  `tests/src/core/TakeLaneTest.cpp:335` (`canSelectRejectsSlipsOutsideTheTickRange`),
  `:347` (`takeAtRejectsOverflowingSlipLoadedFromProject`), `:372`
  (`resolveSourceRejectsOverflowingSlipLoadedFromProject`).

## Test matrix

| path | what it needs | result |
|---|---|---|
| normal lookup | a comped segment with a small slip resolves to the take clip and frame | covered by the existing suite: `TakeLaneTest::...` normal-path cases and `TakeLaneCompTest` (`test-4.log`, 3/3 green) |
| failure (overflowing slip) | a segment whose `begin + slip` exceeds `INT32_MAX` | covered: the test loads `slip = std::numeric_limits<tick_t>::max()` through `loadSettings()` and asserts `takeAt()` returns `nullptr` and `resolveSource()` returns `false` (`TakeLaneTest.cpp:347`, `:372`) |
| failure (selection guard) | `canSelect(1, 2, 0, INT_MAX)` must be refused, `INT_MAX - 1` accepted | covered: `TakeLaneTest.cpp:335`, including the in-range boundary `canSelect(1, 2, 0, maxTick - 1) == true` |
| exhaustion | ticks at the very edge of `tick_t` | the guard rejects every slipped tick outside `[INT32_MIN, INT32_MAX]`; the boundary case above is the exhaustion edge, exercised |
| reconfiguration | a setting that changes the tick type or the slip range | none exists: the guard is stateless and the tick type is fixed (`LmmsTypes.h:35`) |
| audio thread | nothing may allocate, lock, wait or log per period | no product code changed; the guard is two integer comparisons on the existing render path (`takeAt()` is called by the play handle), no allocation or lock added |
| platform builds | Qt 5.15 / MSVC / macOS | `<cstdint>`/`<limits>` and `std::int64_t` are standard C++; no Qt API involved, so nothing Qt-6-only was introduced. The fix landed in train history that CI built. |

## What was run (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-269.r1/logs`.
Builds stopped at `-j4`; `ctest` ran from `build/tests`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target TakeLaneTest -j4` | `build-1.log` | 0 |
| 2 | `ctest -R '^TakeLaneTest$' --output-on-failure` | `test-1.log` | 0 (1/1 passed) |
| 3 | pre-fix arithmetic re-created by hand, saved as `git diff -- src/core/TakeLane.cpp > logs/prefix-int-slip.patch` | `prefix-int-slip.patch` | 0 (diff) |
| 4 | `cmake --build build --target zene TakeLaneTest -j4` (pre-fix code) | `build-2.log` | 0 |
| 5 | `ctest -R '^TakeLaneTest$' --output-on-failure` (pre-fix code) | `test-2.log` | 8 (12 passed, 3 failed) |
| 6 | `git apply -R logs/prefix-int-slip.patch` (restore the guard) | — | 0 (`cmp` with the saved fixed copy: identical) |
| 7 | `cmake --build build --target zene TakeLaneTest -j4` (guard restored) | `build-3.log` | 0 |
| 8 | `ctest -R '^TakeLaneTest$' --output-on-failure` (guard restored) | `test-3.log` | 0 (1/1 passed) |
| 9 | `cmake --build build --target TakeLaneCompTest TakeLaneCompPlaybackTest -j4` | `build-4.log` | 0 |
| 10 | `ctest -R '^TakeLane(CompTest\|Test\|CompPlaybackTest)$' --output-on-failure` | `test-4.log` | 0 (3/3 passed) |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` | 0 (`RESULT: PASS`, eight rows PASS) |
| 12 | `git merge-base --is-ancestor c20f92ea59ed5b81937db4535c1c4c83e2f51a81 HEAD` | — | 0 (`ANCESTOR=YES`) |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-269` | `submit-1.log`, `submit-2.log`, `submit-3.log` | 1 before the report/commit existed (`submit-1.log`); 0 with `RESULT: PASS - submit` after the report and commit (`submit-2.log`), and again on the final commit (`submit-3.log`) |
| 14 | `python3 .../feature_check.py <worktree>` on the final commit | `gate-3.log` | 0 (`RESULT: PASS`) |

### RED (pre-fix arithmetic, `test-2.log`)

```text
FAIL!  : TakeLaneTest::canSelectRejectsSlipsOutsideTheTickRange() '!model.canSelect(1, 2, 0, maxTick)' returned FALSE. ()
   Loc: [../../tests/src/core/TakeLaneTest.cpp(342)]
FAIL!  : TakeLaneTest::takeAtRejectsOverflowingSlipLoadedFromProject() 'model.takeAt(track->getClips(), 1) == nullptr' returned FALSE. ()
   Loc: [../../tests/src/core/TakeLaneTest.cpp(369)]
FAIL!  : TakeLaneTest::resolveSourceRejectsOverflowingSlipLoadedFromProject() '!model.resolveSource(track->getClips(), 1, &sourceFrame, nullptr)' returned FALSE. ()
   Loc: [../../tests/src/core/TakeLaneTest.cpp(395)]
Totals: 12 passed, 3 failed, 0 skipped, 0 blacklisted, 1110ms
0% tests passed, 1 tests failed out of 1
EXIT=8
```

### GREEN (guard restored, `test-3.log`)

```text
1/1 Test #274: TakeLaneTest .....................   Passed    0.63 sec
100% tests passed out of 1
EXIT=0
```

The reverted code was exactly the three pre-fix expressions: the missing `canSelect()`
guard, `TimePos(tick + slip)`, and `tick + slip >= clip->endPosition().getTicks()`
(`prefix-int-slip.patch`, 57 lines). `git apply -R` restored the guard and `cmp` against a
byte copy taken before the edit reported identical (`RESTORED_MATCHES_FIXED=YES`), so
`git status` is clean apart from this report.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted: `test-2.log`, EXIT=8, the three regression cases fail
   (`TakeLaneTest.cpp:342`, `:369`, `:395`). Restored: `test-3.log`, EXIT=0, 1/1 passed. The
   reverse patch is `logs/prefix-int-slip.patch`; `git apply -R` returned 0 and the file
   compared byte-identical to the pre-edit copy. No test was modified, skipped or
   weakened.
2. **Determinism.** The tests inject their inputs: a synthetic `TakeLaneModel`, a
   `QDomElement` carrying `begin=1`, `end=2`, `lane=0`, `slip=std::numeric_limits<tick_t>::max()`
   loaded through `loadSettings()`, and the integer tick `1` passed to `takeAt()` /
   `resolveSource()`. No clock, sleep, thread, file timing or random value is involved. The
   RED binary reported `1110ms` for its own run (`test-2.log`); the GREEN ctest run took
   `0.65 sec` (`test-3.log`), process start plus the same binary.
3. **Cause and completeness.** The cause is the 32-bit `tick + slip`. Every site in the
   product that adds a slip to a tick inside the take-lane model now goes through the
   checked helper: `canSelect()` (`TakeLane.cpp:379`), `resolveSource()` (`:545`, used at
   `:548`) and `takeAt()` (`:559`, used at `:565`). The model's `resolve()` does no
   arithmetic (`:528-536`), so it cannot overflow. A sibling outside the model is listed
   under Other findings rather than changed here (see item 2 there); it is a reporting path,
   not the lookup, and this unit carries no product change.
4. **No collateral damage.** No product file changed in this session, so saved projects load
   exactly as before. The guard only refuses slipped ticks that `TimePos` cannot represent
   and the boundary is tested on both sides (`canSelect(1, 2, 0, maxTick - 1)` accepted,
   `maxTick` refused), so callers with legitimate slips are unaffected; the family run
   `TakeLaneCompTest` / `TakeLaneTest` / `TakeLaneCompPlaybackTest` is 3/3 green
   (`test-4.log`, EXIT=0). No undo step and no control command is added; the guard sits on
   the existing render path as two integer comparisons with no allocation, lock or log.
5. **ALREADY-FIXED evidence.** `src/core/TakeLane.cpp:139-146` (64-bit add plus `tick_t`
   range check), `:379` (selection guard), `:545-548` (source frame), `:559-565` (clip-end
   test); `include/LmmsTypes.h:35` (`using tick_t = std::int32_t;`); fix commit
   `c20f92ea59ed5b81937db4535c1c4c83e2f51a81`, proven an ancestor of HEAD by
   `git merge-base --is-ancestor ... HEAD` → `ANCESTOR=YES`.

## Other findings

1. **`src/core/ControlCompSupport.cpp:201` still adds `seg.beginTick + seg.sourceOffset` in
   `int`** when it reports the `comp` state's `resolved[].frame`. For a normalised composite
   this line is unreachable with an overflowing slip, because `takeAt()` (called at `:189`)
   rejects it first and the code takes the `unresolved` branch. It is reachable for an
   overlapping composite loaded from a project: the covering segment at `seg.beginTick` can
   be a different segment, so `takeAt()` succeeds with that segment's slip while the report
   adds `seg`'s own out-of-range slip and passes a wrapped tick to `sourceFrameAt()`. Not
   changed here (different path, outside this unit). Follow-up: expose the checked
   arithmetic (e.g. a `TakeLaneModel::sourceTickFor(tick, slip, &out)` or a small shared free
   function) and return a null frame when it refuses. Not exercised by a test this session;
   the reachability argument is from the two call sites.
2. **`src/core/ControlCommandsCompGroup.cpp:109`** (`takeSpans()`) subtracts
   `move.sourceOffset` from the clip end tick in `int` before any validation, so a negative
   slip from a hand-edited project combined with a clip end near `INT_MAX` overflows the
   same way. Same follow-up (share the checked helper) applies; unverified by execution.

## Files committed

- `docs/qwen-fixes-2026-10/cluster-new-p12-269.md`

No product or test file changed: the fix and its regression tests are already on the branch
(commit `c20f92ea59`), which is what the ALREADY-FIXED verdict rests on.
