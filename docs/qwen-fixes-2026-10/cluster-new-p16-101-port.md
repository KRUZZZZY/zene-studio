FIXED

new-p16-101-port: FIXED

## Verdict

REAL. This is a PORT job: the accepted fix on `bugs/qwen-new-p16-101`
(commit `91090b48e8`, "fix(cluster new-p16-101): validate LocklessAllocator free()
pointers by integer range before computing offsets") is re-applied by hand on this
branch. The bug is still live here at the shared validation helper, which now
serves `free()`, `claimFree()` and `finishFree()` and still subtracted
`m_pool` from an arbitrary pointer before any range check.

## Evidence (file:line on this branch)

Before the fix, `src/core/LocklessAllocator.cpp:249-263`:

```cpp
ptrdiff_t diff = (const char *)ptr - m_pool;
if( diff < 0 || diff % (ptrdiff_t)m_elementSize )
{
    return false;
}
```

For `nullptr` or a foreign pointer that subtraction is undefined behaviour in C++
(the operands do not point into the same array, and the difference need not fit
`ptrdiff_t`). A flat-address-space build happens to round-trip it and then reject
the pointer, which is why the old `free()` appeared to work while relying on UB.

After the fix, `src/core/LocklessAllocator.cpp:250-268`:

```cpp
const auto address = reinterpret_cast<std::uintptr_t>( ptr );
const auto poolAddress = reinterpret_cast<std::uintptr_t>( m_pool );
const size_t poolSize = m_capacity * m_elementSize;
if( address < poolAddress || address - poolAddress >= poolSize
    || ( address - poolAddress ) % m_elementSize )
{
    return false;
}
index = ( address - poolAddress ) / m_elementSize;
```

`<cstdint>` is included at `src/core/LocklessAllocator.cpp:29`. The constructor
already rejects dimensions whose pool byte count overflows `size_t` or outgrows
`ptrdiff_t` (`src/core/LocklessAllocator.cpp:62-77`), so `poolSize` and the
unsigned differences cannot wrap for an allocator that exists. A pointer below
the pool, at/after the pool end, or not element-aligned is rejected without any
pointer subtraction; only then is the block index computed. The existing
`Invalid pointer` and `Block not in use` diagnostics and all state transitions
are unchanged.

### Callers and siblings checked

- `free()` (`src/core/LocklessAllocator.cpp:166-181`), `claimFree()`
  (`:196-215`) and `finishFree()` (`:218-235`) all validate through
  `blockIndex()`, so the single fix covers every entry point that used the
  subtraction; no caller was left on the old path.
- `LocklessAllocatorT<T>::free/claimFree/finishFree`
  (`include/LocklessAllocator.h:124-137`) forward to those methods unchanged.
- `LocklessList<T>` (`include/LocklessList.h`) frees only elements its own
  allocator returned; valid frees behave exactly as before.
- `alloc()` (`src/core/LocklessAllocator.cpp:128-161`) only forms `m_pool + ...`
  inside the pool array; no subtraction to fix.
- No header declaration changed, so no rebuild beyond the targets rebuilt in
  this session was required.

## Regression test

`tests/src/core/LocklessAllocatorPointerTest.cpp` (new fork-NEW test, registered
in `tests/fork-sources.txt` and `tests/all-sources.txt`; the standalone target is
registered in `tests/CMakeLists.txt` and declared in
`tests/upstream-modifications.txt`).

The test is a standalone target (not an `LMMS_TESTS` entry) that compiles the
real `src/core/LocklessAllocator.cpp` without linking `lmmsobjs`, avoiding a
duplicate `LocklessAllocator.cpp.o`. On Linux GCC/Clang it is built with
`-fsanitize=address,pointer-subtract` and runs with
`ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:detect_invalid_pointer_pairs=2:use_sigaltstack=0`,
so the old cross-object pointer subtraction is a deterministic
`invalid-pointer-pair` abort. Elsewhere the same cases pin rejection
functionally.

Cases:

- normal path / exhaustion: `everyBlockAllocatesAndAFreedBlockComesBack()` —
  every block allocates distinctly, exhaustion returns null, a freed block
  comes back at the same address.
- failure path: `invalidPointersAreRejectedWithoutTouchingAllocationState()` —
  foreign heap block, stack block, `nullptr`, address before pool, one-past-end,
  beyond-end and two misaligned interior addresses are rejected; afterwards
  exactly the remaining blocks allocate and are disjoint from the held blocks.
- unused block: `freeingAnUnusedBlockDoesNotCreateCapacity()` — a duplicate
  free does not create capacity.
- sibling entry points: `twoPhaseFreeRejectsInvalidPointersWithoutClaiming()` —
  `claimFree()` and `finishFree()` reject null/foreign pointers without
  subtracting them from the pool, and a valid claim/finish/alloc cycle still
  works.

All cases are deterministic: single-threaded, no clock, no sleep, no retry loop,
no injected allocation failure.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-101-port.r2/logs`

| Step | Command | EXIT | Log |
|---|---|---:|---|
| Build before configure | `cmake --build build --target LocklessAllocatorPointerTest -j4` | 2 (target not yet configured) | `build-1-red.log` |
| Configure new target | `cmake --build build --target cmake_check_build_system -j4` | 0 | `configure-1.log` |
| RED build (unfixed product) | `cmake --build build --target LocklessAllocatorPointerTest -j4` | 0 | `build-2-red.log` |
| RED run (unfixed product) | `cd build/tests && ctest -R '^LocklessAllocatorPointerTest$' --output-on-failure` | **8** | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene LocklessAllocatorPointerTest ArrayVectorTest AudioEngineTeardownTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `cd build/tests && ctest -R '^(LocklessAllocatorPointerTest\|ArrayVectorTest\|AudioEngineTeardownTest)$' --output-on-failure` | **0** (3/3) | `test-2-green.log` |
| 4b save product diff | `git diff -- src/core/LocklessAllocator.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b reverse-apply | `git apply -R .../logs/fix.patch` | 0 | |
| 4b build without fix | `cmake --build build --target LocklessAllocatorPointerTest -j4` | 0 | `build-4-negctl-reversed.log` |
| 4b RED without fix | `cd build/tests && ctest -R '^LocklessAllocatorPointerTest$' --output-on-failure` | **8** | `test-3-negctl-reversed.log` |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 | |
| 4b build with fix | `cmake --build build --target zene LocklessAllocatorPointerTest ArrayVectorTest AudioEngineTeardownTest -j4` | 0 | `build-5-negctl-restored.log` |
| 4b GREEN with fix | `cd build/tests && ctest -R '^(LocklessAllocatorPointerTest\|ArrayVectorTest\|AudioEngineTeardownTest)$' --output-on-failure` | **0** (3/3) | `test-4-negctl-restored.log` |
| Gates (before staging new files) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `feature-check-1.log` |
| Gates (after writing report and staging new files) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `feature-check-2.log` |

RED evidence (`test-1-red.log` and `test-3-negctl-reversed.log`):
`AddressSanitizer: invalid-pointer-pair` aborts inside
`lmms::LocklessAllocator::free(void*)` on the first foreign-allocation free,
with the 64-byte foreign region and the 512-byte pool region both printed.

`feature-check-1.log` failed only because the new test file was still untracked
(so `git ls-files` in the all-sources recipe did not yet list it) and the report
file did not yet exist (so its fork-sources entry was stale); `no-upstream-
regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` and
`file-length` all passed. After writing this report and staging the new files,
`feature-check-2.log` passed every gate (`RESULT: PASS`).

## Self-check

1. **Regression fails without the product change and passes with it.**
   RED: `test-1-red.log` EXIT=8, ASan `invalid-pointer-pair` in
   `LocklessAllocator::free`. Negative control in the prescribed form:
   `git diff -- src/core/LocklessAllocator.cpp > .../fix.patch` EXIT=0,
   `git apply -R .../fix.patch` EXIT=0, rebuild EXIT=0
   (`build-4-negctl-reversed.log`), run EXIT=8
   (`test-3-negctl-reversed.log`, same ASan invalid-pointer-pair);
   `git apply .../fix.patch` EXIT=0, rebuild EXIT=0
   (`build-5-negctl-restored.log`), run EXIT=0 (`test-4-negctl-restored.log`,
   3/3 including the existing `ArrayVectorTest` and `AudioEngineTeardownTest`).
2. **Deterministic.** Single-threaded, no wall-clock timing, sleeps, races or
   retry loops. The seam is AddressSanitizer's `pointer-subtract` check with
   `detect_invalid_pointer_pairs=2` on the real TU, which turns the undefined
   cross-object subtraction into a deterministic abort; fabricated addresses
   are built with integer arithmetic in the test, never by subtracting unrelated
   pointers there.
3. **Fix at the cause and complete.** The cause is the validating subtraction in
   `blockIndex()` (`src/core/LocklessAllocator.cpp:250-268`). Every user of it
   (`free()`, `claimFree()`, `finishFree()`) now gets integer range/alignment
   validation; all callers and `LocklessAllocatorT<T>` forwarders were checked
   and unchanged. `alloc()` has no invalid-pointer subtraction.
4. **No collateral damage.** Valid allocations and frees behave exactly as
   before (normal-path and unused-block slots, plus `ArrayVectorTest` and
   `AudioEngineTeardownTest` pass in `test-2-green.log` and
   `test-4-negctl-restored.log`). No project/save data changes. The integer
   range check accepts precisely the aligned in-pool addresses the old check
   accepted, so no legitimate caller is newly rejected. No new control command,
   undo step or file format change.
5. **Realtime/audio thread.** No allocation, lock, wait, signal or new log line
   is added; the only logging remains the pre-existing `Invalid pointer` /
   `Block not in use` `fprintf`s on the existing rejection paths. The
   standalone test's ASan instrumentation is test-only and not compiled into
   the product targets.
6. **Registration.** `tests/src/core/LocklessAllocatorPointerTest.cpp` is a new
   fork file listed in `tests/fork-sources.txt` and `tests/all-sources.txt`;
   `src/core/LocklessAllocator.cpp` and `tests/CMakeLists.txt` are inherited
   files declared in `tests/upstream-modifications.txt`; this report is listed
   in `tests/fork-sources.txt`. All list files end with a newline.
7. **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: verdict FIXED, the
   subtraction was live at `src/core/LocklessAllocator.cpp:250-263` and the RED
   run aborted there.
8. **New functions complexity / file length.** `blockIndex()` is a small
   range/alignment check; new test slots are small deterministic QTest cases.
   `feature-check-1.log` reported no new overflow in `complexity` or
   `file-length`.

## Other findings

- The `blockIndex()` helper is the only pointer subtraction in this allocator;
  no other pointer-subtraction sibling was found in scope. Pre-existing
  diagnostics and the destructor's live-block warning are unchanged.
