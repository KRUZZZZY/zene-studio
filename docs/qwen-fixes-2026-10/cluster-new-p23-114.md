ALREADY-FIXED

# cluster new-p23-114 - HelpersSSE `multiplyAddSSE` / `multiplyMulSSE` gain alignment guard

## Decision and code evidence

The finding describes a real defect in the pre-fix code, but this branch already carries the
fix, and so does the shared train base. No product file was changed in this session.

The reported condition was `unaligned<ByteAlignment>(input, output)`, which let the vector loop
issue a 16-byte aligned load from `gain`. Both sites now include `gain`:

| Site | Guard (fixed) | Aligned `gain` load it protects |
|---|---|---|
| `multiplyAddSSE` | `plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp:149` - `while (unaligned<ByteAlignment>(input, gain, output) && output < lastAligned)` | `HelpersSSE.cpp:154` - `_mm_add_ps(_mm_mul_ps(_mm_load_ps(gain), _mm_load_ps(input)), mmOut)` |
| `multiplyMulSSE` | `plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp:192` - `while (unaligned<ByteAlignment>(input, gain, output) && output < lastAligned)` | `HelpersSSE.cpp:197` - `_mm_mul_ps(_mm_mul_ps(_mm_load_ps(gain), _mm_load_ps(input)), mmOut)` |

The change landed with commit `1124b6518f` "Fix cluster new-p23-113 SSE alignment checks"
(`git show 1124b6518f -- plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp` shows exactly
these two conditions gaining `gain`, plus `divisor` in `divideSSE` at `HelpersSSE.cpp:130`).
That commit is already on this branch and on the base this lane is cut from:

- `git merge-base --is-ancestor 1124b6518f HEAD` - EXIT=0.
- `git merge-base --is-ancestor 1124b6518f 050/m0-train-55` (the fix base) - EXIT=0.
- `git show 050/m0-train-55:plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp | sed -n '149p;192p'` - EXIT=0, and both printed lines are the guarded form above. The defect is therefore not present anywhere on the train line, not just on this lane.

Why the guard belongs inside the helper: the `SIMDDispatch<float>` members for these operations
(`SIMDHelpers.cpp:30` `multiplyAdd`, `SIMDHelpers.cpp:32` `multiplyMul`) default to the scalar
functions (`SIMDHelpers.cpp:165,167` `setStatus(..., false)`). `SIMDDispatch<float>::setStatus`
(`SIMDHelpers.cpp:63`) re-points them to `opname##AVX` when `info.has_avx()`
(`SIMDHelpers.cpp:100-101`) and to `opname##SSE` when `info.has_sse()`
(`SIMDHelpers.cpp:108-109`) - a CPU-capability test with no pointer-alignment test anywhere.
Once enabled, every call reaches `*SSE` with whatever alignment the caller passes, so the
per-call pointer check in the helper is the only correct place for it. The regression test calls
the helper directly to force that implementation.

Regression coverage already exists: `tests/src/plugins/SfzSimdHelperAlignmentTest.cpp:70`
(`unalignedGainWithAlignedInputAndOutputIsSafeForMultiplyAdd`, calling
`multiplyAddSSE(gainStorage.data() + 1, ...)` at line 78) and
`tests/src/plugins/SfzSimdHelperAlignmentTest.cpp:89`
(`unalignedGainWithAlignedInputAndOutputIsSafeForMultiplyMul`, calling `multiplyMulSSE(...)` at
line 97). It landed with the same commit and is registered in `tests/CMakeLists.txt:2193`
(cTest id 758).

## Regression matrix

| Case | Deterministic input and expected result |
|---|---|
| Normal vector path | `divideSSE` with 16-byte aligned input, divisor and output; eight exact quotients (`alignedBuffersUseVectorPath`). |
| Finding edge case, `multiplyAddSSE` | Aligned `gainInput`/`output`, `gainStorage.data() + 1`; seven samples of `1 + 2` and an untouched `output[7]` sentinel. |
| Finding edge case, `multiplyMulSSE` | Aligned `input`/`output`, `gainStorage.data() + 1`; seven samples of `2 * 3` and an untouched `output[7]` sentinel. |
| Failure / exhaustion / reconfiguration | Not applicable: these are stateless pointer arithmetic helpers with no resource, capacity or configuration state. Zero-length ranges and scalar tails are covered by `scalarAndEmptyRangesAreSafe` and `unalignedInputOrOutputUsesScalarFallback`. |
| Audio-thread constraints | Nothing was added to the audio path in this session. The landed fix only adds two pointer-residue tests ahead of the existing scalar prelude: no allocation, free, lock, wait, I/O or logging; nothing runs on the render thread that did not before. |
| Supported-platform build | Tested configuration: x86_64 `__SSE2__` (`plugins/SfzPlayer/sfizz/src/sfizz/SIMDConfig.h:25-27` sets `SFIZZ_DETECT_SSE2 1`, which `SIMDConfig.h` maps to `SFIZZ_HAVE_SSE2`). Platforms without SSE2 compile the same helper with the `#if SFIZZ_HAVE_SSE2` blocks empty and fall through to the scalar loops. No non-x86 or MSVC build was run here. |

The test is deterministic: fixed `alignas(16)` arrays, fixed `data() + 1` offsets, no sleeps,
no wall-clock assertions. Each unsafe call runs in a child process (`runProbe`) and the parent
asserts normal child exit, so an aligned-load fault becomes an explicit Qt failure instead of a
crash of the test runner.

## Verification evidence

All logs are new numbered files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-114.r1/logs`.

| Check | Exact command and result |
|---|---|
| Build the registered test | From the worktree: `cmake --build build --target SfzSimdHelperAlignmentTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` - EXIT=0 (`logs/build-1.log`). |
| GREEN, fix present | From `build/tests`: `ctest -R SfzSimdHelperAlignmentTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` - EXIT=0, `1/1 Test #758: SfzSimdHelperAlignmentTest ... Passed`. |
| Patch of the landed product change | `git diff 1124b6518f^ 1124b6518f -- plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp > .../logs/fix.patch` - DIFF_EXIT=0. This is the `git diff` of the product file for this finding; the session has no working-tree product change of its own to diff. |
| Reverse it | `git apply -R .../logs/fix.patch` - REVERSE_APPLY_EXIT=0; `git status --short` then showed only ` M plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersSSE.cpp`, and lines 149/192 were back to `unaligned<ByteAlignment>(input, output)`. |
| Rebuild without the fix | `cmake --build build --target SfzSimdHelperAlignmentTest -j4 > .../logs/build-2-red.log 2>&1; echo EXIT=$?` - EXIT=0; the log contains `Building CXX object plugins/SfzPlayer/CMakeFiles/sfzplayer_sfizz.dir/sfizz/src/sfizz/simd/HelpersSSE.cpp.o` and `Linking CXX executable SfzSimdHelperAlignmentTest`, so the reverted code really was compiled. |
| RED | From `build/tests`: `ctest -R SfzSimdHelperAlignmentTest --output-on-failure > .../logs/test-2-red.log 2>&1; echo EXIT=$?` - EXIT=8, `0% tests passed, 1 tests failed out of 1`. Failures (`logs/test-2-red.log`): `FAIL! : ...unalignedGainWithAlignedInputAndOutputIsSafeForMultiplyAdd() ... (probe failed: Received signal 11 (SIGSEGV)`, the same for `...MultiplyMul()`, and the divisor sibling; the three non-faulting cases still `PASS`. |
| Restore | `git apply .../logs/fix.patch` - FORWARD_APPLY_EXIT=0; `git status --short` empty. |
| Rebuild with the fix | `cmake --build build --target SfzSimdHelperAlignmentTest -j4 > .../logs/build-3-green.log 2>&1 && cd build/tests && ctest -R SfzSimdHelperAlignmentTest --output-on-failure > .../logs/test-3-green.log 2>&1; echo CHAIN_EXIT=$?` - CHAIN_EXIT=0, `1/1 ... Passed`. |
| Test family | `cmake --build build --target SfzSimdGainAVXTest -j4 > .../logs/build-4-family.log 2>&1 && cd build/tests && ctest -R 'SfzSimd' --output-on-failure > .../logs/test-4-family.log 2>&1; echo CHAIN_EXIT=$?` - CHAIN_EXIT=0, `2/2` passed (`SfzSimdHelperAlignmentTest`, `SfzSimdGainAVXTest`). |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` - EXIT=0, all eight rows `PASS`, `RESULT: PASS` (`logs/gates-1.log`). |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-114 > .../logs/completion-1.log 2>&1; echo EXIT=$?` - EXIT=0, `RESULT: PASS - submit`, every mechanical row `PASS`; the five ASK items are answered below (`logs/completion-1.log`). |

## Self-check

1. **Regression test fails with the product change reverted, passes with it.** Reverted with
   `git apply -R logs/fix.patch` (REVERSE_APPLY_EXIT=0), rebuilt, and
   `ctest -R SfzSimdHelperAlignmentTest` gave EXIT=8 with
   `FAIL! : ...unalignedGainWithAlignedInputAndOutputIsSafeForMultiplyAdd()` / `...MultiplyMul()`
   each reporting `Received signal 11 (SIGSEGV)` in the probe child (`logs/test-2-red.log`).
   Restored with `git apply logs/fix.patch` (FORWARD_APPLY_EXIT=0), rebuilt, reran: EXIT=0
   (`logs/test-3-green.log`). The test was not modified in this session; the verdict is
   ALREADY-FIXED and the red/green run above proves the existing test still catches the defect.
2. **Determinism.** The test uses fixed `alignas(16)` arrays, `gainStorage.data() + 1` offsets
   and exact expected values plus sentinels; no sleeps, no timing, no threads beyond the
   child-process probe, which is waited on to completion (`QProcess::waitForFinished`). Two
   consecutive runs of the green build both report `Passed` (`logs/test-1.log`, `logs/test-3-green.log`).
3. **Cause and completeness.** Cause: the prelude condition must cover every pointer the
   following `_mm_load_ps` dereferences. Sibling scan of every aligned-load site in
   `HelpersSSE.cpp` (functions listed by `sed -n '/^void /p;/_mm_load_ps/p'`):
   `gainSSE` guard at :111 includes `gain` (load :115); `divideSSE` :130 includes `divisor`
   (:134); `multiplyAddSSE` :149 includes `gain` (:154); `multiplyMulSSE` :192 includes `gain`
   (:197); `readInterleavedSSE` :26 covers `input`, `outputLeft`, `outputRight`; every remaining
   helper (`gain1SSE`, `multiplyAdd1SSE`, `multiplyMul1SSE`, `addSSE`, `add1SSE`, `subtractSSE`,
   `subtract1SSE`, `copySSE`, `cumsumSSE`, `diffSSE`, `clampAllSSE`, ramps) takes a scalar gain
   or loads only `input`/`output`, both guarded. No gain-array aligned-load site is unguarded.
4. **No collateral damage.** No product change was made in this session, so no behaviour,
   save format, limit or check changed; old projects load and render exactly as before. The
   landed fix only adds two pointer-residue checks before the existing scalar prelude, so no
   caller loses a fast path or gains a new rejection.
5. **ALREADY-FIXED evidence.** `HelpersSSE.cpp:149` and `HelpersSSE.cpp:192` both read
   `unaligned<ByteAlignment>(input, gain, output)`; the guard is in commit `1124b6518f`, which
   `git merge-base --is-ancestor` reports as an ancestor of both `HEAD` and `050/m0-train-55`
   (both EXIT=0), and the same two lines print from the train's copy of the file (EXIT=0).

## Other findings

- `plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp:45` has the same omission for
  `gainAVX`: its prelude is `unaligned<ByteAlignment>(input, output)` while
  `HelpersAVX.cpp:49` issues `_mm256_load_ps(gain)`. `tests/src/plugins/SfzSimdGainAVXTest.cpp`
  only drives same-offset pointers (`gain.data() + 1`, `input.data() + 1`, `output.data() + 1`),
  which makes all three pointers misaligned together and therefore never reaches the
  aligned-input/output-with-unaligned-gain case. That is a separate finding in a different
  file, so it is reported here rather than changed.
- Coverage gap, not a defect: the two SSE gain helpers are not exercised with all three
  pointers fully aligned (the fully aligned vector path is covered for `divideSSE` only).
