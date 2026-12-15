FIXED

# cluster new-p23-115: HelpersAVX gainAVX omits gain from the unaligned fast-path check

## Decision and code evidence

REAL. `plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp:45` seeds the scalar prologue of
`gainAVX` from `unaligned<ByteAlignment>(input, output)` only, while the aligned loop directly
below it runs `_mm256_load_ps(gain)` (`HelpersAVX.cpp:49`) and `_mm256_store_ps(output)` on every
iteration. With a 32-byte-aligned input and output and a gain array one float past a 32-byte
boundary, the prologue was skipped and the loop performed a 32-byte-aligned load of a misaligned
address. The fixed line includes `gain` in that check:

```c++
    while (unaligned<ByteAlignment>(input, output, gain) && output < lastAligned)
        *output++ = (*gain++) * (*input++);
```

Siblings and callers checked:

- `HelpersSSE.cpp:111` (`gainSSE`) already checks `input, output, gain`, and the other SSE array
  helpers were made whole by cluster new-p23-113 (`divideSSE` at line 130, `multiplyAddSSE` at
  154, `multiplyMulSSE` at 197). The AVX guard is now the same contract as its SSE twin.
- `gain1AVX` (`HelpersAVX.cpp:19`) takes a scalar gain and has no gain pointer, so it is not
  affected; no other function in `HelpersAVX.cpp` loads an array operand.
- `HelpersNEON.cpp` is a 16-line stub with no helper bodies, and its dispatch block in
  `SIMDHelpers.cpp:139-147` is empty; NEON `vld1q`/`vst1q` have no alignment requirement, nothing
  to include there.
- The only caller path is the SIMD dispatcher: `SIMDHelpers.cpp:99-106` is the AVX dispatch block
  and it contains no cases (`default: break;` only), so `gainAVX` is reached by direct calls
  today and `gain` dispatch selects `gainSSE` when SSE is present. A source search finds
  `gainAVX` only in its declaration (`HelpersAVX.h:10`), its definition, and the two tests. The
  guard is still a contract defect: any AVX case added to that block reaches the aligned load
  with a misaligned gain, and the helper is the only per-sample-gain AVX kernel.

Why the regression compiles the helper instead of calling the shipped object: at the production
optimisation level GCC 16 emits `vmovaps (%rsi)` for the input load but folds the aligned gain
load into the arithmetic operand, `vmulps (%rdi,%rax,1)` - the disassembly of the object built
from the pre-fix source (`build/plugins/SfzPlayer/CMakeFiles/sfzplayer_sfizz.dir/sfizz/src/sfizz/simd/HelpersAVX.cpp.o`,
`gainAVX` at `0x120`-`0x125`) - which accepts a misaligned address. A runtime test linked against
that object therefore passes with the bug present: my first attempt (a child-process probe added
to `tests/src/plugins/SfzSimdHelperAlignmentTest.cpp`, `test-1-red.log`) passed, so it proved
nothing and was reverted (`revert-alignment-test.patch`, `git apply -R` exit 0). The regression
target therefore compiles `HelpersAVX.cpp` from its own source with `-mavx` and
`-fsanitize=alignment -fno-sanitize-recover=alignment`, which keeps the alignment requirement
observable; the same experiment outside CMake shows `-O2` no fault, `-O0` SIGSEGV (exit 139) and
`-O2 -fsanitize=alignment` a `runtime error: load of misaligned address ... for type '__m256'`
(exit 1). After the fix the same shipped object's guard ORs all three pointers
(`mov %rsi,%rax; or %rdx,%rax; or %rdi,%rax; and $0x1f,%eax`), so the product object itself
changed, not only the test copy.

## Regression matrix

| Path | Deterministic case and expected result |
| --- | --- |
| Normal vector path | 25 samples, gain, input and output all 32-byte aligned: three AVX blocks plus one scalar tail, every sample compared with `gain[i] * input[i]`. Keeps the aligned loop exercised, so the fix cannot "pass" by disabling it. |
| Finding case (failure path) | 15 samples, input/output 32-byte aligned and `gainStorage.data() + 1`: one whole AVX block lies inside the buffer. Without the fix the aligned gain load is misaligned and the sanitizer aborts; with the fix the prologue and tail cover all 15 samples, values compared, untouched sentinel `output[15]` checked. |
| Scalar and empty boundary | 5 samples (shorter than one AVX block) with a misaligned gain, values and sentinel checked; then `size = 0` writes nothing (`output[0]` unchanged, `output[5]` untouched). |
| Independent offsets / reconfiguration | gain, input and output all at `data() + 1`: the prologue has to advance all three pointers together, 30 samples, two vector blocks and a scalar tail, with the pad element and the sentinel checked. |
| Exhaustion and reconfiguration | Not applicable: `gainAVX` is a stateless elementwise helper with no resource, capacity or configuration state; the zero-length and partial-block boundaries above are its only edges. |
| Audio-thread constraints | The production change adds one pointer to an existing alignment predicate inside the DSP loop: no allocation, free, lock, wait, I/O, log or signal. The test's arrays are stack `std::array`s and run on the test thread. |
| Supported platforms | The target is registered only where `sfzplayer_sfizz` exists and the compiler is GNU/Clang on x86 (`tests/CMakeLists.txt`), the same scope as `SfzSimdGainAVXTest`, because only there does CMake compile `HelpersAVX.cpp` with `-mavx`. On MSVC and on ARM `SFIZZ_HAVE_AVX` is 0, the helper is the scalar loop and the change is a no-op; the test returns CTest's skip code 77 when the running CPU has no AVX (same convention as `SfzSimdGainAVXTest`), which is not the case on this host (`/proc/cpuinfo` flags include `avx`). |

No project, saved-data, undo, command or serialization behaviour is involved, and no limit or
check was added that other callers could exceed.

## Commands and results

Every build, test and gate log is a new numbered file in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-115.r1/logs`. Builds ran with `-j4`; the
worktree is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-115`
and ctest ran from `build/tests`.

| Stage | Exact command (logs shortened to their file name) | Exit |
| --- | --- | --- |
| First attempt, library-linked probe | `cmake --build build --target SfzSimdHelperAlignmentTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| First attempt result (proves nothing) | `ctest -R SfzSimdHelperAlignmentTest --output-on-failure > logs/test-1-red.log 2>&1` | 0 (passed with the bug present) |
| Direct configure is refused in this lane | `cmake -B build > logs/build-3-configure.log 2>&1` | 97 (`bunny-guard: configuring is the parent's job`) |
| Reconfigure through a build | `cmake --build build --target zene -j4 > logs/build-4-zene.log 2>&1` | 0 (the new target appears) |
| Build the new regression | `cmake --build build --target SfzSimdGainAVXAlignmentTest -j4 > logs/build-5-red.log 2>&1` | 0 |
| RED, original product code | `ctest -R SfzSimdGainAVXAlignmentTest --output-on-failure > logs/test-2-red.log 2>&1` | 8 |
| Build with the fix | `cmake --build build --target zene SfzSimdGainAVXAlignmentTest SfzSimdGainAVXTest SfzSimdHelperAlignmentTest SfzPlayerTest SfzPlayerRealtimeTest -j4 > logs/build-6-green.log 2>&1` | 0 |
| GREEN | `ctest -R "SfzSimdGainAVXAlignmentTest\|SfzSimdGainAVXTest\|SfzSimdHelperAlignmentTest" --output-on-failure > logs/test-3-green.log 2>&1` | 0 (3/3 passed) |
| Build the rest of the Sfz family | `cmake --build build --target SfzFilePoolTest SfzEffectBusViewTest SfzDistoBuffersTest SfzEQPoolExhaustionTest SfzFlexEnvelopeZeroStageTest SfzGateStereoLinkTest SfzCompressorStereoLinkTest SfzFilterEqDescriptionTest -j4 > logs/build-7-sfz-family.log 2>&1` | 0 |
| Sfz family | `ctest -R Sfz --output-on-failure > logs/test-5-sfz-family.log 2>&1` | 0 (14/14 passed) |
| Final regression build (test now covers size 0) | `cmake --build build --target zene SfzSimdGainAVXAlignmentTest -j4 > logs/build-6-green.log 2>&1` | 0 |
| Final GREEN | `ctest -R "SfzSimdGainAVXAlignmentTest\|SfzSimdGainAVXTest\|SfzSimdHelperAlignmentTest" --output-on-failure > logs/test-8-green-final.log 2>&1` | 0 (3/3 passed) |
| 4b capture and reverse | `git diff -- plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild with the fix reversed | `cmake --build build --target zene SfzSimdGainAVXAlignmentTest -j4 > logs/build-11-reverted.log 2>&1` | 0 |
| 4b RED proof | `ctest -R SfzSimdGainAVXAlignmentTest --output-on-failure > logs/test-9-red-reverted.log 2>&1` | 8 |
| 4b reapply the fix | `git apply logs/fix.patch` | 0 |
| 4b rebuild restored | `cmake --build build --target zene SfzSimdGainAVXAlignmentTest -j4 > logs/build-12-restored.log 2>&1` | 0 |
| 4b GREEN proof | `ctest -R SfzSimdGainAVXAlignmentTest --output-on-failure > logs/test-10-green-restored.log 2>&1` | 0 |
| Whole-tree manifest reproduces | `bash tests/all-sources-reproduce.sh` | 0 (`REPRODUCES`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-115 > logs/gate-1.log 2>&1` | 0 (all eight rows PASS) |

`test-9-red-reverted.log` records the failure the fix prevents:

```
1/1 Test #864: SfzSimdGainAVXAlignmentTest ......***Failed    0.00 sec
/usr/lib/gcc/x86_64-pc-linux-gnu/16/include/avxintrin.h:825:21: runtime error: load of misaligned
address 0x7ffdfb391704 for type '__m256', which requires 32 byte alignment
```

Gate table (`gate-1.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression
PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in my
files), file-length PASS (no new item in my files); `RESULT: PASS`.

## Files in the commit

- `plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp` (the fix)
- `tests/src/plugins/SfzSimdGainAVXAlignmentTest.cpp` (new regression)
- `tests/CMakeLists.txt` (registers and links it)
- `tests/fork-sources.txt`, `tests/all-sources.txt` (scope manifests)
- `tests/upstream-modifications.txt` (divergence ledger)
- `docs/qwen-fixes-2026-10/cluster-new-p23-115.md`

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R logs/fix.patch` (exit 0), rebuild (`build-11-reverted.log`, exit 0),
   `ctest -R SfzSimdGainAVXAlignmentTest` exit **8** (`test-9-red-reverted.log`). Restored:
   `git apply logs/fix.patch` (exit 0), rebuild (`build-12-restored.log`, exit 0), the same ctest
   exit **0** (`test-10-green-restored.log`). The first, unconditioned RED run on the untouched
   product code was also exit **8** (`test-2-red.log`).
2. **The test is deterministic.** It uses fixed stack arrays with `alignas(32)` and
   `data() + 1` offsets; expectations are exact (`gain[i] * input[i]`, all values representable in
   binary floating point). There is no clock, sleep, thread, race or timing assertion; the only
   synchronisation is process exit, and the sanitizer aborts on the first misaligned load. The seam
   is the alignment of the arrays, injected directly.
3. **The fix is at the cause and complete.** The guard that decides whether the aligned loop may run
   now contains every pointer that loop loads (`gain`, `input`) and stores (`output`). `gainSSE`
   (`HelpersSSE.cpp:111`) is the same condition; `divideSSE:130`, `multiplyAddSSE:154` and
   `multiplyMulSSE:197` were already made whole by cluster new-p23-113; `gain1AVX` has no gain
   pointer and needs no change; `HelpersNEON.cpp` has no helper bodies and NEON loads/stores carry
   no alignment requirement; the AVX dispatch block (`SIMDHelpers.cpp:99-106`) has no cases, so no
   other caller is affected and none is left inconsistent.
4. **No collateral damage.** The change touches one predicate inside one DSP helper; the aligned
   fast path is unchanged for every caller that does align its arrays (`checkAlignedVectorPath`
   still runs the vector loop, and `SfzSimdGainAVXTest`'s aligned and same-offset cases still
   pass). Unaligned operands now take the existing scalar arithmetic, which computes the same
   values in the same order per sample. No project format, saved data, undo step, control command,
   limit or serialization path is involved, so old projects load exactly as before.
5. **ALREADY-FIXED/FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED. The defect is
   present at `HelpersAVX.cpp:45` in the commit before this one and is shown by the RED runs above.
