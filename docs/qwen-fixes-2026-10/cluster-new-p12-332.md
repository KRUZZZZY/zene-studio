FIXED

# cluster new-p12-332 — Allocation failures can crash Soundpipe helpers

## Verdict

FIXED (the null-dereference guards were already on the branch; the one remaining defect, a stale
`aux->size` after a failed `sp_auxdata_alloc`, is fixed in commit 9916604615).

The crash guards came from earlier clusters: new-p12-203 (83018848f8), new-p10-533, new-p14-265
(7f480d74c9), new-p10-532 and new-p14-410. Round 1 claimed ALREADY-FIXED, but the round 0
checkpoint also asked that `sp_auxdata_alloc` leave `ptr = NULL, size = 0` on failure. It kept the
previous size (a caller-visible stale state: `size` 123 with `ptr` NULL).

## Fix

`plugins/ReverbSC/base.c:168-172`: on a refused `malloc`, `aux->size = 0` before returning
`SP_NOT_OK`. `ptr` is already NULL from the failed `malloc`; there is no `memset` on the failure path.
Nothing else changes. The only caller (`sp_revsc_init`, `revsc.c:81`) uses a zero-initialised
`aux` and returns `SP_NOT_OK` on failure, so its behaviour is unchanged. `base.c` already has
registration entries in `tests/upstream-modifications.txt` (p12-203 covers `sp_auxdata_alloc`).

## Other guards already present (code references)

| Item | Where |
| --- | --- |
| `sp_createn` checks malloc and calloc, frees the struct, leaves `*spp` NULL | `plugins/ReverbSC/base.c:23-32` |
| `sp_createn` returns `SP_OK` on success | `plugins/ReverbSC/base.c:37-38` |
| `sp_auxdata_free` nulls ptr and size, tolerates null aux | `plugins/ReverbSC/base.c:177-185` |
| `sp_revsc_create` checked calloc | `plugins/ReverbSC/revsc.c:52-60` |
| `sp_revsc_init` returns `SP_NOT_OK` before delay lines when aux alloc fails | `plugins/ReverbSC/revsc.c:81-83` |
| ReverbSC.cpp constructor and `changeSampleRate` use checked `createState`; failed setup leaves the effect bypassed | `plugins/ReverbSC/ReverbSC.cpp:57-61, 73-107, 207-213` |
| `processImpl` passes audio through on a null state | `plugins/ReverbSC/ReverbSC.cpp:152-156` |

The audio thread allocates and frees nothing: `processImpl` only swaps pointers.
`tests/reference/ReverbSC` is untouched.

## Regression test

`ReverbSCInitTest::failedAuxAllocationClearsSize` (`tests/src/plugins/ReverbSCInitTest.cpp:173-181`):
starts with `aux.size = 123`, injects a malloc failure via the file's counter-based allocator seam
(`g_failNextAllocation = 1`), and asserts `SP_NOT_OK`, `ptr == nullptr` and `size == 0`.
It is deterministic: no timing, threads or sleeps.

| Step | Command | EXIT |
| --- | --- | --- |
| RED: reverse fix | `git apply -R $L/fix.patch` | 0 |
| RED build | `cmake --build build --target ReverbSCInitTest -j4 > $L/build-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^ReverbSCInitTest$' --output-on-failure > $L/test-red.log 2>&1` | 8 |
| GREEN: reapply | `git apply $L/fix.patch` | 0 |
| GREEN build | `cmake --build build --target ReverbSCInitTest -j4 > $L/build-green.log 2>&1` | 0 |
| GREEN run (whole family) | `cd build/tests && ctest -R ReverbSC --output-on-failure > $L/test-green.log 2>&1` | 0 |

`$L` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-332.r2/logs`.
RED log: `FAIL! : ReverbSCInitTest::failedAuxAllocationClearsSize() ... Actual (aux.size) : 123, Expected (size_t{0}): 0`; the other 7 test functions passed (`Totals: 7 passed, 1 failed`).
GREEN log: `100% tests passed out of 6` (ReverbSCCreateTest, BaseTest, InitTest, PrecisionTest, PluginStateTest, RawProcessingTest).
Round 1 also showed that removing the allocation checks themselves makes 4 of those 6 fail (`ctest` EXIT 8, `ReverbSCInitTest` SEGFAULT).

## Self-check

- Test fails with the fix reverted and passes with it: RED EXIT=8 (`aux.size` actual 123, expected 0), GREEN EXIT=0; commands in the table above.
- Deterministic: the allocator seam `g_failNextAllocation` is a counter in the test TU that redefines malloc for `base.c`/`revsc.c`; no wall-clock timing, sleeps or races.
- Complete: siblings checked. `sp_auxdata_free` already zeroes size; `sp_createn`, `sp_revsc_create`/`init` and ReverbSC.cpp paths are guarded (table above). The sole `sp_auxdata_alloc` caller is `revsc.c:81`.
- No collateral damage: the success path is unchanged; the failure path only gains `size = 0`; saved projects are not involved (DSP state is rebuilt at load).
- Verdict evidence: code lines in the fix and table above plus the red/green runs.

## Other findings

- `sp_destroy` (`base.c:41`) dereferences `*spp` without a null check. It is not an allocation failure path (the plugin only calls it on a non-null state).
- `sp_auxdata_alloc` overwrites `aux->ptr` without freeing a previous allocation, so calling it twice on a live aux leaks. The only caller does not do that.

Delegation: Haiku ran the red and green builds and ctest runs (reverse-apply and reapply of `fix.patch`) and reported exit codes and the failing assertion; I re-read the red and green log tails myself.
