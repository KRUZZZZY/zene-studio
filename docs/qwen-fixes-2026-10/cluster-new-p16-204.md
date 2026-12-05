FIXED

# cluster new-p16-204 - an extreme target sample rate in `resampleBuffer()`

## The finding

> BUG 6: an extreme target sample rate can trigger huge allocations or an invalid output rate.
> `src/core/SampleBufferResample.cpp:72` - the target rate is checked only for zero, the output frame
> count is used for allocation without an upper bound, and the returned rate is narrowed to `int`.

## What the code did, read from the branch base `3436a808b6`

`resampleBuffer()` (`src/core/SampleBufferResample.cpp:58` in that commit) had one pass-through block
and one failure case:

- `:65` `if (!input || rate == 0) { return nullptr; }` - the only rate check.
- `:69` pass-through when the input is empty, has a zero source rate, or already is at the rate.
- `:76` `const auto wanted = static_cast<f_cnt_t>(std::llround(static_cast<double>(input->size()) * ratio));`
  - `wanted` is `size * rate / inputRate` with no upper bound, and `:78` allocates
  `std::vector<SampleFrame> output(wanted + 8192)` from it.
- `:74` `resampler.setRatio(input->sampleRate(), rate)` hands that ratio to `AudioResampler::process()`,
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

Both halves of the finding are in the code above (`:76`/`:78` unbounded allocation, `:74` an unchecked
rate into a converter that rejects it). One detail of the finding is sharper than its wording:
`SampleBuffer::sampleRate()` returns `sample_rate_t` (`include/SampleBuffer.h:111`) although the
constructor takes an `int` (`:53`), so the `int`-narrowed value is converted back to `uint32_t` when it is
stored and `static_cast<int>(3000000000u)` round-trips to 3000000000 on this compiler. The "negative
output rate" therefore does not reproduce on GCC as a *visible* symptom - but the buffer still cannot
represent the rate in the argument it is given, the value survives only through two conversions, and the
call is useless regardless because the converter refuses the ratio. The regression pins the storage
bound without depending on the narrow cast's sign for exactly that reason.

## Round 8: the complexity ratchet, and the split

Round 7 shipped both guards inline in `resampleBuffer()`, which pushed its cyclomatic complexity to 11
against the gate's target of 10. The external check sent it back with exactly that number:

`RATCHET REGRESSION: new function over target: lmms::resampleBuffer@59-110@src/core/SampleBufferResample.cpp (CCN 11)`

Measured locally this session with the gate's own tool, lizard 1.26.1 (`pip install --target
<log folder>/lizard-py lizard`, used only through `PYTHONPATH` - nothing was installed system-wide):

| File | Function | CCN |
|---|---|---|
| `lizard-before.csv` | `lmms::resampleBuffer@59-110` | 11 |
| `lizard-after.csv` | `lmms::pump@42-55` | 5 |
| `lizard-after.csv` | `lmms::needsNoConversion@65-74` | 6 |
| `lizard-after.csv` | `lmms::resampleBuffer@78-113` | 6 |

The predicate moved into the anonymous-namespace helper `needsNoConversion()` (`:57-74`);
`resampleBuffer()` keeps the null/zero failure, one call to that predicate, the ratio and the conversion
loop. Behaviour is unchanged - the same two regression cases and the seven older ones give the same
verdicts before and after the split (`test-1.log`: 11 passed; round 7's `test-8.log`: 11 passed) - and
the full ratchet now runs over 28,347 functions in the fork scope, 60 over target, 0 regressions
(`complexity-1.log`). The baseline was not touched and not re-anchored: `git status` shows only
`src/core/SampleBufferResample.cpp` modified, `tests/complexity-baseline.tsv` unchanged.

## The fix

`src/core/SampleBufferResample.cpp` - the rate is preflighted before anything is allocated:

1. `needsNoConversion()` (`:65-74`), the predicate `resampleBuffer()` calls at `:89`:
   - `:68` `if (rate > static_cast<sample_rate_t>(std::numeric_limits<int>::max())) { return true; }` -
     the rate a `SampleBuffer` is constructed with is an `int`, so a larger one is not representable.
   - `:69` a source rate of zero passes through (the Luna cluster 5285 case).
   - `:70-73` `constexpr double MinRatio = 1.0 / 256.0; constexpr double MaxRatio = 256.0;` and the
     ratio test, with the comment naming `AudioResampler::process()` as the authority for the window.
     The same bound caps the result at 256x the input, so `wanted + 8192` (`:96`/`:98`) cannot overflow
     `f_cnt_t`/`size_t` - no checked-size helper and no allocation-failure seam are needed.
   - the "empty" and "already at the rate" cases are in the same predicate, as before.
2. `:89-92` `if (needsNoConversion(*input, rate)) { return input; }`.
3. `:93` the ratio is computed once, after the preflight, and reused by `wanted`.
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
| Normal | 48 kHz -> 44.1 kHz tone keeps length and pitch | existing `aToneKeepsItsLengthAndPitch`, still PASS (test-3.log) |
| Already at rate / empty / zero source rate | pass-through predicate | existing cases, still PASS |
| Failure: zero target rate | `nullptr` | existing `zeroTargetRateIsRejected`, still PASS |
| Exhaustion / extreme: `sample_rate_t` max, 4 frames at 44.1 kHz | unbounded `wanted`, then the converter's ratio error | new `aTargetRateNoBufferCanStoreIsPassedThroughUnchanged`; RED at test-2.log:145, GREEN at test-3.log |
| Extreme but convertible: 16 frames at 2 GHz -> 3e9 Hz (ratio 1.5, inside the window) | the storage bound alone | new `aTargetRateAboveIntMaxInsideTheRatioWindowIsPassedThrough`; RED at test-2.log:174, GREEN at test-3.log |
| Reconfiguration | `resampleBuffer` is a pure offline call (no state, no engine): nothing to reconfigure; the rate is an argument | no separate case, by design of the function |
| Audio thread | not on it: the function allocates the whole result and is documented as an offline step (`include/SampleBufferResample.h:36-39`); no play/render path calls it | no audio-thread change, no new lock or allocation on the audio path |
| Platform | `std::numeric_limits<int>`, `std::uint32_t` and `size_t` only; no Qt-6-only API, no POSIX path, no `std::filesystem` | builds with the rest of `liblmms` (build-3.log) |

## Commands and exit codes

### Round 8 (this session), from `.../runs/new-p16-204.r8/logs/`; none piped

| # | Command | Exit | Evidence in the log |
|---|---|---|---|
| 01 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-1.log 2>&1` | 0 | the split compiles; no diagnostics |
| 02 | `cd build/tests && ./SampleBufferResampleTest > logs/test-1.log 2>&1` | 0 | `Totals: 11 passed, 0 failed` - the split changed no behaviour |
| 03 | `git diff 3436a808b6 -- src/core/SampleBufferResample.cpp include/SampleBufferResample.h > logs/fix.patch` | 0 | 77-line patch, the two product files |
| 04 | `git apply -R logs/fix.patch` | 0 | product code back to the base: fff `multi_grep` for `numeric_limits`, `needsNoConversion`, `MinRatio` in the file returns 0 matches |
| 05 | `cmake --build build --target SampleBufferResampleTest -j4 > logs/build-2.log 2>&1` | 0 | rebuilt the base product code |
| 06 | `cd build/tests && ./SampleBufferResampleTest > logs/test-2.log 2>&1` | 2 | `Totals: 9 passed, 2 failed`, the two new cases fail at `:145` and `:174` |
| 07 | `git apply logs/fix.patch` | 0 | guards restored (`needsNoConversion`, `numeric_limits<int>::max`, `MinRatio` all present) |
| 08 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-3.log 2>&1` | 0 | `Built target zene`, `Built target convolutionreverb` |
| 09 | `cd build/tests && ./SampleBufferResampleTest > logs/test-3.log 2>&1` | 0 | `Totals: 11 passed, 0 failed` |
| 10 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-4.log 2>&1` | 0 | `100% tests passed out of 1` |
| 11 | `PYTHONPATH=logs/lizard-py python3 -m lizard --csv src/core/SampleBufferResample.cpp > logs/lizard-before.csv` / `> logs/lizard-after.csv` | 0 / 0 | CCN 11 before, 5/6/6 after (table above) |
| 12 | `PYTHONPATH=logs/lizard-py bash tests/complexity-gate.sh --check > logs/complexity-1.log 2>&1` | 0 | `#TOTAL 28347 60`; `28347 functions in the fork scope; 60 exceed CCN 10`; no `REGRESSION:` line; `PASS (check mode: no regressions; baseline not written)` |
| 13 | `PYTHONPATH=logs/lizard-py python3 .../qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 | 8 PASS rows, `RESULT: PASS` |
| 14 | commit `676fdb0044` (product + report), then `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-4.log 2>&1` | 0 | rebuilt from the commit; HEAD was `676fdb004444356c3bf906cacb507967a3674fc9` before and after |
| 15 | `cd build/tests && ./SampleBufferResampleTest > logs/test-5.log 2>&1` and `ctest -R SampleBufferResampleTest --output-on-failure > logs/test-6.log 2>&1` | 0 / 0 | `Totals: 11 passed, 0 failed`; `100% tests passed out of 1`; `git status --porcelain` empty |
| 16 | `python3 .../qwen/submit_check.py <worktree> new-p16-204 > logs/submit-check-1.log 2>&1` | 0 | 5 PASS rows, no FAIL, `RESULT: PASS - submit` |

The `lizard-py` directory is the gate's own dependency installed into the log folder with
`python3 -m pip install --target logs/lizard-py lizard` (exit 0). It is used only through `PYTHONPATH`:
without it the complexity gate cannot import lizard and prints nothing, which is why round 7's local
gate run showed "no new item in your files" while the external check measured 11.

The proof manifest for this run, `r8/logs/proof.json`, names the commit that holds the product code
measured above.

### Round 7 (unchanged evidence for the guards themselves), from `.../runs/new-p16-204.r7/logs/`

| # | Command | Exit | Evidence in the log |
|---|---|---|---|
| 01 | `cmake --build build --target SampleBufferResampleTest -j4 > logs/build-1.log 2>&1` | 0 | test compiled with the two new cases |
| 02 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-1.log 2>&1` | 8 | `The following tests FAILED: 311 - SampleBufferResampleTest (Failed)` |
| 03 | RED commit `cccca55019` (test only) | 0 | `git log --oneline -1` |
| 04 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-2.log 2>&1` | 0 | `Built target convolutionreverb` |
| 05 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-2.log 2>&1` | 0 | `100% tests passed out of 1` |
| 06 | `git diff -- <the two product files> > logs/fix.patch` | 0 | 53-line patch |
| 07 | `git apply -R logs/fix.patch` | 0 | product hunks reverted, test kept |
| 08 | `cmake --build build --target SampleBufferResampleTest -j4 > logs/build-3.log 2>&1` | 0 | rebuilt reverted product code |
| 09 | `cd build/tests && ./SampleBufferResampleTest > logs/test-4.log 2>&1` | 2 | `Totals: 9 passed, 2 failed` |
| 10 | `git apply logs/fix.patch` | 0 | fix restored |
| 11 | `cmake --build build --target zene SampleBufferResampleTest convolutionreverb -j4 > logs/build-4.log 2>&1` | 0 | `Built target zene`, `Built target convolutionreverb` |
| 12 | `cd build/tests && ./SampleBufferResampleTest > logs/test-5.log 2>&1` | 0 | `Totals: 11 passed, 0 failed` |
| 13 | `cd build/tests && ctest -R SampleBufferResampleTest --output-on-failure > logs/test-6.log 2>&1` | 0 | `100% tests passed out of 1` |
| 14 | `python3 .../qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | 0 | 8 PASS rows, `RESULT: PASS` (with lizard absent, so the two ratchet rows measured nothing - see round 8) |
| 15 | probe `[ -x ]` for `ConvolutionFftwPlanScopeTest SampleBufferBase64Test SampleBufferNoEngineTest` in `build/tests` | 0 | `logs/test-7.log`: 0 of 3 present, so they are not built in this tree and were not run |
| 16 | `cmake --build ... > logs/build-5.log` / `./SampleBufferResampleTest > logs/test-8.log` / `ctest ... > logs/test-9.log` at commit `32c5b8f37c` | 0 / 0 / 0 | `Totals: 11 passed, 0 failed`; `100% tests passed out of 1` |
| 17 | `python3 .../qwen/submit_check.py <worktree> new-p16-204 > logs/submit-check-1.log 2>&1` | 0 | 5 PASS rows, no FAIL, `RESULT: PASS - submit` |

### 4b, verbatim from the round-8 logs

- Without the product change (`git apply -R logs/fix.patch`, exit 0), `test-2.log`:
  `FAIL!  : SampleBufferResampleTest::aTargetRateNoBufferCanStoreIsPassedThroughUnchanged() resampleBuffer threw on an extreme target rate: SRC ratio outside [1/256, 256] range.`
  at `SampleBufferResampleTest.cpp(145)`, and
  `FAIL!  : SampleBufferResampleTest::aTargetRateAboveIntMaxInsideTheRatioWindowIsPassedThrough() Compared pointers are not the same`
  at `SampleBufferResampleTest.cpp(174)`; `Totals: 9 passed, 2 failed`, exit 2.
- With it (`git apply logs/fix.patch`, exit 0), `test-3.log`: both cases `PASS`,
  `Totals: 11 passed, 0 failed`, exit 0.

The only *uncommitted* product change this round is the CCN split, and reverting it alone cannot turn
the regression red - the guards landed in round 7, and the suite passed 11/11 both with the inline
guards (`r7/logs/test-8.log`) and with the split (`r8/logs/test-1.log`). So 4b is run against the whole
product change, `git diff 3436a808b6 -- <the two product files>`, which is exactly the change that makes
the two cases pass.

## Callers and siblings checked

- `src/core/ControlStemSource.cpp:130` - `StemModelSampleRate` (44100, a constant).
- `src/core/RenderQueue.cpp:207` - `job.sampleRate > 0` guard, rate from the render job.
- `plugins/ConvolutionReverb/ConvolutionReverb.cpp:118` - the target is the session rate; the caller
  already catches `std::exception` from this function.
  None of the three can pass a rate above `INT_MAX` or a ratio outside `[1/256, 256]` for real audio, and
  the realistic rates (44100/48000/...) are unchanged - the preflight runs before any allocation and only
  rejects rates that were already unusable.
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
play/render path, and the preflight only adds comparisons before the existing allocation. No lock, no
logging, no signal, nothing new on the audio thread. No undo state and no control command is touched, so
the ControlCommandsSnapshot canary does not move.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R logs/fix.patch` exit 0, `cmake --build ... -j4` exit 0, `./SampleBufferResampleTest`
  exit 2, `Totals: 9 passed, 2 failed` (`r8/logs/test-2.log`). Restored: `git apply logs/fix.patch`
  exit 0, build exit 0, `./SampleBufferResampleTest` exit 0, `Totals: 11 passed, 0 failed`
  (`r8/logs/test-3.log`), and `ctest -R SampleBufferResampleTest` exit 0 (`r8/logs/test-4.log`).
- **Deterministic.** No clock, no sleep, no thread. The inputs are injected values: 4 frames at
  44100 Hz with `std::numeric_limits<sample_rate_t>::max()`, and 16 frames at 2000000000 Hz with a
  3000000000 Hz target. The assertion is pointer identity of the returned buffer (`output.get() ==
  input.get()`), plus a `try/catch` that turns the pre-fix `std::runtime_error` into a `QFAIL` so RED is
  an assertion failure rather than a crash. Repeat runs give the same verdict (`r7/logs/test-1.log`,
  `r7/logs/test-4.log` and `r8/logs/test-2.log`, from three different builds, show the same two failures
  and messages).
- **At the cause and complete.** The cause is the missing preflight on `rate`; it lives in the one
  predicate every path through the function consults, before `wanted`, the allocation and `setRatio()`.
  Round 8 kept it there and only moved it behind `needsNoConversion()` to satisfy the CCN ratchet
  (11 -> 6, measured with the gate's own lizard; `r8/logs/complexity-1.log`: 28,347 functions, 60 over
  target, 0 regressions, baseline untouched). Every caller (three, above) and the shared `setRatio()`
  were checked and stay consistent; the header contract was updated with the behaviour.
- **No collateral damage.** Nothing outside the unusable-rate path changes: the same inputs, the same
  allocation, the same conversion and the same return values for every usable rate, proven by the seven
  pre-existing cases in this file still passing (`r8/logs/test-3.log`) and by the plugin and engine
  targets rebuilding clean (`r8/logs/build-3.log`). The split is a pure extraction: the suite gives the
  same 11/11 before and after it (`r8/logs/test-1.log` vs `r7/logs/test-8.log`). No saved data or project
  format is involved: the function produces a buffer, it does not parse or persist anything.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED, and the code that
  showed the defect is `src/core/SampleBufferResample.cpp:58-93` at the branch base `3436a808b6` (shown
  by `git show 3436a808b6:src/core/SampleBufferResample.cpp`, see "What the code did").

## Other findings

- The finding's "returned sample rate can be negative" wording does not reproduce on this compiler,
  because `SampleBuffer` stores the rate as `sample_rate_t`: `include/SampleBuffer.h:53` takes an `int`
  and `:111` stores a `uint32_t`. Not fixed here (it is not a defect on its own), but it is why the
  second regression pins the storage bound through pointer identity rather than through the sign of the
  cast.
- `ctest -N` registers 47 tests matching `Convol|Stem|Render|SampleBuffer` in this tree but most have no
  executable built (`r7/logs/test-2-list.log`), so the wider stem/render family could not be exercised
  here; only `SampleBufferResampleTest` was runnable.
- lizard is not installed for the system python on this box, so `tests/complexity-gate.sh` silently
  reports nothing (exit 2 from its own guard, no `REGRESSION:` lines) unless `PYTHONPATH` provides it.
  Every local gate run before round 8 therefore could not have seen a CCN regression. Installing it
  system-wide is `pip install lizard` (the gate's own message, blocked here by PEP 668) - a follow-up for
  the gate owners, not for this fix.
