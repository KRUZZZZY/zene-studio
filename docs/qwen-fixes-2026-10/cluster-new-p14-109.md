FIXED

# Cluster new-p14-109: a normalized two-sample Hann window

Verdict: **FIXED**. The finding is real, and its "writes NaNs" shape is one of two wrong
outcomes; the other is worse on this compiler. `precomputeWindow()` normalized a
two-sample Hann window whose samples are `{0, 0}`: the mean gain it divides each sample by
is zero in exact arithmetic. Depending on how the accumulator is rounded, the call either
returned success with `{0, 2}` — a full-scale amplification of a 7.7e-15 rounding residue,
measured below — or divided by exactly zero and wrote `-nan -nan` (also measured). The
guard at `src/core/fft_helpers.cpp:168` now returns `-1` when the window has no mean gain
to correct with, before it divides.

## File and line evidence

- `src/core/fft_helpers.cpp:107` — `precomputeWindow(float *, unsigned int, FFTWindow, bool)`.
- `src/core/fft_helpers.cpp:160-171` — the `if (normalized)` block: before the fix it went
  straight to `gain /= (float) length;` and `window[i] /= gain;` with no check on `gain`.
- `src/core/fft_helpers.cpp:168` — the fix: `if (!(gain > (float) length * 1.0e-6f)) {return -1;}`.
  The mean-gain floor is justified in the comment at 162-167: the smallest mean gain a
  window in this enum legitimately has is a two-sample Blackman-Harris one, 6e-5, so a
  mean gain at or below 1e-6 is float rounding noise around zero, not a window shape.
  `!(gain > x)` also refuses a NaN gain.
- `src/core/fft_helpers.cpp:101-106` — the function's contract comment now states the new
  error case. The declaration in `include/fft_helpers.h:86` is unchanged.
- `tests/src/core/AudioAnalysisTest.cpp:254-257` — the regression, inside the existing
  `rejectsShortCosineSumWindows` slot: the Hann window at length 2 must return `-1` (255),
  the buffer must be left finite (256, so a caller that ignores the return code still does
  not receive NaN), and Hamming at length 2 must still normalize (257, the positive control
  that the new check does not over-reject).

### Why the outcome is not "already zero gain, nothing to see"

Three probes, run this session; their sources and outputs are in the log folder
(`probe.cpp`, `probe2.cpp`, `probe-1-float.log`, `probe-2-original.log`,
`probe-3-fixed.log`):

1. `probe.cpp` reproduces the function's arithmetic with a `float` accumulator
   (`g++ -std=c++20 -O2 probe.cpp -o probe && ./probe`):
   `gain=0`, then `normalized: -nan -nan  isfinite=0`. That is the finding's NaN, exactly.
2. The same call into the original source (`git -C <wt> show HEAD~1:src/core/fft_helpers.cpp`
   compiled with `g++ -std=c++20 -O2 -fPIC -I <wt>/include -I <wt>/build/src -c`, linked
   with `probe2.cpp` and `-lfftw3f`) prints `rc=0 w0=0 w1=2 finite=1`, with the
   un-normalized window `{0, 7.6605388699135801e-15}`: GCC kept the sum in wider precision,
   so the mean gain was 7.7e-15 rather than 0 and the division amplified that residue to 2.0
   while reporting success. Same defect, different visible output, platform dependent.
3. After the fix, the same probe linked against the object the tests use
   (`build/src/CMakeFiles/lmmsobjs.dir/core/fft_helpers.cpp.o`) prints
   `rc=-1 w0=0 w1=7.6605388699135801e-15 finite=1`, and the un-normalized path is unchanged
   (`unnormalized rc=0 w0=0 w1=7.66...e-15`).

That is also why the fix is not an exact `gain == 0` test: my first attempt used
`if (!(gain > 0.0f))`, and the regression stayed red (`test-3-green.log`, EXIT=8, actual 0
where -1 was expected) because the gain was 7.7e-15, not 0.

## Test matrix

| Path | Case | Expected | Covered by |
| --- | --- | --- | --- |
| Normal | BH/Hamming/Hanning length 9, `normalized=false`: peak stays 1 | 0, peak 1 | `unnormalizedFftWindowsKeepTheirPeakAmplitude` (existing, still PASS) |
| Normal, normalized | Hamming length 2 (mean gain 0.08) | 0, finite | `rejectsShortCosineSumWindows:257` (new line) |
| Failure (the bug) | Hann length 2, `normalized=true` (mean gain 0 / 7.7e-15) | -1, finite buffer | `rejectsShortCosineSumWindows:255-256` (new lines) |
| Failure (existing) | BH/Hamming/Hanning length 0 and 1 | -1 | `rejectsShortCosineSumWindows:251-252` (unchanged) |
| Exhaustion | none: `precomputeWindow` allocates nothing, holds no state, and the guard only returns early | no new failure mode | n/a — pure function over a caller buffer |
| Reconfiguration | `SaProcessor::reallocate` and `rebuildWindow` | unchanged | see callers below |
| Audio thread | not called from `processImpl`/`play`/render code; the guard adds one float comparison and one multiply to a host-side setup call | no lock, no log, no allocation | whole diff is `fft_helpers.cpp` + tests + ledger |
| Supported platforms | no Qt API added, only `std::cos`/float; behaviour is defined for a zero gain on any rounding mode | builds on Qt 5 / MSVC | `guard uses no library call; header untouched` |

## Commands and exit codes

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-109.r1/logs`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-109`.
Builds and tests carry `rc=$?; echo "EXIT=$rc" >> <log>; exit $rc`, so the code in the log
is the code the command returned.

| Step | Command | Exit |
| --- | --- | ---: |
| Build, test added, original product code | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-1.log 2>&1` | 0 |
| **RED** on the original code (three separate slots, since folded into one) | `cd build/tests && ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-1-red.log 2>&1` | **8** |
| Build, first (insufficient) guard `gain > 0` | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-2.log 2>&1` | 0 |
| Still red: gain was 7.7e-15, not 0 | `ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-3-green.log 2>&1` | **8** |
| Build, final guard (`length * 1e-6`) | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-3.log 2>&1` | 0 |
| **GREEN** | `ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-4-green.log 2>&1` | **0** |
| Gates, before the tests were folded (file-length ratchet) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-1.log 2>&1` | **1** |
| Build with the final, ratchet-sized test | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-4.log 2>&1` | 0 |
| **GREEN** with the final test | `ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-5-green.log 2>&1` | **0** |
| Negative control: reverse the product patch | `git diff -- src/core/fft_helpers.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch` | 0 |
| Build without the fix | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-5.log 2>&1` | 0 |
| **RED** without the fix (final test) | `ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-6-red-negctl.log 2>&1` | **8** |
| Restore the product patch | `git apply $LOGS/fix.patch` | 0 |
| Build with the fix restored | `cmake --build build --target zene AudioAnalysisTest -j4 > $LOGS/build-6.log 2>&1` | 0 |
| **GREEN** after restore | `ctest -R '^AudioAnalysisTest$' --output-on-failure > $LOGS/test-7-green-restored.log 2>&1` | **0** |
| Build the rest of the FFT/spectrum family | `cmake --build build --target SaSpectrumViewTest ConvolutionFftwPlanScopeTest -j4 > $LOGS/build-7-family.log 2>&1` | 0 |
| Family run, 3/3 targets | `ctest -R '^(SaSpectrumView\|ConvolutionFftwPlanScopeTest\|AudioAnalysisTest)$' --output-on-failure > $LOGS/test-9-family.log 2>&1` | **0** |
| Gates, final | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-2.log 2>&1` | **0** |
| Probe 1, float accumulator (NaN path) | `g++ -std=c++20 -O2 probe.cpp -o probe && ./probe > $LOGS/probe-1-float.log 2>&1` | 0 |
| Probe 2, original source (`rc=0`, `{0, 2}`) | `git -C <wt> show HEAD~1:src/core/fft_helpers.cpp > fft_helpers_base.cpp && g++ -std=c++20 -O2 -fPIC -I <wt>/include -I <wt>/build/src -c fft_helpers_base.cpp -o fft_helpers_base.o && g++ -std=c++20 -O2 -I <wt>/include -I <wt>/build/src probe2.cpp fft_helpers_base.o -o probe2-base -lfftw3f && ./probe2-base > $LOGS/probe-2-original.log 2>&1` | 0 |
| Probe 3, fixed object (`rc=-1`) | `./probe2-fixed > $LOGS/probe-3-fixed.log 2>&1` (`probe2-fixed` is `probe2.cpp` linked with `build/src/CMakeFiles/lmmsobjs.dir/core/fft_helpers.cpp.o`) | 0 |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-109 > $LOGS/submit-1.log 2>&1` | **0** (`RESULT: PASS - submit`, no FAIL) |

The RED message, from `test-6-red-negctl.log`:

```
FAIL!  : AudioAnalysisTest::rejectsShortCosineSumWindows() Compared values are not the same
   Actual   (precomputeWindow(samples, 2, FFTWindow::Hanning)): 0
   Expected (-1)                                              : -1
   Loc: [../../tests/src/core/AudioAnalysisTest.cpp(255)]
```

The gate table, from `gate-2.log`:

```
feature-check kads-new-p14-109 (base 3f0657056, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

`gate-1.log` (EXIT=1) is kept because it records why the regression is three lines in an
existing slot instead of three slots: my first version added 25 code lines to
`tests/src/core/AudioAnalysisTest.cpp`, which took it to 521 code lines against the gate's
500 (`NEW: new file over 500 lines`). The ratchet was not touched; the assertions were
folded into the existing short-window slot instead, leaving the file at 499 code lines
(measured with the gate's own `code_lines` awk: 496 at HEAD before this change, 499 now).

## Callers and siblings checked

- `plugins/SpectrumAnalyzer/SaProcessor.cpp:63,399,445` — every `precomputeWindow` call uses
  a length from `FFT_BLOCK_SIZES` (minimum 256, `include/fft_helpers.h:43`), whose mean gain
  is about 0.5, so the new check never fires for the real analyzer. Those call sites ignore
  the return value, so even a rejection could not blank a live window; and they cannot be
  rejected, which is the "must not reject other callers" clause.
- `tests/reference/SpectrumAnalyzer/SaProcessor.cpp:63,400,446` — a reference copy in the
  tree, not built, same lengths.
- `gain /=` occurs once in the repository (`src/core/fft_helpers.cpp:169`), so this is the
  only window-normalization site; `Hanning` appears in product code only in this file.
- `include/fft_helpers.h` was not changed, so no target needed rebuilding for a header
  change; `zene` and the test target were rebuilt anyway for every run above.

## Registration

- `tests/upstream-modifications.txt` — a new entry for `src/core/fft_helpers.cpp` with the
  reason for this cluster (the file already had entries for new-p9-175 and new-p9-177).
  The file ends with a newline.
- `tests/fork-sources.txt:2769` already carries `tests/src/core/AudioAnalysisTest.cpp`, the
  fork-NEW test file I changed; no new product file was added.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted (only `src/core/fft_helpers.cpp` reversed with `git apply -R`), rebuilt, run:
   `test-6-red-negctl.log` EXIT=8 with `Actual 0 / Expected -1` at
   `AudioAnalysisTest.cpp(255)`. Restored with `git apply`, rebuilt, run:
   `test-7-green-restored.log` EXIT=0, 1/1 target passed. Both commands and codes are in the
   table above. Before the fix existed at all the same assertion also failed
   (`test-1-red.log`, EXIT=8).
2. **The test is deterministic.** It calls a pure function with a fixed input and compares
   integers/floats; no clock, sleep, thread, file or random value is involved, so there is
   no seam to inject. The only variability is the platform's float rounding of the gain,
   and both outcomes (0 and 7.7e-15) are covered by the same assertion because the check is
   a threshold, not an equality with a rounded intermediate.
3. **The fix is at the cause and complete.** The cause is the unconditional division by a
   mean gain that can be zero; the guard sits immediately before that division
   (`src/core/fft_helpers.cpp:168-170`), so every window type and every length goes through
   it. The single normalization site and all four call sites were checked (above). The
   sibling failure mode of the same function — lengths 0 and 1 — is already rejected at
   `src/core/fft_helpers.cpp:111-114` and still is (`rejectsShortCosineSumWindows:251-252`).
4. **No collateral damage.** (a) The threshold is 1e-6 mean gain, sixty times below the
   smallest legitimate mean gain in the enum (two-sample Blackman-Harris, 6e-5) and a
   billion times above the Hann residue, so no caller that can normalize is refused: Hamming
   and Blackman-Harris at length 2 still return 0, asserted at line 257 and by the fact that
   all pre-existing expectations in `AudioAnalysisTest` are unchanged and still pass.
   (b) Old projects: nothing here touches save/load, undo, commands, the control surface or
   `ControlCommandsSnapshot` — the diff is one guard, a comment, three test lines and a
   ledger line, and `tools/mcp-zene-control/zene_control/commands_snapshot.json` is
   untouched, as are all `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` and
   `AudioEngine*` files, so no state sequence is owed. (c) The un-normalized path is
   byte-for-byte unchanged: `probe2` still prints `unnormalized rc=0 w0=0 w1=7.66...e-15`.
   (d) The `feature_check.py` table above is all PASS, and the other two FFT/spectrum
   targets pass (3/3, `test-9-family.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable; the verdict is FIXED and the
   code evidence is `src/core/fft_helpers.cpp:160-171` before the fix (no `gain` check) and
   `:168` after it.

## Other findings

- `tests/src/core/AudioAnalysisTest.cpp` sits at 499 of the 500 allowed code lines after
  this fix, so the next fix in this area needs either a new test file or a real split of
  that file. The file-length ratchet (500) is otherwise correct and was not changed.
- The un-normalized two-sample Hann window is still `{0, 7.7e-15}` and returns success: an
  all-zero window is useless for spectral analysis. It is out of scope here (the finding is
  about the normalized path and the division by zero) and is not a NaN, so I left it.
- `plugins/SpectrumAnalyzer/SaProcessor.cpp` ignores `precomputeWindow`'s return value at
  all three call sites. With the current lengths that is harmless, but a future length
  change would silently keep the previous window.
