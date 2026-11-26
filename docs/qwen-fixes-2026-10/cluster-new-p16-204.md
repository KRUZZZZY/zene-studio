FIXED

# cluster new-p16-204 - an extreme target sample rate in `resampleBuffer()`

## The finding

> BUG 6: an extreme target sample rate can trigger huge allocations or an invalid output rate.
> `src/core/SampleBufferResample.cpp:72` - the target rate is checked only for zero, the output frame
> count is used for allocation without an upper bound, and the returned rate is narrowed to `int`.

## What the code did, read this session

`resampleBuffer()` (`src/core/SampleBufferResample.cpp:58`) had one pass-through block and one failure
case:

- `:66` `if (!input || rate == 0) { return nullptr; }` - the only rate check.
- `:93` `const auto wanted = static_cast<f_cnt_t>(std::llround(static_cast<double>(input->size()) * ratio));`
  - `wanted` is `size * rate / inputRate` with no upper bound, and `:95` allocates
  `std::vector<SampleFrame> output(wanted + 8192)` from it.
- `:92` `resampler.setRatio(input->sampleRate(), rate)` hands that ratio to `AudioResampler::process()`,
  which copies it straight into `SRC_DATA::src_ratio` (`src/core/AudioResampler.cpp:460`) and rethrows
  libsamplerate's error (`:479`).

libsamplerate rejects the ratio itself: `is_bad_src_ratio()` returns true outside `[1/256, 256]`
(`src/3rdparty/libsamplerate/common.h:27` `#define SRC_MAX_RATIO 256`, `:181-182`), and `src_process()`
returns `SRC_ERR_BAD_SRC_RATIO` for it (`src/3rdparty/libsamplerate/samplerate.c:105-106`), whose text
is `"SRC ratio outside [1/256, 256] range."` (`:361`).

The two magnitudes, for the type's maximum (`sample_rate_t` is `std::uint32_t`,
`include/LmmsTypes.h:42`):

- a 4-frame 44.1 kHz input asks for `4 * 4294967295/44100 + 8192 = 397758` frames - 3.2 MB - and then
  `AudioResampler::process()` throws the `SRC_ERR_BAD_SRC_RATIO` error. The allocation is wasted and the
  exception escapes to the caller (the ConvolutionReverb caller catches `std::exception` around its own
  call, `plugins/ConvolutionReverb/ConvolutionReverb.cpp:118` caught at `:120`, which shows the throw is
  live today);
- the same rate on a 10-second 44.1 kHz input asks for `441000 * 97391 = 4.3e10` frames - about 343 GB -
  i.e. `std::bad_alloc` instead of audio.

## Verdict: REAL

Both halves of the finding are in the code above (`:73`/`:75` unbounded allocation, `:92` an unchecked
rate into a converter that rejects it). One detail of the finding is sharper than its wording:
`SampleBuffer::sampleRate()` returns `sample_rate_t` (`include/SampleBuffer.h:111`) although the
constructor takes an `int` (`:53`), so the `int`-narrowed value is converted back to `uint32_t` when it is
stored and `static_cast<int>(3000000000u)` round-trips to 3000000000 on this compiler. The "negative
output rate" therefore does not reproduce on GCC as a *visible* symptom - but the buffer still cannot
represent the rate in the argument it is given, the value survives only through two conversions, and the
call is useless regardless because the converter refuses the ratio. The regression pins the storage
bound without depending on the narrow cast's sign for exactly that reason.

## The fix

`src/core/SampleBufferResample.cpp:74-90`, after the existing pass-through block (`:70-73`) and before
anything is allocated:

1. `:76` `if (rate > static_cast<sample_rate_t>(std::numeric_limits<int>::max())) { return input; }` - the
   rate the constructor takes is an `int`, so a larger one is not representable in it.
2. `:84-87` `constexpr double MinRatio = 1.0 / 256.0; constexpr double MaxRatio = 256.0;` then
   `if (ratio < MinRatio || ratio > MaxRatio) { return input; }`, with the comment naming
   `AudioResampler::process()` as the authority for the window. This also caps the result at 256x the
   input, so `wanted + 8192` (`:93`/`:95`) cannot overflow `f_cnt_t`/`size_t` - no checked-size helper and
   no allocation-failure seam are needed.
3. The ratio is now computed once, before the resampler is constructed, and reused by `wanted`.
4. `include/SampleBufferResample.h:43-44` - one sentence in the contract: an unusable rate is passed
   through unchanged.

Pass-through rather than `nullptr` keeps the documented contract at `:41` (nullptr only for a null input
or a zero rate) and keeps the property another fix relies on: for a non-null input this function never
returns null (`docs/qwen-fixes-2026-10/cluster-new-p21-106.md`). For every caller, "pass the source
back" and "fall back to the source" are the same result.

`AudioResampler::setRatio()` is untouched, and no caller changed.

## Test matrix

| Path | Probe | Result |
|---|---|---|
| Normal | 48 kHz -> 44.1 kHz tone keeps length and pitch | existing `aToneKeepsItsLengthAndPitch`, still PASS (test-5.log) |
| Already at rate / empty / zero source rate | pass-through block | existing cases, still PASS |
| Failure: zero target rate | `nullptr` | existing `zeroTargetRateIsRejected`, still PASS |
| Exhaustion / extreme: `sample_rate_t` max, 4 frames at 44.1 kHz | unbounded `wanted`, then the converter's ratio error | new `aTargetRateNoBufferCanStoreIsPassedThroughUnchanged`; RED at test-4.log:145, GREEN at test-5.log |
| Extreme but convertible: 16 frames at 2 GHz -> 3e9 Hz (ratio 1.5, inside the window) | the storage bound alone | new `aTargetRateAboveIntMaxInsideTheRatioWindowIsPassedThrough`; RED at test-4.log:173, GREEN at test-5.log |
| Reconfiguration | `resampleBuffer` is a pure offline call (no state, no engine): nothing to reconfigure; the rate is an argument | no separate case, by design of the function |
| Audio thread | not on it: the function allocates the whole result and is documented as an offline step (`include/SampleBufferResample.h:36-39`); no play/render path calls it | no audio-thread change, no new lock or allocation on the audio path |
| Platform | `std::numeric_limits<int>`, `std::uint32_t` and `size_t` only; no Qt-6-only API, no POSIX path, no `std::filesystem` | builds with the rest of `liblmms` (build-4.log) |

## Commands and exit codes

All from `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-204.r7/logs/`; none piped.

| # | Command | Exit | Evidence in the log |
|---|---|---|---|
| 01 | `cmake --build build --target SampleBufferResampleTest -j4 > logs/build-1.log 2>&1` | 0 | test compiled with the two new cases, no diagnostics |
| 02 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-1.log 2>&1` | 8 | `The following tests FAILED: 311 - SampleBufferResampleTest (Failed)` |
| 03 | RED commit `cccca55019` (test only) | 0 | `git log --oneline -1` |
| 04 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-2.log 2>&1` | 0 | `Built target convolutionreverb` |
| 05 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-2.log 2>&1` | 0 | `100% tests passed out of 1` |
| 06 | `git diff -- src/core/SampleBufferResample.cpp include/SampleBufferResample.h > logs/fix.patch` | 0 | 53-line patch |
| 07 | `git apply -R logs/fix.patch` | 0 | product hunks reverted, test kept |
| 08 | `cmake --build build --target SampleBufferResampleTest -j4 > logs/build-3.log 2>&1` | 0 | rebuilt reverted product code |
| 09 | `cd build/tests && ./SampleBufferResampleTest > logs/test-4.log 2>&1` | 2 | `Totals: 9 passed, 2 failed` - the two new cases fail |
| 10 | `git apply logs/fix.patch` | 0 | fix restored |
| 11 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-4.log 2>&1` | 0 | `Built target zene`, `Built target convolutionreverb` |
| 12 | `cd build/tests && ./SampleBufferResampleTest > logs/test-5.log 2>&1` | 0 | `Totals: 11 passed, 0 failed` - both new cases PASS |
| 13 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-6.log 2>&1` | 0 | `100% tests passed out of 1` |
| 14 | `python3 .../qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 | 8 PASS rows, `RESULT: PASS` |
| 15 | probe `[ -x ]` for `ConvolutionFftwPlanScopeTest SampleBufferBase64Test SampleBufferNoEngineTest` in `build/tests` | 0 | `logs/test-7.log`: 0 of 3 present, so they are not built in this tree and were not run (they are registered but have no executable, which ctest would report as "Unable to find executable", not as a result) |

### Committed state, re-verified

After the fix commit `32c5b8f37c` (the one the proof manifest names), rebuilt and rerun from that exact
tree; `git rev-parse HEAD` was `32c5b8f37c41446e638941b1e7dd64cd762babbe` before and after the build.

| # | Command | Exit | Evidence |
|---|---|---|---|
| 16 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-5.log 2>&1` | 0 | rebuilt from the commit |
| 17 | `cd build/tests && ./SampleBufferResampleTest > logs/test-8.log 2>&1` | 0 | `Totals: 11 passed, 0 failed`; both new cases `PASS` |
| 18 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-9.log 2>&1` | 0 | `100% tests passed out of 1` |
| 19 | `python3 .../qwen/submit_check.py <worktree> new-p16-204 > logs/submit-check-1.log 2>&1` | 0 | 5 PASS rows, no FAIL, `RESULT: PASS - submit` |

### 4b, verbatim from the logs

- Without the product fix (`git apply -R`, exit 0), `test-4.log`:
  `FAIL!  : SampleBufferResampleTest::aTargetRateNoBufferCanStoreIsPassedThroughUnchanged() resampleBuffer threw on an extreme target rate: SRC ratio outside [1/256, 256] range.` and
  `FAIL!  : SampleBufferResampleTest::aTargetRateAboveIntMaxInsideTheRatioWindowIsPassedThrough() Compared pointers are not the same`, `Totals: 9 passed, 2 failed`, exit 2.
- With it (`git apply`, exit 0), `test-5.log`: both cases `PASS`, `Totals: 11 passed, 0 failed`, exit 0.

## Callers and siblings checked

- `src/core/ControlStemSource.cpp:130` - `StemModelSampleRate` (44100, a constant).
- `src/core/RenderQueue.cpp:207` - `job.sampleRate > 0` guard, rate from the render job.
- `plugins/ConvolutionReverb/ConvolutionReverb.cpp:118` - the target is the session rate; the caller
  already catches `std::exception` from this function.
  None of the three can pass a rate above `INT_MAX` or a ratio outside `[1/256, 256]` for real audio, and
  the realistic rates (44100/48000/...) are unchanged - the two new guards run before any allocation and
  only for rates that were already unusable.
- `AudioResampler::setRatio()` (double at `include/AudioResampler.h:124`, rates at `:131`) is shared with
  the realtime/compact-ratio callers `src/core/Sample.cpp:109`, `src/core/SessionAudioBake.cpp:67`,
  `plugins/GigPlayer/GigPlayer.cpp:1116`, `plugins/Sf2Player/...` - left untouched, as the brief for this
  cluster requires: those rates are trusted, and the offline whole-buffer entry is the only place a
  caller-supplied rate reaches the converter unchecked.
- `src/core/SessionAudioCells.cpp:175` is the nearest sibling (it also resamples a whole buffer), but its
  target rate is `Engine::audioEngine()->outputSampleRate()` - the device rate, not a caller value - so it
  is not the same defect and is not changed here.

## Realtime, undo, commands

`resampleBuffer()` is offline and allocates its whole result by design; the file is not included by any
play/render path, and the new guards only add two comparisons before the existing allocation. No lock,
no logging, no signal, nothing new on the audio thread. No undo state and no control command is touched,
so the ControlCommandsSnapshot canary does not move.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R logs/fix.patch` exit 0, `cmake --build ... -j4` exit 0, `./SampleBufferResampleTest`
  exit 2, `Totals: 9 passed, 2 failed` (test-4.log). Restored: `git apply logs/fix.patch` exit 0,
  build exit 0, `./SampleBufferResampleTest` exit 0, `Totals: 11 passed, 0 failed` (test-5.log), and
  `ctest -R SampleBufferResampleTest` exit 0 (test-6.log).
- **Deterministic.** No clock, no sleep, no thread. The inputs are injected values: 4 frames at
  44100 Hz with `std::numeric_limits<sample_rate_t>::max()`, and 16 frames at 2000000000 Hz with a
  3000000000 Hz target. The assertion is pointer identity of the returned buffer (`output.get() ==
  input.get()`), plus a `try/catch` that turns the pre-fix `std::runtime_error` into a `QFAIL` so RED is
  an assertion failure rather than a crash. Repeat runs give the same verdict (test-1.log and
  test-4.log, produced by different builds, show the same two failures and messages).
- **At the cause and complete.** The cause is the missing preflight on `rate`; it is added at the one
  place the rate enters the function, before `wanted`, the allocation and `setRatio()`. Every caller
  (three, above) and the shared `setRatio()` were checked and stay consistent; the header contract was
  updated with the behaviour.
- **No collateral damage.** Nothing outside the unusable-rate path changes: the same inputs, the same
  allocation, the same conversion and the same return values for every usable rate, proven by the seven
  pre-existing cases in this file still passing (test-5.log) and by the plugin and engine targets
  rebuilding clean (build-4.log). No saved data or project format is involved: the function produces a
  buffer, it does not parse or persist anything.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, and the code that
  showed the defect is `src/core/SampleBufferResample.cpp:66-95` before this change (see "What the code
  did").

## Other findings

- The finding's "returned sample rate can be negative" wording does not reproduce on this compiler,
  because `SampleBuffer` stores the rate as `sample_rate_t`: `include/SampleBuffer.h:53` takes an `int`
  and `:111` stores a `uint32_t`. Not fixed here (it is not a defect on its own), but it is why the
  second regression pins the storage bound through pointer identity rather than through the sign of the
  cast.
- `ctest -N` registers 47 tests matching `Convol|Stem|Render|SampleBuffer` in this tree but most have no
  executable built (test-2-list.log), so the wider stem/render family could not be exercised here; only
  `SampleBufferResampleTest` was runnable.
