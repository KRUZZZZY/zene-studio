ALREADY-FIXED

# cluster new-p12-332 — Allocation failures can crash Soundpipe helpers

## Verdict

ALREADY-FIXED on this branch. `sp_createn` and `sp_auxdata_alloc` no longer dereference an
unchecked allocation. The surrounding revsc and ReverbSC code that consumes them is also safe.
Earlier clusters landed the fix: new-p12-203 (83018848f8), new-p10-533, new-p14-265 (7f480d74c9),
new-p10-532 and new-p14-410. Round 0's checkpoint list is already satisfied except for one
optional hardening (see Other findings).

## Evidence (code, current HEAD)

| Checkpoint item | Where | Behaviour |
| --- | --- | --- |
| `sp_createn` checks malloc | `plugins/ReverbSC/base.c:23-26` | `sp == NULL` returns `SP_NOT_OK`, `*spp` already set to NULL at line 15. |
| `sp_createn` checks calloc, frees the struct | `plugins/ReverbSC/base.c:28-32` | `out == NULL` frees `sp`, returns `SP_NOT_OK`; `*spp` stays NULL. |
| `sp_createn` returns `SP_OK` on success | `plugins/ReverbSC/base.c:37-38` | `*spp = sp; return SP_OK;` |
| `sp_auxdata_alloc` checks malloc | `plugins/ReverbSC/base.c:165-176` | null `aux->ptr` returns `SP_NOT_OK` before any `memset`. |
| `sp_auxdata_free` nulls | `plugins/ReverbSC/base.c:177-185` | frees, sets `ptr = NULL`, `size = 0`, tolerates null `aux`. |
| `sp_revsc_create` calloc + check | `plugins/ReverbSC/revsc.c:52-60` | `calloc`, null returns `SP_NOT_OK`. |
| `sp_revsc_init` returns before touching delay lines | `plugins/ReverbSC/revsc.c:81-83` | aux allocation failure returns `SP_NOT_OK` before `init_delay_line`; `initDone` only set after the loop. |
| `sp_revsc_destroy` safe after failed init | `plugins/ReverbSC/revsc.c` (`initDone` guard) | aux is freed only when init completed. |
| ReverbSC.cpp constructor | `plugins/ReverbSC/ReverbSC.cpp:57-61`, `73-107` | `createState` checks `sp_create`, `sp_revsc_create`, `sp_revsc_init`, dcblock pair; any failure destroys the partial state and returns null, leaving the effect bypassed. |
| ReverbSC.cpp `changeSampleRate` | `plugins/ReverbSC/ReverbSC.cpp:207-213` | null replacement keeps the live state. |
| ReverbSC.cpp `processImpl` | `plugins/ReverbSC/ReverbSC.cpp:152-156` | null state or null revsc/dcblk returns with the buffer untouched (pass-through). |
| Registration | `tests/upstream-modifications.txt:821-824` | base.c and ReverbSC.cpp entries with reasons are present (revsc.c entry from new-p12-203 is also registered there). |

Existing allocation-failure tests (all compile the real `base.c`/`revsc.c` against a counting or
one-shot failing allocator): `tests/src/plugins/ReverbSCCreateTest.cpp` (+
`ReverbSCCreateTestAllocator.c`), `ReverbSCInitTest.cpp`, `ReverbSCPrecisionTest.cpp`,
`ReverbSCPluginStateTest.cpp`, `ReverbScAllocationTest.cpp`. `tests/reference/ReverbSC` is untouched.

No product code or test changed in this round, so there is no new regression test: the
existing ones cover every item above.

## Proof the existing tests catch the bug

I temporarily re-introduced the unchecked allocations and reverted them afterwards. The patch
`unfix.patch` is in the log folder. It removes four checks:

- the `malloc` check in `sp_createn`
- the `calloc` check in `sp_createn`
- the `sp_auxdata_alloc` check
- the `sp_revsc_create` and `sp_revsc_init` checks

The 56-line patch was applied, tests were built and run, and it was then reversed. Everything below was run by an assistant and checked by me against the logs.

| Command | EXIT |
| --- | --- |
| `git apply $L/unfix.patch` | 0 |
| `cmake --build build --target ReverbSCInitTest ReverbSCCreateTest ReverbScAllocationTest ReverbSCPluginStateTest ReverbSCBaseTest ReverbSCPrecisionTest ReverbSCRawProcessingTest -j4 > $L/build-red.log 2>&1` | 0 |
| `cd build/tests && ctest -R ReverbSC --output-on-failure > $L/test-red.log 2>&1` (RED) | 8 |
| `git apply -R $L/unfix.patch` | 0 |
| same build, `$L/build-green.log` | 0 |
| `cd build/tests && ctest -R ReverbSC --output-on-failure > $L/test-green.log 2>&1` (GREEN) | 0 |

RED (`test-red.log`): 4 of 6 failed: `ReverbSCCreateTest` (Failed), `ReverbSCInitTest` (SEGFAULT),
`ReverbSCPrecisionTest` (Failed), `ReverbSCPluginStateTest` (Failed). `ReverbSCBaseTest` and
`ReverbSCRawProcessingTest` passed.
GREEN (`test-green.log`): `100% tests passed out of 6`.

`ReverbScAllocationTest` is not matched by the case-sensitive `-R ReverbSC`. It was run separately
(`-R ReverbScAllocationTest`): PASS both with and without the patch (EXIT 0 both). It does not
discriminate, and I do not rely on it.

Final `git status --short` after the green run was empty (checked).

## Self-check

- Test fails with the change reverted, passes with it: no product change this round, so I reverted the already-landed checks instead (`unfix.patch`): RED `ctest -R ReverbSC` EXIT=8 (4 of 6 failed, `ReverbSCInitTest` SEGFAULT); GREEN EXIT=0 (6 of 6 passed). Logs: `test-red.log`, `test-green.log`.
- Deterministic: the tests use a counting or one-shot failing allocator seam (`reverbscTestFailNextMalloc` / `reverbscTestFailNextCalloc` in `ReverbSCCreateTestAllocator.c`, malloc renamed in `ReverbSCInitTest.cpp`). They have no timing, sleeps or threads.
- Complete: callers and siblings checked. `sp_create` delegates to `sp_createn` (`base.c:7`). The only consumers are `sp_revsc_init` (`revsc.c:81`) and `ReverbSC.cpp` `createState` (`:73-107`, used by the constructor `:57` and `changeSampleRate` `:207`). `dcblock.c` was handled by new-p9-115. The audio thread allocates and frees nothing: `processImpl` only swaps pointers (`ReverbSC.cpp:152-156`).
- No collateral damage: no product code changed in this round, so saved projects load exactly as before.
- ALREADY-FIXED evidence: code table above (`base.c:23-38`, `165-185`; `revsc.c:52-60`, `81-90`; `ReverbSC.cpp:73-107`, `152-156`, `207-213`) plus the red/green runs.

## Other findings

- `sp_auxdata_alloc` leaves `aux->size` at its previous value when malloc fails (`ptr` is NULL). The
  only caller zero-initialises the struct, so this cannot misbehave today. Setting `size = 0` on
  failure would be a harmless hardening. I did not change it because behaviour outside the finding
  must not change.
- `sp_destroy` (`base.c:41`) dereferences `*spp` without a null check. It is not an allocation
  failure path (the plugin only calls it on a non-null state).

Delegation: Haiku applied the temporary `unfix.patch`, ran the red and green builds and ctest runs, reverted the patch and reported exit codes and failing test names. I re-read the ctest log tails myself.
