FIXED

new-p14-369: FIXED (REAL, test-side). The render stimulus repeated the same ramp in every block, so a
render that returned blocks in the wrong order produced audio indistinguishable from a correct render.
The stimulus now carries a distinct deterministic level per block and the offline render's WHOLE output
sequence is asserted, not every 97th frame.

## What was wrong, with the code

Pre-fix stimulus (`git show HEAD:tests/src/wasm/WasmWorkerPoolTest.cpp`, lines 108-118):

```cpp
//! The stimulus: a rising ramp inside one block, repeated - so a block that
//! was dropped, reordered or processed twice shows up as a displaced sample.
std::vector<float> stimulus(std::uint32_t frames, float scale = StimulusGain)
{
	std::vector<float> out(frames, 0.0f);
	for (std::uint32_t i = 0; i < frames; ++i)
	{
		out[i] = scale * static_cast<float>(i % TestBlockFrames) / static_cast<float>(TestBlockFrames);
	}
	return out;
}
```

`i % TestBlockFrames` makes every 256-frame block identical, so any block-aligned permutation of the
output is bit-identical to a correct render: the comment's "reordered ... shows up as a displaced
sample" was false, and a block duplicated or dropped-and-refilled at a block boundary is invisible for
the same reason.

Why the test could not fall back on the pool: the subject is assembled serially.
`src/wasm/WasmOfflineRender.cpp:184-193` submits one block and collects it before submitting the next
("the block is collected before the next is submitted"), and `src/wasm/WasmWorker.cpp:500-511`
(`WasmWorker::collect`) pops the oldest result in the worker's SPSC queue without any block identity.
Block order is therefore a property of the render loop plus the module's own state, and the only oracle
for it is the samples - which the repeated ramp made blind. That is the defect: the test's stated claim
was not measured. No product behaviour is wrong today; the file's own header promises "how it avoids
proving nothing", and this was a proof that could not fail.

## The fix (tests/src/wasm/WasmWorkerPoolTest.cpp)

- `stimulus()` at lines 108-127: every block keeps the in-block ramp but gets its own level
  (`level = (block + 1) / (blocks + 1)`), so no two blocks carry the same samples and any block swap is
  a displaced sample at every frame of the moved blocks. Same signature, same determinism, no RNG, no
  clock.
- `firstDisplacedFrame()` at lines 137-170 (`swapBlocks()` at 129-135): compares the WHOLE sequence
  against `RenderParam0 * input`, reports the first frame that is not with its block and offset, and
  tests `!(fabs(...) < 1e-6f)` - the negation of the comparison the old stride loop asserted - so a NaN
  sample is a mismatch (Round 2).
- `testOfflineRenderIsDeterministicWithinTheMeasuredFloor()` at lines 955-970: the old every-97th-frame
  stride through the pooled runs is replaced by the full-sequence check, for the pooled runs AND the
  inline control runs. A stride can step over a moved block; the sequence cannot.
- `testTheStimulusRevealsBlockReordering()` at lines 1053-1098 (new slot, line 362): drives the
  same render twice, with blocks 1 and 2 swapped in the input, and requires the swap to reach the
  samples (`compareRenders(...).differingFrames >= 2 * TestBlockFrames`) and each render to still equal
  `RenderParam0 *` its own input, frame for frame.
- `testTheFullSequenceCheckReportsNaNSamples()` at lines 1100-1119 (new slot, line 363): a silent render
  of a silent input is accepted, and the same render with a NaN at frame 775 must be reported at frame
  775 (Round 2).

Callers of `stimulus()` are the two sites above (`:929` determinism test, `:1032`/`:1033`
`testADifferentStimulusRendersDifferently`); both pass unchanged in behaviour. No header, no product
file, no command, no undo path and no control-command snapshot entry is touched.

## Round 2: the weakened check (reviewer point)

The first submission's mismatch predicate was `std::fabs(run.output[frame] - expected) >= 1e-6f`. A NaN
makes every ordered comparison false, so that predicate was false for a NaN sample and the full-sequence
check would have reported a NaN output as a match - weaker than the stride assertion it replaced, which
was `std::fabs(...) < 1e-6f` (false for NaN, therefore a failure). The predicate is now the negation of
that old comparison (`tests/src/wasm/WasmWorkerPoolTest.cpp:159`), and
`testTheFullSequenceCheckReportsNaNSamples()` (`:1100-1119`) holds it there: a silent render of a silent
input is accepted, and the same render with `std::nanf("")` at frame 775 is reported at frame 775.

Both tests exist in the RED state of the round-2 reversal, so the run without the fix fails twice:
`testTheStimulusRevealsBlockReordering` (the finding) and `testTheFullSequenceCheckReportsNaNSamples`
(the weakened check) - exit 2. With the fix restored: exit 0, 24 passed.

Round-2 commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-369.r2/logs/`):

| # | Command | EXIT | Result |
| --- | --- | --- | --- |
| 001 | `bash scratch-build-WasmWorkerPoolTest.sh` (state as submitted) | 0 | |
| 002 | `./WasmWorkerPoolTest` | 0 | `23 passed` - the state the reviewer saw |
| 003 | rebuild after adding the NaN test (predicate still `>=`) | 0 | |
| 004 | `./WasmWorkerPoolTest` (NaN test, weak predicate) | 1 | `FAIL! testTheFullSequenceCheckReportsNaNSamples() '!reported.isEmpty()' returned FALSE. (a NaN output sample was accepted as matching its input)` |
| 005 | rebuild after the negated predicate | 0 | |
| 006 | `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 007 | `git apply -R logs/fix.patch` (stimulus, full-sequence check and NaN predicate reverted; both tests kept) | 0 | |
| 008 | rebuild | 0 | |
| 009 | `./WasmWorkerPoolTest` (fix reversed) | 2 | 2 failed: `'ordered != swapped'` (line 1054) and `'!reported.isEmpty()'` (line 1100) |
| 010 | `git apply logs/fix.patch` | 0 | |
| 011 | rebuild | 0 | |
| 012 | `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 013 | `cmake -S . -B build -DWASMTIME_ROOT=...` (retry, for the ctest point) | 97 | `bunny-guard: configuring is the parent's job ...` |
| 014 | `ctest -N -R Wasm` from `build/tests` | 0 | `Total Tests: 0` |
| 015 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 .../feature_check.py <worktree>` | 0 | 8/8 PASS |

## Proof that the test has teeth

1. Fix absent, regression test present (step 4b): `git apply -R logs/fix.patch`, rebuild, run -
   exit 1, `FAIL! testTheStimulusRevealsBlockReordering() 'ordered != swapped' returned FALSE`.
   Restore: `git apply logs/fix.patch`, rebuild, run - exit 0, 23 passed.
2. The failure mode the finding names, injected into the product (never committed; the product file
   was restored byte-for-byte and `git diff -- src/` is empty): in `renderThroughPool`, blocks 1 and 2
   of the pooled output are swapped with `std::swap_ranges`. With the fixed test: exit 2, two failures,
   both at `frame 256 (block 1, offset 0) is 4.42165e-05, not 2.94777e-05` - the determinism test's
   full-sequence check and the new ordering test. With the pre-fix test file from `HEAD`, compiled
   against the SAME faulty product: exit 0, 22 passed. That is the finding, demonstrated: the old test
   passed over a product that reordered blocks, the new one fails on it.
3. `012`/`013`/`014`: fix restored, product clean, rebuilt: exit 0, 23 passed, 0 failed, 0 skipped.
4. Round 2 repeated the reversal with the NaN predicate included in the fix and both tests present:
   `009` exit 2 (two failures: the ordering test and the NaN test), `012` exit 0 with 24 passed. The
   round-1 numbers above are the first round's; the round-2 table is in its section.

## Where this ran, and why not with ctest

This lane's build tree is configured `WANT_WASM=OFF` (`build/CMakeCache.txt`), so `WasmWorkerPoolTest`
does not exist there and `ctest -N -R Wasm` reports `Total Tests: 0` (log 027). Lane configure is
refused by the owner guard (log 001: `bunny-guard: configuring is the parent's job ...` exit 97), so the
target cannot be added here. Round 2 retried both: configure exit 97 (r2 log 013), and `ctest -N -R
Wasm` still lists `Total Tests: 0` (r2 log 014). The wasmtime C API this target needs is present in the program's main
checkout (`zene-cachyos/third_party/wasmtime`, the pinned 48.0.1 C API, which that tree builds).
I therefore compiled the same test binary directly from this worktree's sources, with the same defines
(`LMMS_TESTING`, `WASM_TEST_DISABLE_PARALLEL_COMPILATION`, `WASM_MODULE_DIR`) and the same wasmtime
library, and ran it: `logs/scratch-build-WasmWorkerPoolTest.sh`. The subject module is assembled from
this worktree's `modules/wasm/gain.wat` with the project's own `tools/wasm/wat2wasm.cpp`. This is real
execution of the real test code, but it is not a `ctest` run, and the whole `Wasm*` family is
unavailable in this tree for the same reason (the 22 pre-existing cases in the same binary did run, and
passed, in every run below).

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-369.r1/logs/` (numbered as below). All test
runs were from the scratch build directory named in the script; `QT_QPA_PLATFORM=offscreen` was already
set. `cmake --build` was not used for the test target: it does not exist here (see above).

| # | Command | EXIT | Result |
| --- | --- | --- | --- |
| 001 | `cmake -S . -B build -DWASMTIME_ROOT=.../zene-cachyos/third_party/wasmtime` | 97 | refused by the lane guard; the tree stays `WANT_WASM=OFF` |
| 002 | first `bash scratch-build-WasmWorkerPoolTest.sh` (moc was Qt5) | 1 | `#error This file was generated using the moc from 5.15.19`; switched to `/usr/lib/qt6/moc` |
| 003 | `bash scratch-build-WasmWorkerPoolTest.sh` | 0 | baseline binary built |
| 004 | `./WasmWorkerPoolTest` (HEAD test, HEAD sources) | 0 | `22 passed, 0 failed, 0 skipped, 4462ms` |
| 005 | rebuild after adding the new test (fix absent) | 0 | |
| 006 | `./WasmWorkerPoolTest` (RED) | 1 | `FAIL! testTheStimulusRevealsBlockReordering() 'ordered != swapped' returned FALSE` (test file line 1051) |
| 007 | rebuild with the stimulus + full-sequence fix | 0 | |
| 008 | `./WasmWorkerPoolTest` (GREEN) | 0 | `23 passed, 0 failed, 0 skipped` |
| 009 | `git apply -R logs/fix.patch` (fix hunks reversed; step 4b) | 0 | stimulus and stride loop back to pre-fix |
| 010 | rebuild | 0 | |
| 011 | `./WasmWorkerPoolTest` (fix reversed) | 1 | same FAIL as 006 |
| 012 | `git apply logs/fix.patch` | 0 | fix restored |
| 013 | rebuild | 0 | |
| 014 | `./WasmWorkerPoolTest` | 0 | `23 passed, 0 failed, 0 skipped` |
| 015 | rebuild with the product reorder injected (`std::swap_ranges` on blocks 1/2 of `renderThroughPool`'s output) | 0 | |
| 016 | `./WasmWorkerPoolTest` (fixed test, faulty product) | 2 | 2 failed: determinism test (line 964) and ordering test (line 1088), both `frame 256 (block 1, offset 0) is 4.42165e-05, not 2.94777e-05` |
| 017 | `git apply -R logs/fix.patch` (fix hunks out, new test still present) | 0 | |
| 018 | rebuild | 0 | |
| 019 | `./WasmWorkerPoolTest` | 1 | only `'ordered != swapped'` fails - the stimulus half of the fix |
| 020 | `TEST_SRC=<HEAD test copy> OUT=<separate dir> bash scratch-build-WasmWorkerPoolTest.sh` | 0 | pre-fix test binary, same faulty product |
| 021 | pre-fix `./WasmWorkerPoolTest` (faulty product) | 0 | `22 passed, 0 failed, 0 skipped` - the finding's harm, reproduced |
| 022 | `cp` the product file back from the pristine copy; `git apply logs/fix.patch` | 0 | `git status` shows only `M tests/src/wasm/WasmWorkerPoolTest.cpp`; `git diff -- src/ include/ plugins/` empty |
| 023 | rebuild (fixed test, clean product) | 0 | |
| 024 | `./WasmWorkerPoolTest` | 0 | `23 passed, 0 failed, 0 skipped, 4672ms` |
| 025 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 .../feature_check.py <worktree>` | 0 | 8/8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length: "no new item in your files") |
| 026 | `cmake --build build --target zene -j4` | 0 | `[100%] Built target zene` |
| 027 | `ctest -N -R Wasm` (from build/tests) | 0 | `Total Tests: 0` - the family is not configured in this tree |
| 028 | `python3 .../submit_check.py <worktree> new-p14-369` | 0 | `RESULT: PASS - submit`; the ASK list is answered below |

## Registration

`tests/upstream-modifications.txt` line 2301 (the existing entry for this inherited test) gains one
reason for this change: the distinct per-block stimulus and the full-sequence assertion. The file is
already in `tests/all-sources.txt:3849`; no new file is added, so `tests/fork-sources.txt` is unchanged.

## Files changed

- `tests/src/wasm/WasmWorkerPoolTest.cpp`: per-block stimulus level, `swapBlocks`/`firstDisplacedFrame`
  helpers with a NaN-rejecting predicate, full-sequence assertion in the determinism test, new
  `testTheStimulusRevealsBlockReordering` and `testTheFullSequenceCheckReportsNaNSamples`.
- `tests/upstream-modifications.txt`: reason for the change, appended to the existing entry.
- `docs/qwen-fixes-2026-10/cluster-new-p14-369.md`: this report.

## Self-check

- **The regression test FAILS with the fix reverted and PASSES with it.** This fix has no product
  file: the defect is in the test's own measurement code, and `git diff -- src/ include/ plugins/` is
  empty (022), so the "product change" reverted here is the fix's two hunks - the stimulus and the
  full-sequence check - saved as `logs/fix.patch` and reversed with `git apply -R` against the file
  that produces the render stimulus. Reverted (`git apply -R logs/fix.patch`, log 009 exit 0), rebuilt
  (010 exit 0), run: exit 1 with the assertion named (011). Restored (012 exit 0), rebuilt (013 exit 0),
  run: exit 0, 23 passed (014). The same pair was observed in the natural RED-first order: 006 exit 1,
  008 exit 0. Independently of that reversal, the oracle was proved against a real product fault: with
  blocks 1 and 2 of `renderThroughPool`'s output swapped, the fixed test fails (016 exit 2) while the
  pre-fix test from HEAD passes (021 exit 0). Round 2 repeated the reversal with the NaN predicate
  included in the fix: `009` exit 2 (two failures), `012` exit 0 with 24 passed.
- **The old assertion's NaN rejection is kept (round 2).** The predicate is the negation of the stride
  loop's `fabs(...) < 1e-6f` (`tests/src/wasm/WasmWorkerPoolTest.cpp:159`), not `fabs(...) >= 1e-6f`,
  so a NaN sample is a mismatch instead of a match. `testTheFullSequenceCheckReportsNaNSamples()`
  proves both sides: with the `>=` predicate it fails (`004` exit 1), with the negation it passes
  (`006` exit 0). The round-2 reversal includes that predicate, so `009` fails on both tests and `012`
  is green.
- **The test is deterministic.** No sleeps, threads, timers or RNG are added. The stimulus is a pure
  function of `frames`/`scale` and the constants `TestBlockFrames=256`, `TestFrames=8192`; the swap is
  two fixed block indices; the expectation is `RenderParam0 * input`, computed exactly (0.5 is a power
  of two, so no rounding). The injected values are the temporary product fault used for evidence
  (016/021), which is not committed - `git diff -- src/` is empty (022) - and the `std::nanf("")` sample
  the NaN test places at the fixed frame 775; neither depends on a clock, a sleep or the environment.
- **No acceptance criterion was skipped.** The finding's two requirements are each proven by a test run
  here: "distinct, deterministic sample pattern" (the stimulus half: 006/011 fail, 008/014 pass) and
  "assert the full output sequence" (the full-sequence oracle: with a block reorder injected, 016 fails
  at frame 256, and the pre-fix test in 021 does not).
- **Undo and commands.** Nothing here is a model edit, an undo step or a control command; no command
  file and no `commands_snapshot.json` is touched, so the ControlCommandsSnapshot canary cannot move.
- **Realtime.** No product code is changed and no allocation, lock, wait, log or signal is added to any
  audio-path function. The test code runs on the test thread only. The temporary fault injection used
  `std::swap_ranges` on the render's own result vector (a control-thread offline render), was never
  committed, and the product file is byte-identical to `HEAD` (022, 026).
- **Fix at the cause and complete.** The cause is the stimulus' structure plus a sampled-stride oracle
  in the one test that claims block order is visible. Both are changed. Its two callers were re-run
  (008/014/024) and keep their behaviour: the 0.25/0.75-scale comparison still separates the two renders
  (log 008: `8192 frames differ, max |d| 0.241481`) and the determinism verdict is unchanged
  (`0 of 8192 frames differ`). No header changed, so there is no rebuild list.
- **No collateral damage.** Only test-local `std::vector<float>` data is affected: no project file
  format, save/load path, limit or product check is touched, and old projects cannot depend on a test
  stimulus. `zene` rebuilds clean (026).
- **ALREADY-FIXED/FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the pre-fix code
  is quoted above from `HEAD`.
- **Why no `ctest` run of the `Wasm*` family.** The family is not configured in this tree
  (`Total Tests: 0`, 027) and lane configure is refused (001). Recorded as a limitation, not a pass;
  the equivalent cases from the same binary did pass in every run (004, 008, 014, 021, 024).

## Other findings

- This lane's build tree cannot host any `Wasm*` test (`WANT_WASM=OFF`, no wasmtime under
  `third_party/`), and the lane guard refuses `cmake -S/-B`. A lane that is supposed to verify wasm
  findings needs the parent to configure with `-DWASMTIME_ROOT=<checkout>/third_party/wasmtime`.
- `WasmWorker::collect()` (`src/wasm/WasmWorker.cpp:500-511`) returns the oldest queued result with no
  block identity. The offline render is correct only because it keeps one block in flight; a future
  pipelined render path would need an identity check rather than a FIFO pop. Not changed here - it is
  not this finding.
- `initTestCase()` in this test file still `QSKIP`s when `gain.wasm` is absent (pre-existing). I did not
  add or copy any skip; the run above shows `0 skipped` because the module is present.
