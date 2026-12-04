ALREADY-FIXED

# Cluster 3577: take-lane offset arithmetic can overflow

## Evidence
- `include/LmmsTypes.h:35`: `using tick_t = std::int32_t`.
- Every place that adds a slip (`sourceOffset`) to a tick goes through `addSlipToTick()` (`src/core/TakeLane.cpp:139-146`). It forms the sum in `std::int64_t` and returns false when the result is outside `tick_t`. The sum is never formed in `int`. Its callers are `canSelect()` (`src/core/TakeLane.cpp:379`), `resolveSource()` (`:545`) and `takeAt()` (`:559`).
- The finding's scenario (select `[0,2)` on lane 0 with `sourceOffset = INT_MAX`): `canSelect()` rejects `sourceOffset < 0` (`:378`) and then checks `addSlipToTick(1, INT_MAX)`, which is `1 + INT_MAX` and out of range, so it returns false (`:379`). `selectSegment()` returns false at `:400` and nothing is stored, so there is nothing for `resolve()` to read.
- The three functions the finding names do no offset addition: `continuesTake()` (`:82-87`) only compares `sourceOffset` values and ticks; `subtractRange()` (`:352-373`) only copies `seg` and assigns tick boundaries; `resolve()` (`:528-536`) only copies `seg.sourceOffset` out.
- A slip loaded from a project bypasses `canSelect()` (`src/core/TakeLanePersistence.cpp:98-106` accepts any non-negative int). It is still safe: `resolveSource()` and `takeAt()` use the checked helper and return false/nullptr on overflow.
- No other code consumes a segment's `sourceOffset`: searching `src/` and `include/` finds it only in `TakeLane.cpp` and `TakeLanePersistence.cpp` (save/load attribute `slip`).
- The fix is on this branch: commit c20f92ea59 ("guard take lane slip tick overflow (cluster new-p8-234)"). `git merge-base --is-ancestor c20f92ea59 HEAD` gave EXIT=0. The same conclusion was recorded earlier in `docs/qwen-fixes-2026-10/cluster-1762.md`.
- Existing tests in `tests/src/core/TakeLaneTest.cpp`: `canSelectRejectsSlipsOutsideTheTickRange` (`:335`, `[1,2)` with `INT_MAX` forms the same `1 + INT_MAX` sum as the finding's `[0,2)`), `takeAtRejectsOverflowingSlipLoadedFromProject`, `resolveSourceRejectsOverflowingSlipLoadedFromProject`.
- "Bound accepted values" (the finding's fix): the accepted bound is exactly that the slip plus the last tick fits `tick_t`, enforced at `:379`. A separate lower cap would reject values load already accepts, so I made none.
- Unverified: I did not run the literal `[0,2)` case; I reasoned that it forms the same sum as the tested `[1,2)` case. No product code changed, so there is no red/green run.

## Commands (run this session; logs in /home/kruzzzzy/.config/kads/zene/state/runs/3577.r1/logs)
- `cmake --build build --target zene TakeLaneTest TakeLaneCompTest -j4 > build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R 'TakeLaneTest|TakeLaneCompTest' --output-on-failure > test-1.log 2>&1` EXIT=0 ("100% tests passed out of 2")
- `cd build/tests && ./TakeLaneTest canSelectRejectsSlipsOutsideTheTickRange takeAtRejectsOverflowingSlipLoadedFromProject resolveSourceRejectsOverflowingSlipLoadedFromProject > test-2.log 2>&1` EXIT=0 ("Totals: 5 passed, 0 failed")
- `git merge-base --is-ancestor c20f92ea59 HEAD` EXIT=0

## Self-check
- Red/green: no product change, so none applies. The existing tests pass on the current code (`test-2.log`).
- Determinism: the tests use fixed ticks and a hand-built DOM; no timers or threads.
- Complete: all slip additions use `addSlipToTick`; `resolve()` does no arithmetic.
- No collateral damage: nothing changed.

Delegation: Haiku ran the build, both test runs and the ancestry check; I read the test log tails myself.
