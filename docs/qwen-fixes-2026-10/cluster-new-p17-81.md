FIXED

# Cluster new-p17-81: LocklessList destroys an element before validating the free

Verdict: **FIXED** (round 2; round 1 was sent back for a regression this report covers).

## The defect (REAL)

`include/LocklessList.h:107-110` at the branch base (`8e48d6bd3`):

```cpp
	void free( Element * e )
	{
		std::destroy_at(e);
		m_allocator->free( e );
	}
```

`LocklessAllocator::free()` is the function that validated the pointer and rejected a
duplicate (`Invalid pointer`, `Block not in use`), and every one of those checks ran
*after* the destructor. A second `free()` of the same element therefore ran `~T()` on an
object whose lifetime had ended on the first free, and a foreign pointer destroyed
whatever object it addressed. The engine's four call sites free each element once
(`src/core/AudioEngine.cpp:1106`, `:1359`, `:1880`, `:1956`), so with the engine's own
`T = PlayHandle *` the defect was latent; the container is generic and cluster new-p9-235
added the destructor call together with a non-trivial `T` in
`tests/src/core/AudioEngineTeardownTest.cpp`, which is where it is reachable.

## What round 1 got wrong (the send-back)

Round 1 validated and claimed before the destructor, but kept **two** bitmaps: an in-use
bitmap and a claim bitmap. `finishFree()` then had to release two words in some order
(`src/core/LocklessAllocator.cpp:218-227` at commit `104a657baf`):

```cpp
	m_freeState[set].fetch_and(~mask);   // block is allocatable now
	++m_available;
	m_releaseStepHook(...);              // test seam
	m_claimState[set].fetch_and(~mask);  // claim cleared last
```

Between the first and the last line the block is allocatable while the previous owner's
claim is still set. An `alloc()` that takes it there gives it to a new owner whose
perfectly valid `claimFree()` then meets that claim, is rejected, and the block is never
returned to the pool — the leak the reviewer reproduced with a racing loop (and the
reason `claimFree` at `:199` could reject a legitimate free). No ordering of two separate
words fixes that: whichever is cleared first, one of the two states is briefly wrong.

## The fix (round 2)

One **ownership word per block**, moved between three states by a single
compare-exchange, so no transition can be observed half-done:

- `include/LocklessAllocator.h:77-82` — `BlockFree` / `BlockInUse` / `BlockDestroying`.
- `include/LocklessAllocator.h:95`, `src/core/LocklessAllocator.cpp:83` — the array is
  sized one word per block and allocated/released with the pool (the claim bitmap is
  gone).
- `src/core/LocklessAllocator.cpp:156` — `alloc()` takes the in-use bit and *then* stores
  `BlockInUse`, so a stale free is rejected by the ownership word and can never unpick
  the new owner.
- `src/core/LocklessAllocator.cpp:196-214` — `claimFree()`: `BlockInUse ->
  BlockDestroying` in one CAS; a block that is already being destroyed is rejected
  (concurrent duplicate free), and `BlockFree` is rejected with the same
  `Block not in use` diagnostic a duplicate free always had.
- `src/core/LocklessAllocator.cpp:218-235` — `finishFree()`: `BlockDestroying ->
  BlockFree` in one CAS, then `releaseBlock()`.
- `src/core/LocklessAllocator.cpp:238-246` — `releaseBlock()` clears the in-use bit and
  counts the block **last**, so the block becomes allocatable only after its ownership is
  free again. A new owner can therefore never meet the previous owner's claim.
- `include/LocklessList.h:114-121` — unchanged from round 1: claim → `std::destroy_at` →
  finish; list teardown (`:58`) takes the same path.
- `src/core/LocklessAllocator.cpp:166-181` — `free()` (the one-shot path used by
  `push`'s construction-failure branch, `include/LocklessList.h:78`) moves the ownership
  word the same way and keeps its two diagnostics.

Realtime: `free()` runs on the audio thread through `AudioEngine::renderAudio`
(`src/core/AudioEngine.cpp:1106`). The new code is lock-free compare-exchanges and one
atomic store — no allocation, no lock, no wait. The release-step seam
(`include/LocklessAllocator.h:65-66`, called at `src/core/LocklessAllocator.cpp:229-231`)
is one pointer load in the product and is null unless a test sets it.

## Regressions (both red/green proven in this session)

1. **The original defect** — `locklessListRejectsADuplicateFreeWithoutDestroyingAgain`
   (`tests/src/core/AudioEngineTeardownTest.cpp:468-495`), unchanged from round 1. With
   `include/LocklessList.h` restored to the branch base `8e48d6bd3` (destroy before
   validate) it fails at line 482; with the fixed header it passes. Logs `test-7.log`
   (exit 8) and `test-8.log` (exit 0).
2. **The round-1 regression** — `locklessAllocatorDoesNotHandOutABlockBeingReleased`
   (`tests/src/core/AudioEngineTeardownTest.cpp:504-531`) with the hook at `:170-191`.
   The release-step seam runs `alloc()`, then the new owner's `claimFree()`/`finishFree()`,
   **inside** the old owner's `finishFree()`, on the same thread. The case asserts that
   the block being released is not handed out there, and that whatever *is* handed out can
   be freed. With the round-1 order restored (`fix.patch` reversed) it fails at line 523;
   with the ownership word it passes. Logs `test-5.log` (exit 8) and `test-6.log`
   (exit 0).

Neither case uses a clock, a sleep, a second thread or a retry loop: the interleaving is
executed by the seam at the exact boundary, and the block under test is the lowest free
block of a one-set pool, so the addresses are fixed.

## Test matrix

- normal path: push/pop/free a non-trivial element, and the allocator's
  alloc/claim/finish/free cycle (both cases above plus
  `locklessListConstructsAndDestroysFreedValues`).
- failure path: duplicate free rejected without destroying (`:468`), a foreign pointer
  rejected with `Invalid pointer` (same validation, `blockIndex`,
  `src/core/LocklessAllocator.cpp:249`).
- exhaustion: `exhaustedListReportsFailureWithoutLosingEntries` (capacity 32, 33rd push
  fails, slots reused).
- reconfiguration/teardown: `locklessListDestroysValuesStillLinkedAtTeardown` (list
  teardown through the guarded path).
- audio thread: only atomic compare-exchange/store/fetch in `free()`, `claimFree()`,
  `finishFree()`, `releaseBlock()` and `alloc()`; no allocation, lock, wait or log.
- platforms: no platform-specific API (the file's `ffs` shim is untouched); the new code
  is C++20 `<atomic>` only.

## Commands and exit codes (this session's logs, `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-81.r2/logs`)

| Step | Exact command | Exit | Log |
|---|---|---:|---|
| Build the seam commit (product + test) | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-1.log` |
| Existing tests on the seam commit | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 0 | `test-1.log` |
| Build with the new interleaving case, round-1 protocol | `cmake --build build --target AudioEngineTeardownTest -j4` | 0 | `build-2.log` |
| RED: round-1 protocol hands the block out mid-release | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 8 | `test-2.log` (13 passed, 1 failed at line 523) |
| Build app + affected targets with the fix | `cmake --build build --target zene AudioEngineTeardownTest ArrayVectorTest AudioBusPlayHandleQueueTest -j4` | 0 | `build-3.log` |
| GREEN, ctest family | `cd build/tests && ctest -R '^(AudioEngineTeardownTest\|ArrayVectorTest\|AudioBusPlayHandleQueueTest)$' --output-on-failure` | 0 | `test-3.log` (3/3) |
| GREEN, the five lockless cases directly | `cd build/tests && QT_QPA_PLATFORM=offscreen ./AudioEngineTeardownTest locklessAllocatorDoesNotHandOutABlockBeingReleased locklessListRejectsADuplicateFreeWithoutDestroyingAgain locklessListConstructsAndDestroysFreedValues locklessListDestroysValuesStillLinkedAtTeardown exhaustedListReportsFailureWithoutLosingEntries` | 0 | `test-4.log` (7 passed; `Block not in use` printed for both duplicate-free rejections) |
| 4b: save the protocol diff | `git diff -- include/LocklessAllocator.h src/core/LocklessAllocator.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 4b: reverse-apply it | `git apply -R logs/fix.patch` | 0 | |
| 4b: rebuild without it | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-4.log` |
| 4b: RED without it | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 8 | `test-5.log` (13 passed, 1 failed at line 523) |
| 4b: re-apply it | `git apply logs/fix.patch` | 0 | |
| 4b: rebuild with it | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-5.log` |
| 4b: GREEN with it | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 0 | `test-6.log` (1/1) |
| Original-bug proof: base header restored | `git show 8e48d6bd3:include/LocklessList.h > include/LocklessList.h` | 0 | |
| Original-bug proof: rebuild | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-6.log` |
| Original-bug proof: duplicate-free case RED | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 8 | `test-7.log` (13 passed, 1 failed at line 482) |
| Original-bug proof: restore the fixed header | `cp logs/LocklessList.fixed.h include/LocklessList.h` (`git diff --stat -- include/LocklessList.h` empty) | 0 | |
| Original-bug proof: rebuild | `cmake --build build --target zene AudioEngineTeardownTest -j4` | 0 | `build-7.log` |
| Original-bug proof: GREEN | `cd build/tests && ctest -R '^AudioEngineTeardownTest$' --output-on-failure` | 0 | `test-8.log` (1/1) |
| Engine render path, build | `cmake --build build --target AudioEngineNullRenderTest AudioEngineProfilerTest -j4` | 0 | `build-8.log` |
| Engine render path, test | `cd build/tests && ctest -R '^(AudioEngineNullRenderTest\|AudioEngineProfilerTest)$' --output-on-failure` | 0 | `test-9.log` (2/2, no `LocklessAllocator` leak warning) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`, every row PASS |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  The product change of this round is the ownership word; `fix.patch` (protocol only, the
  seam is its own commit `104a657baf`) reversed → build exit 0, ctest exit **8**
  (`test-5.log`: `FAIL! ... locklessAllocatorDoesNotHandOutABlockBeingReleased()
  '!Obs::releasedBlockHandedOut' returned FALSE`, 13 passed / 1 failed); re-applied →
  build exit 0, ctest exit **0** (`test-6.log`, 1/1). The preserved duplicate-free case
  is additionally proven against the branch base header this session: exit **8**
  (`test-7.log`, line 482) and exit **0** after restoring (`test-8.log`).
- **The test is deterministic.** No clock, sleeps, retry loops or second thread. The
  release-step seam calls `alloc()`, `claimFree()` and `finishFree()` on the same thread
  at the exact boundary the race needs ("after ownership is released, before the block
  returns to the pool"), and the pool has one set of 32 blocks so the lowest free block
  is a fixed address: the interleaving is executed, not hoped for.
- **The fix is at the cause and complete.** The cause of round 1's regression was a
  release split across two atomic words; the ownership word makes each transition one
  compare-exchange and orders the release as *ownership free → in-use bit cleared →
  counted*, so a block cannot be reused while an old claim can reject its new owner.
  Callers and siblings checked: `LocklessList::free` (`include/LocklessList.h:114-121`)
  and teardown (`:58`) use claim → destroy → finish; `push`'s construction-failure branch
  (`:78`) uses the one-shot `free()`; `LocklessAllocator::alloc()`
  (`src/core/LocklessAllocator.cpp:128-162`) records the ownership it hands out;
  `LocklessAllocatorT<T>` forwards `claimFree`/`finishFree`
  (`include/LocklessAllocator.h:129-137`); the engine's four free sites are unchanged
  (signature and order); `ArrayVectorTest`'s constructor-validation cases still pass.
- **No collateral damage.** `free()` keeps its validation, its two messages and its
  effect; `claimFree()` still rejects exactly a foreign pointer, a block that is not in
  use (duplicate free) and a free already in progress — the reviewer's case (a *new
  owner* after reuse) is now accepted because the claim is gone before the block is
  reusable. No save format, model, undo or command changed. The engine render path passes
  (`test-9.log`, 2/2) with no "elements still allocated" warning, so no block is left
  claimed. Old projects are untouched: nothing serialised changed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — verdict FIXED, defect quoted above
  at `include/LocklessList.h:107-110` of `8e48d6bd3`.

## Other findings

- `m_available` is still incremented after the in-use bit is cleared
  (`src/core/LocklessAllocator.cpp:238-246`, the same order the base code had). A
  concurrent `alloc()` that takes the block inside that window can leave the counter one
  too high, and a later `alloc()` could then scan for a block that does not exist. It is
  pre-existing, it is not made worse here, and closing it needs the count and the bitmap
  in one atomic word (or a bounded scan in `alloc()` that gives its reservation back). It
  is not part of this finding; recorded for the mixer/allocator audit.
- `src/core/AudioEngine.cpp:1876-1880` unlinks a staged element by writing the live list's
  `next` pointers and then frees it; safe only because the caller holds the engine-change
  lock. Noted for the same audit.
