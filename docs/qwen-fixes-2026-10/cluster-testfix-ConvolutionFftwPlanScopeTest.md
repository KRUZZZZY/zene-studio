FALSE-POSITIVE

# testfix-ConvolutionFftwPlanScopeTest: the test is green at this lane's fix base; the failure needs a change that is not in this tree

The finding (`train: test ConvolutionFftwPlanScopeTest fails on the train branch`) is not reproducible
on this lane's tree. The test builds and passes here, 10 runs out of 10. The failure the finding
describes is real, but it needs a change that landed on `050/m0-train-56` (cluster new-p16-204's
pass-through of an unsupported resample ratio) and is not in this worktree, which the queue cut from
`050/m0-train-55` (`qwen/FIX-BASE` = `050/m0-train-55`, HEAD `3f0657056d`). A repair for it already
exists on `fix/repair-1795871059643270468` (commit `fc0b8fd75e`, today 13:04 UTC). I reproduced the
failure and that repair's fix with a controlled experiment, below; no product code is changed here,
because at this base no test can tell the fixed code from the unfixed code (see "Why no product
change").

## Evidence at the fix base (050/m0-train-55, HEAD 3f0657056d)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-ConvolutionFftwPlanScopeTest.r1/logs/`.

| Command (cwd `build/tests` unless shown) | Log | EXIT |
| --- | --- | --- |
| `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure` (target never built in this lane's tree) | `test-1.log` | `***Not Run`, `0% tests passed`; the same scenario re-run with its exit captured is `test-6-not-run.log`, EXIT 8 |
| `cd <worktree> && cmake --build build --target ConvolutionFftwPlanScopeTest -j4` | `build-1.log` | `[100%] Built target ConvolutionFftwPlanScopeTest`, no error line; the same command re-run with its exit captured is `build-5-record.log`, EXIT 0 |
| `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure` | `test-2.log` | 0, `1/1 Passed` |
| `./ConvolutionFftwPlanScopeTest` x10 in a loop | `test-repeat.log` | 0 each (`run 1..10 EXIT=0`, `Totals: 10 passed, 0 failed`) |
| `cmake --build build --target ConvolutionFftwPlanScopeTest -j4` (up-to-date, after the experiment revert) | `build-5-record.log` | 0 |
| `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure` (after the experiment revert) | `test-5-restored-green.log` | 0, `1/1 Passed` |
| `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure` (binary moved aside on purpose) | `test-6-not-run.log` | 8, `***Not Run` |

`test-1.log` and `test-6-not-run.log` are the second way the report "the test fails" appears without
any product defect: this lane's build tree had `zene` built but no test binaries, so `ctest` reports
`Not Run`, which counts as a failure (exit 8). `cluster-409.md` recorded the same artifact for a whole
family ("every failure is Not Run: this lane's build tree contains only the test binaries that were
built"). After building the target the test passes.

## Why the reported assertion cannot fail at this base (code)

The case that the finding is about is `unresamplableImpulseIsRefused`
(`tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp:191`); its judgement is
`QVERIFY2(!loaded, ...)` at `:210`. It drives `ConvolutionReverbEffect::loadImpulse()` with a 1 Hz
impulse, so the engine-rate-to-1-Hz ratio is outside libsamplerate's window `[1/256, 256]`:

- `plugins/ConvolutionReverb/ConvolutionReverb.cpp:105` `atRate()` calls `resampleBuffer()` inside a
  `try` and turns any `std::exception` into `nullptr` (`:118-122`, `return nullptr;` at `:122`).
- `src/core/SampleBufferResample.cpp:69` passes a buffer through only when it is empty, cannot state
  its rate, or already has the requested rate. There is **no** pass-through for a ratio the converter
  cannot serve on this branch: the ratio goes to `AudioResampler`, and
  `src/core/SampleBufferResample.cpp:45` (`resampler.process(...)` inside `pump()`) is where an
  out-of-window ratio fails - libsamplerate's `SRC_ERR_BAD_SRC_RATIO`: the bounds are
  `src/3rdparty/libsamplerate/common.h:27` (`#define SRC_MAX_RATIO 256`) and
  `:181-182` (`is_bad_src_ratio`), the rejection is `src/3rdparty/libsamplerate/samplerate.c:103-106`,
  and the throw is `src/core/AudioResampler.cpp:501-504` (`src_process` error ->
  `throw std::runtime_error`). This tree recorded the same message at
  `docs/qwen-fixes-2026-10/cluster-new-p10-94.md:113` (*"SRC ratio outside [1/256, 256]"*), and the case
  itself states the window at `tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp:190`.
- So on this base `resampleBuffer()` throws, `atRate()` returns `nullptr` at
  `ConvolutionReverb.cpp:122`, `buildKernel()` returns false at `ConvolutionReverb.cpp:238`
  (`if (impulse == nullptr) { return false; }`), and `loadImpulse()` returns false: the assertion at
  `ConvolutionFftwPlanScopeTest.cpp:210` holds.

## The controlled experiment: what the failure really needs (all reverted; tree clean)

Three code states plus the revert that restores the base, one build and one run each, with the same
test binary target:

| State | Build | Run | Result |
| --- | --- | --- | --- |
| 1. Fix base as committed | `build-1.log` / `build-5-record.log` EXIT 0 | `ctest -R '^ConvolutionFftwPlanScopeTest$'` | EXIT 0, `1/1 Passed` (`test-2.log`); 10/10 on repeats (`test-repeat.log`) |
| 2. + train-56's pass-through, simulated locally: `if (ratio < 1.0/256 || ratio > 256) return input;` at the top of `resampleBuffer()` (stands in for `32c5b8f37c` / `676fdb0044`, cluster new-p16-204) | `build-2-experiment.log` EXIT 0 | `test-3-simulated-56.log` | **EXIT 8**: `FAIL! : ...unresamplableImpulseIsRefused() '!loaded' returned FALSE. (loadImpulse accepted a 1 Hz impulse ...)` `Loc: [ConvolutionFftwPlanScopeTest.cpp(210)]` |
| 3. + the repair's guard in `atRate()` (return the resampled buffer only when `resampled->sampleRate() == rate`) | `build-3-experiment-guard.log` EXIT 0 | `test-4-simulated-56-with-guard.log` | EXIT 0, `1/1 Passed` |
| 4. Both experiment edits reverted with `git diff > experiment-both.patch && git apply -R experiment-both.patch` (EXIT 0, `git status --porcelain` empty), rebuilt | `build-4-restore.log` EXIT 0 | `test-5-restored-green.log` | EXIT 0, `1/1 Passed` |

State 2 reproduces the finding exactly: the assertion text, the file and line, and ctest's exit 8.
State 3 shows the cause and that the repair's hunk removes it. State 4 shows the worktree is back at
HEAD and green.

## Where the failure is real, and the fix that already exists

- `050/m0-train-56` contains `32c5b8f37c` "fix: cluster new-p16-204 - pass through an unusable target
  rate in resampleBuffer" and `676fdb0044` (the `needsNoConversion()` split). `resampleBuffer()` there
  returns the source untouched when `ratio < 1/256 || ratio > 256`, so `atRate()` receives the 1 Hz
  buffer unconverted, its "nonempty result" branch accepts it, and `loadImpulse()` returns true -
  the assertion that is green on this base fails there. `git diff HEAD 050/m0-train-56 --
  src/core/SampleBufferResample.cpp` shows the whole change.
- `fix/repair-1795871059643270468`, commit `fc0b8fd75e` (parent `21784f4f62`, a merge into
  `050/m0-train-56`), changes exactly that branch of `atRate()`: "it now rejects nonempty results
  whose rate differs from the requested rate, retaining the previous kernel"
  (`docs/qwen-fixes-2026-10/convolution-train-56.md` in that commit), and records the same failure:
  *"before the fix, exit 8, `unresamplableImpulseIsRefused` accepted the 1 Hz impulse"*. State 3 of my
  experiment is an independent confirmation of that hunk.

## Why no product change is committed here

- The procedure's 4b cannot be satisfied at this base: revert the guard and the test still passes
  (state 1), because at `050/m0-train-55` the resampler throws before the guard can matter. A fix whose
  regression test passes without it is a wrong test, so committing the guard as a "fix" here would be
  a claim I cannot prove on this tree.
- The guard is already carried by `fc0b8fd75e` on a branch based on `050/m0-train-56`, at the same six
  lines of `atRate()`. Adding it again on this base would change no test outcome and would collide
  with that branch's hunk in the merge train.
- So this is a claim-only closure. If `fix/repair-1795871059643270468` is set aside, the six-line hunk
  of `fc0b8fd75e` is the fix to take for train-56; state 3 above is the evidence that it is sufficient.

## Test matrix checked (procedure step 3)

| Path | Covered by | State on this base |
| --- | --- | --- |
| normal path (kernel built from a real impulse, convolves) | `theKernelStillConvolves`, `validImpulseLoads` (at the engine's rate and at another valid rate) | PASS (`test-repeat.log`) |
| planner-call scoping (the cluster-409 contract) | `thePlansLiveInsideTheScope`, `loadingAnImpulseKeepsThePlannerCallsInAScope` | PASS |
| failure path (unloadable / undecodable impulse) | `unresamplableImpulseIsRefused`, `undecodableImpulseIsRefused` | PASS |
| exhaustion / degenerate input (resample to nothing, one-frame fallback) | `emptyResampleOfAShortImpulseKeepsTheFallback`, `veryShortImpulseStillLoads` | PASS |
| reconfiguration (a second `loadImpulse()` on one effect; rate-change rebuild) | `validImpulseLoads` (two loads), rate-change path exercised by `DeviceDspTest::theConvolutionReverbDropsOldRateStateOnASampleRateChange` (binary not built in this tree) | not run here (no product change) |
| audio-thread constraints | `ConvolutionKernel::process()`/`convolveChannel()` untouched; the scope is control-thread only (`plugins/ConvolutionReverb/ConvolutionFftw.h:35-51`, class at `:52`) | unchanged |
| supported-platform build | C++20, no Qt-6-only API in the test (`QTemporaryDir`, `QVERIFY`, `QStringLiteral`); FFTW is `REQUIRED` (`CMakeLists.txt:723`) | builds here EXIT 0 |

## Registration and gates

No product file, header, test or list file changed, so `tests/fork-sources.txt` /
`tests/upstream-modifications.txt` need no entry beyond this report's own line.

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gate-1-feature-check.log`), EXIT 0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   No product change is committed, so there is nothing to revert; the equivalent proof is the
   experiment: with the defect's precondition present the existing regression fails
   (`test-3-simulated-56.log`, EXIT 8, `'!loaded' returned FALSE`, `ConvolutionFftwPlanScopeTest.cpp(210)`),
   with the repair's guard it passes (`test-4-simulated-56-with-guard.log`, EXIT 0), and at this base it
   passes either way (`test-5-restored-green.log`, EXIT 0). A RED at this base is impossible, which is
   exactly why the verdict is FALSE-POSITIVE rather than FIXED.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The seam is
   `ConvolutionFftwScope::guardedPlannerCalls()` / `unguardedPlannerCalls()`
   (`plugins/ConvolutionReverb/ConvolutionFftw.cpp:40-43` and `:76-90`), two `std::atomic` counters and a
   `thread_local` depth, and the cases are driven synchronously on the test thread; there is no clock, no
   sleep and no thread in `tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp`. 10 consecutive runs: 0
   failures (`test-repeat.log`). The one case about rates carries its own precondition assertion
   (`:200`) so it cannot pass vacuously.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
   Nothing changed here. I did check the callers of the code the experiment touched:
   `atRate()` is called only from `buildKernel()` (`ConvolutionReverb.cpp:237`), reached from
   `loadImpulse()` (`:217`), `ConvolutionReverbControls::loadSettings()` (`:160-174`), the
   `sampleRateChanged` lambda (`:177-189`) and `plugin.impulse_load`
   (`src/core/ControlCommandsDeviceTools.cpp`). The repair's guard keeps the documented `expected == 0`
   one-frame fallback (`ConvolutionReverb.cpp:125`) untouched, so the two cases that pin it still pass
   under state 3.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** No file changed, so nothing about
   save/load, projects or parameters changes. The limit the repair adds (a converted buffer must carry
   the requested rate) cannot hit a legitimate caller: `resampleBuffer()` constructs every converted
   buffer at the requested rate (`src/core/SampleBufferResample.cpp:92`), so only an unconverted
   pass-through is refused - which is the point.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
   that shows it."** `src/core/SampleBufferResample.cpp:69` (pass-through list excludes an unsupported
   ratio) and `plugins/ConvolutionReverb/ConvolutionReverb.cpp:118-122` (the throw becomes `nullptr`)
   together show the 1 Hz impulse is refused on this base; `tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp:210`
   is the assertion that therefore holds. The state-2 run shows what must be added to the tree for it to
   fail, and `git diff HEAD 050/m0-train-56 -- src/core/SampleBufferResample.cpp` shows that change is
   not here.

## Other findings (not fixed here)

1. **`ctest` "Not Run" is counted as a failure.** Any test whose target is not built fails its `ctest -R`
   entry with exit 8 (`test-1.log`, `test-6-not-run.log`). A sweep that runs `ctest` on a tree where only
   `zene` was built reports every test as failing.
2. **`atRate()` returns a buffer whose rate is not the requested rate on the one-frame fallback**
   (`plugins/ConvolutionReverb/ConvolutionReverb.cpp:125`, `return source;`). That is intended - it is
   pinned by `emptyResampleOfAShortImpulseKeepsTheFallback` (cluster new-p10-94) - but it is the reason
   the *nonempty* branch must compare the rate, as the repair does.
3. **`DeviceDspTest` is not built in this lane's build tree**, so the sibling test that compiles
   `plugins/ConvolutionReverb/ConvolutionKernel.cpp` into its binary (`tests/src/core/DeviceDspTest.cpp:126`)
   was not run in this session.
