FIXED

# Cluster new-p23-93

`StemSeparator::separate()` now clears the caller's `StemSet` before it validates
anything, in both backends. The finding's stated mechanism is wrong and its symptom
is real; the fix is at the cause of the symptom.

## Decision: REAL (mechanism corrected)

The finding says "`readStems` leaves stale entries in `out` on partial failure ...
entries not overwritten by `readStems` remain". That mechanism does not exist:
`readStems` writes **every** entry, `0 .. NumStems-1`
(`src/core/ExternalProcessStemSeparator.cpp:119-134`), and `StemSet` is exactly
`std::array<std::shared_ptr<const SampleBuffer>, NumStems>` (`include/StemSeparation/StemTypes.h:64`),
so after `readStems` runs no entry can predate the call.

The symptom the finding describes is real, one step earlier: `separate()` has
refusal returns that happen **before** `readStems()` runs - no interpreter
(`src/core/ExternalProcessStemSeparator.cpp:244`), no CLI (`:259`), model absent
(`:264`), wrong sample rate (`:268`), empty mix (`:275`), temp dir (`:282`), mix
write (`:288`), mkpath (`:294`), child did not start (`:324`), and the cancellation
that ends before any output is written - and each of them left `out` exactly as the
caller passed it in. A caller that reused a `StemSet` therefore saw the stems of an
earlier run through a call that returned `Failed`. The sibling in-process backend
has the same shape (`src/core/OnnxRuntimeStemSeparator.cpp:239`; refusals at `:253`,
`:257`, `:264`, `:271`, `:286`, cancellation at `:324`), so the fix covers both and
the contract in the header now states the invariant
(`include/StemSeparation/StemSeparator.h:59-64`).

Fix: `out.fill(nullptr)` at the top of both `separate()` implementations
(`src/core/ExternalProcessStemSeparator.cpp:243`,
`src/core/OnnxRuntimeStemSeparator.cpp:250`). `std::array::fill` clears the shared
pointers; on the paths that reach it, `readStems()` fills all four entries again, so
a successful call is unchanged bit for bit. The only caller in the product,
`StemJobManager::runJob()` (`src/core/StemJobManager.cpp:631-637`), already passes a
fresh `StemSet`, so no production path changes behaviour except that a failed call
no longer exposes buffers it did not produce.

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | four stems, unchanged by the fix | `OnnxRuntimeStemSeparatorTest::testSeparatesWithTheStubModel`, `StemSplitPipelineTest::testSeparatorProducesFourStemsWithProgress` (unchanged) |
| failure, no child process | missing model; rate the backend refuses | `OnnxRuntimeStemSeparatorTest::testFailureLeavesNoStaleStems`, `StemPythonDiscoveryTest::failedSeparatePublishesNoStaleStems` |
| failure, child ran | CLI exits non-zero after writing no stem | covered by the same invariant: `readStems` already overwrote all entries on that path (`src/core/ExternalProcessStemSeparator.cpp:427`), so no change was needed; asserted indirectly by the rate/model cases |
| cancellation | cancellation before any output | `OnnxRuntimeStemSeparatorTest::testFailureLeavesNoStaleStems` (third case) |
| exhaustion | no resource limit exists on this path; nothing to exercise | - |
| reconfiguration | a second backend instance with another model path | both new tests build a separator per case with an explicit model path; `StemSplitPipelineTest::testAvailabilityHonoursConfiguredModelPath` unchanged |
| audio thread | `separate()` runs on the job worker thread only (`StemSeparator.h:39-40`); `fill` allocates, locks, waits and logs nothing; releasing stale `shared_ptr`s on the worker thread is what the job's own `StemSet` already does when it goes out of scope | n/a |
| platform | `std::array::fill` (C++11) and no Qt API used, so Qt 5.15/MSVC/macOS builds are unaffected | n/a |

Where the external-process regression lives: `tests/src/core/StemSplitPipelineTest.cpp`
is the area test, but its `initTestCase` skips the whole class when no interpreter
imports `onnxruntime` (`tests/src/core/StemSplitPipelineTest.cpp:144-147`), which is this machine
(`SKIP : StemSplitPipelineTest::initTestCase() ... No Python interpreter with the
'onnxruntime' module found`, log `test-1.log`; `Totals: 0 passed, 0 failed, 1 skipped`).
A regression there could not be proven here, so the external-process case lives in
`tests/src/core/StemPythonDiscoveryTest.cpp`, the other file that drives
`ExternalProcessStemSeparator::separate()`: its two cases pass an explicit
interpreter/CLI/model path and return before any child process starts, so they need
no `onnxruntime` and run on every supported host.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-93.r1/logs`.
Builds ran from the worktree root with `-j4`; test commands ran from `build/tests`.
No command was piped.

| Step | Exact command | Exit / result |
|---|---|---|
| RED, external process (`build-2.log`, `test-3.log`) | `cmake --build build --target StemPythonDiscoveryTest -j4` | 0 |
| | `ctest -R '^StemPythonDiscoveryTest$' --output-on-failure` | **8**; `8 passed, 1 failed`; `FAIL! ... failedSeparatePublishesNoStaleStems() ... (missing model: the drums buffer of the previous run survived)` and the same for `refused sample rate` |
| RED, ORT (`build-1.log`, `test-2.log`) | `cmake --build build --target StemSplitPipelineTest OnnxRuntimeStemSeparatorTest -j4` | 0 |
| | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure` | **8**; `16 passed, 1 failed`; three `FAIL!` lines, one per stale-stem case |
| GREEN (`build-3.log`, `test-4.log`, `test-5.log`) | `cmake --build build --target zene StemSplitPipelineTest StemPythonDiscoveryTest OnnxRuntimeStemSeparatorTest StemPythonDiscoveryServiceTest StemJobManagerTest StemJobLoaderTest StemQualityTest StemExportTest ControlStemExportTest ControlStemWavTest StemSplitMenuTest StemSplitBackgroundTest -j4` (the header change) | 0 |
| | `cmake --build build --target StemModelStoreTest -j4` | 0 |
| | `ctest -R 'Stem' --output-on-failure` | **0**; `100% tests passed out of 17` (15 ran, `ControlStemCommands` and `StemQualityBench` skipped: `no python interpreter with the onnxruntime module on this host` / `No module named 'onnxruntime'`, logged in `test-8.log`, pre-existing and unrelated) |
| GREEN per slot (`test-6.log`, `test-7.log`) | `ctest -R '^StemPythonDiscoveryTest$' -V` | **0**; `PASS : ...failedSeparatePublishesNoStaleStems()`, `Totals: 9 passed, 0 failed, 0 skipped` |
| | `ctest -R '^OnnxRuntimeStemSeparatorTest$' -V` | **0**; `PASS : ...testFailureLeavesNoStaleStems()`, `Totals: 17 passed, 0 failed, 0 skipped` |
| 4b reverse (`build-5.log`, `test-9.log`, `test-10.log`) | `git diff -- src/core/ExternalProcessStemSeparator.cpp src/core/OnnxRuntimeStemSeparator.cpp include/StemSeparation/StemSeparator.h > .../logs/fix.patch` | 0 |
| | `git apply -R .../logs/fix.patch` | 0 |
| | `cmake --build build --target StemPythonDiscoveryTest OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4` | 0 |
| | `ctest -R '^StemPythonDiscoveryTest$' -V` | **8**; `8 passed, 1 failed` (both stale cases fail) |
| | `ctest -R '^OnnxRuntimeStemSeparatorTest$' -V` | **8**; `16 passed, 1 failed` (all three stale cases fail) |
| 4b restore (`build-6.log`, `test-11.log`, `test-12.log`) | `git apply .../logs/fix.patch` | 0 |
| | `cmake --build build --target zene StemPythonDiscoveryTest OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4` | 0 |
| | `ctest -R '^StemPythonDiscoveryTest$' -V` | **0**; `9 passed, 0 failed, 0 skipped` |
| | `ctest -R '^OnnxRuntimeStemSeparatorTest$' -V` | **0**; `17 passed, 0 failed, 0 skipped` |
| gates (`gate-1.log`) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-93` | **0**; `PASS` for all eight rows, `RESULT: PASS` |

## Files changed

- `include/StemSeparation/StemSeparator.h` - the `out` contract now states the invariant.
- `src/core/ExternalProcessStemSeparator.cpp` - `out.fill(nullptr)` at the entry of `separate()`.
- `src/core/OnnxRuntimeStemSeparator.cpp` - the same line in the sibling backend.
- `tests/src/core/StemPythonDiscoveryTest.cpp` - `failedSeparatePublishesNoStaleStems` (external process).
- `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp` - `testFailureLeavesNoStaleStems` (in-process ORT).
- `docs/qwen-fixes-2026-10/cluster-new-p23-93.md` - this report.

All five product/test files were already registered in `tests/fork-sources.txt`
(`:1463`, `:1467`, `:2129`, `:2198`, and the two test sources), so no manifest
changed; the fork-sources and all-sources-reproduce gates pass unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `StemPythonDiscoveryTest` exit **8** (`test-9.log`), `OnnxRuntimeStemSeparatorTest`
  exit **8** (`test-10.log`). Restored: exit **0** in `test-11.log` and `test-12.log`.
  The pre-fix RED runs were also taken before the fix existed: `test-3.log` (exit 8) and
  `test-2.log` (exit 8).
- **The test is deterministic.** No sleeps, no wall-clock assertions, no threads.
  The cases use an injected sample rate (`StemModelSampleRate / 2`), a nonexistent
  model/interpreter path, a present fixture model, and a progress callback that
  returns `false` on its second call (cancel after one segment). Each failure return
  the test exercises happens before any child process is started.
- **The fix is at the cause and complete.** Both `StemSeparator::separate()`
  implementations clear `out` (`ExternalProcessStemSeparator.cpp:243`,
  `OnnxRuntimeStemSeparator.cpp:250`); `readStems()` already overwrote all entries, so the
  fix and the existing fill are consistent rather than duplicated in effect. The
  single product caller, `StemJobManager::runJob()` (`StemJobManager.cpp:631`), passes a
  fresh `StemSet`, so the change is invisible to it. The two test doubles
  (`StemJobManagerTest.cpp:81`, `StemJobLoaderTest.cpp:55`) were read: the failing one
  returns before writing `out`, and the manager never reuses its set, so neither needs
  the line.
- **No collateral damage.** On success both backends still assign all four entries
  (`readStems` for the external backend, the output copy in the ORT one), and the
  success tests of both backends still pass (`test-6.log`, `test-11.log`,
  `test-7.log`, `test-12.log`). No limit, format or save path was touched: the stems
  are in-memory buffers and nothing about them is persisted, so old projects load and
  render exactly as before. Nothing reads `out` after a non-success today, so no
  caller loses a value it used.
- **Verdict evidence.** REAL: `src/core/ExternalProcessStemSeparator.cpp:119-134`
  (readStems overwrites every entry, so its mechanism claim is wrong) against
  `:244-324` (the refusal returns before it) and `OnnxRuntimeStemSeparator.cpp:253-324`;
  the intended contract is `include/StemSeparation/StemSeparator.h:59-64`. The failing
  RED runs above are the observed symptom.
- **Sibling commands.** No command file changed, so there is no sibling command set
  to reconcile.
- **ALREADY-FIXED / FALSE-POSITIVE item: not applicable.** The verdict is FIXED, so
  there is no already-fixed or false-positive claim to cite; the code evidence for the
  REAL decision is in the bullet above.

## Other findings

- `StemSplitPipelineTest` cannot run on a host without a python `onnxruntime` module,
  because its `initTestCase` skips the whole class. The external-process regression
  therefore lives in `StemPythonDiscoveryTest` here; on a host with the module both
  files run. This is a test-layout limitation, not a defect introduced by this fix.
- `ControlStemCommands` and `StemQualityBench` skip on this host for the same missing
  module (pre-existing, logged in `test-8.log`); both are outside this cluster.
