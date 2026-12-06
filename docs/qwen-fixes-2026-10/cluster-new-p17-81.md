FIXED

# Cluster new-p17-81: LocklessList destroys an element before validating the free

Verdict: **FIXED**

## The defect (REAL)

`include/LocklessList.h:107-110` on `HEAD` before this change:

```cpp
	void free( Element * e )
	{
		std::destroy_at(e);
		m_allocator->free( e );
	}
```

`LocklessAllocator::free()` is the function that validates the pointer and rejects a
duplicate, and on `HEAD` (`src/core/LocklessAllocator.cpp:159-183`) every one of those
checks ran *after* the destructor: the range/alignment test (`diff < 0 || diff %
m_elementSize`), the `offset >= m_capacity` test, and the `fetch_and(~mask)` test that
answers `Block not in use` for a block that is already free. So a second `free()` of the
same element ran `~T()` on an object whose lifetime ended on the first free, and a
pointer that is not a block of the pool destroyed whatever object it addressed — the
allocator's rejection arrived too late to matter. That is the finding's line 88
(historical), still live at line 109 before this change.

The engine's four call sites free each element exactly once
(`src/core/AudioEngine.cpp:1106`, `:1359`, `:1880`, `:1956`), so with the engine's own
`T = PlayHandle *` (trivially destructible) the defect is latent; the container is
generic, and cluster new-p9-235 added the destructor call together with a non-trivial
`T` (`LifetimeProbe`) in `tests/src/core/AudioEngineTeardownTest.cpp`, which is where it
becomes reachable. The contract is the class's own: `free()` takes an element obtained
from this list, and the allocator documents what it does with anything else ("Invalid
pointer", "Block not in use").

## The fix

Two-phase free, so the block is validated and claimed *before* the destructor and stays
unallocatable *while* it runs:

- `include/LocklessAllocator.h:53-54` declares `claimFree()` / `finishFree()`;
  `:67` adds the claim bitmap; `:99-107` forwards both through the typed
  `LocklessAllocatorT<T>` wrapper.
- `src/core/LocklessAllocator.cpp:189-212` — `claimFree()` validates the pointer,
  claims the block with `fetch_or` on the claim bitmap (a concurrent duplicate free of
  the same block is answered `false` without touching anything), and rejects a block
  that is not in use with the same `Block not in use` diagnostic as before.
- `src/core/LocklessAllocator.cpp:214-227` — `finishFree()` clears the in-use bit,
  returns the block to `m_available`, and clears the claim. The in-use bit stays SET
  until this call, so `alloc()` cannot hand the block out while the destructor runs
  (this is why the claim is not simply "clear the bit early").
- `include/LocklessList.h:114-121` — `free()` is now claim → destroy → finish; a rejected
  claim returns before `std::destroy_at`.
- `include/LocklessList.h:58` — list teardown uses the same guarded `free()` instead of
  its own destroy-then-free copy.
- `src/core/LocklessAllocator.cpp:163-183` — `free()` keeps its exact behaviour and its
  two diagnostics; its inline pointer validation moved into `blockIndex()`
  (`:229-243`) so `claimFree()` validates identically. `alloc()` is untouched.
- `src/core/LocklessAllocator.cpp:83` / `:103` — the claim bitmap is allocated with the
  pool and released with it.

Realtime: `free()` runs on the audio thread through `AudioEngine::renderAudio`
(`src/core/AudioEngine.cpp:1106`). The new code is two lock-free atomic RMWs and one
atomic load — no allocation, no lock, no wait, and no new logging (the two `fprintf`
calls are the ones `free()` already had, on the same error paths). The claim bitmap is
allocated once, in the list's constructor, on the thread that builds the engine.

## Regression test

`tests/src/core/AudioEngineTeardownTest.cpp:427-458` —
`locklessListRejectsADuplicateFreeWithoutDestroyingAgain`: push a `LifetimeProbe`, pop
the element, free it once (exactly one destruction), free it again (the duplicate must
be rejected before the destructor runs: still exactly one destruction), then prove the
rejected free left no claim behind — the slot is reusable, the reused element is the
same block, and its free destroys exactly once, and its duplicate too.

The case is deterministic: a fixed capacity of 1 (one pool set, so the only block is
the one under test), no clock, no sleeps, no threads — the duplicate free is driven
directly, and the "no claim left behind" half is a plain second free.

An earlier draft of this test also asserted that a `push()` issued from the value's own
destructor must fail. That assertion was wrong, not weak: `LocklessAllocator` rounds its
capacity up to `align(nmemb, sizeof(int) * 8)` (`src/core/LocklessAllocator.cpp:66`),
so a capacity-1 list has 31 other blocks and the push legitimately succeeds. The case
was withdrawn rather than relaxed; nothing else in the suite was touched.

## Commands and exit codes (copied from the logs in the run's log folder)

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Baseline build | `cmake --build build --target AudioEngineTeardownTest -j4` | 0 | `build-1.log` |
| Baseline test | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 0 | `test-1.log` (1/1 passed) |
| Build with the new case, before the fix | `cmake --build build --target AudioEngineTeardownTest -j4` | 0 | `build-3.log` |
| RED on the unfixed tree | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 8 | `test-3.log` (12 passed, 1 failed: the new case; `destructions` 3 vs 2 at line 468) |
| Build the fix (app + affected targets) | `cmake --build build --target zene AudioEngineTeardownTest ArrayVectorTest AudioBusPlayHandleQueueTest -j4` | 0 | `build-4.log` |
| GREEN, ctest family | `cd build/tests && ctest -R '^(AudioEngineTeardownTest\|ArrayVectorTest\|AudioBusPlayHandleQueueTest)$' --output-on-failure` | 0 | `test-4.log` (3/3 passed) |
| GREEN, the four LocklessList cases directly | `cd build/tests && QT_QPA_PLATFORM=offscreen ./AudioEngineTeardownTest locklessListRejectsADuplicateFreeWithoutDestroyingAgain locklessListConstructsAndDestroysFreedValues locklessListDestroysValuesStillLinkedAtTeardown exhaustedListReportsFailureWithoutLosingEntries` | 0 | `test-5.log` (6 passed, 0 failed) |
| Save the product patch | `git diff -- include/LocklessList.h include/LocklessAllocator.h src/core/LocklessAllocator.cpp > logs/fix.patch` | 0 | `fix.patch` |
| Reverse-apply it | `git apply -R logs/fix.patch` | 0 | |
| Rebuild without the fix | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-5.log` |
| RED again, without the fix | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 8 | `test-6.log` (12 passed, 1 failed: the new case) |
| Re-apply the fix | `git apply logs/fix.patch` | 0 | |
| Rebuild with the fix | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-6.log` |
| GREEN again | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 0 | `test-7.log` (1/1 passed) |
| Engine render path, build | `cmake --build build --target AudioEngineNullRenderTest AudioEngineProfilerTest -j4` | 0 | `build-7.log` |
| Engine render path, test | `cd build/tests && ctest -R '^(AudioEngineNullRenderTest\|AudioEngineProfilerTest)$' --output-on-failure` | 0 | `test-8.log` (2/2 passed; no `LocklessAllocator` leak warning) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` — every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-81.r1/logs`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverse-applied `fix.patch`: `cmake --build` exit 0, `ctest -R '^AudioEngineTeardownTest$'`
  exit **8** (`test-6.log`: `FAIL! : ...locklessListRejectsADuplicateFreeWithoutDestroyingAgain()
  Compared values are not the same`, 12 passed / 1 failed). Patch re-applied: build exit 0,
  ctest exit **0** (`test-7.log`, 1/1 passed). The earlier run on the untouched tree
  (`test-3.log`) shows the same single failure.
- **The test is deterministic.** No clock, no sleeps, no threads, no injected timestamps:
  it drives `free()` twice on one element of a capacity-1 list (one pool set, so the block
  is unambiguous) and counts `LifetimeProbe` destructions, then reuses the same block to
  show the rejected free left no claim behind. The counters are static ints in the test,
  reset in the case.
- **The fix is at the cause and complete.** Callers and siblings checked:
  `LocklessList::free` call sites `src/core/AudioEngine.cpp:1106`, `:1359`, `:1880`,
  `:1956` (each unlinks/pops first and frees once; signature unchanged);
  `LocklessList::push`'s construction-failure path (`include/LocklessList.h:78`) frees a
  block that was allocated and never claimed — unchanged; `~LocklessList`
  (`include/LocklessList.h:53-62`) now takes the same path instead of its own
  destroy-then-free copy; `LocklessAllocator::alloc()` untouched; the typed wrapper
  `LocklessAllocatorT<T>` forwards both new methods (`include/LocklessAllocator.h:99-107`);
  the only other user of `LocklessAllocator` is `ArrayVectorTest`'s constructor-validation
  cases (passed). `include/LocklessAllocator.h` had no ledger entry before and has one now.
- **No collateral damage.** `free()` keeps its validation, its messages and its effect;
  the new rejection only fires for a pointer that is not a live block of that list (a
  duplicate free or a foreign pointer), which no caller does, so no legitimate caller is
  refused. Nothing serialised changed: no save format, no model, no undo, no command.
  A `free(nullptr)` that used to call `destroy_at(nullptr)` is now reported as
  `Invalid pointer` — no caller passes null. Beyond the `ctest -R` family, the engine's
  render path that frees staged play handles was run: `AudioEngineNullRenderTest` and
  `AudioEngineProfilerTest` pass (`test-8.log`, 2/2) and neither prints the allocator's
  "Destroying with elements still allocated" warning, so no block is left claimed.
  `gates-1.log`: all gate rows PASS, including complexity (no new function over 10) and
  file-length (no new item in the changed files).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED; the
  defect is `include/LocklessList.h:107-110` on `HEAD` as quoted above.

## Other findings

- `LocklessAllocator::free()` clears the in-use bit and only then increments
  `m_available` (`src/core/LocklessAllocator.cpp:174-179`; the same order was there
  before this change). A concurrent `alloc()` that finds that block between the two
  steps leaves the counter one too high, and a later `alloc()` can then spin in its scan
  for a block that does not exist. This is pre-existing and out of scope here: the
  counter and the bitmap cannot be updated together without redesigning the allocator's
  state (a single atomic word holding both, or a claim CAS that alloc also respects).
  `finishFree()` uses the same order as `free()`, so this change does not widen it.
- `src/core/AudioEngine.cpp:1876-1880` unlinks a staged element by writing `next`
  pointers of the live list and then frees it; that splice is only safe because the
  caller holds the engine-change lock. Not this cluster's defect, noted for the mixer
  audit.
