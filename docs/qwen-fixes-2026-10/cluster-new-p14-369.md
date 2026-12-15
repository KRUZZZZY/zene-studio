FIXED

new-p14-369: FIXED, with one mechanism in the finding falsified. The real defect is the test's own
measurement: a stimulus that repeated the same ramp in every block, an oracle that sampled every 97th
frame, and a comment that claimed a reordering was visible. All three are fixed (commits `da0f37f541`,
`23b7b9f5ba`, and this round). The finding's stated harm - "the pool returns blocks in the wrong order" -
cannot happen in this render path: it is excluded by `src/wasm/WasmOfflineRender.h:152-156`, and it is
recorded here as a false mechanism rather than fixed.

## Verdict, with the code

Real, fixed at HEAD and kept in this round:

1. **The repeated ramp.** At the base commit `8e48d6bd35`, `stimulus()` was
   `scale * (i % TestBlockFrames) / TestBlockFrames` (`tests/src/wasm/WasmWorkerPoolTest.cpp:108-118`
   at that commit): every 256-frame block was bit-identical, so any block-aligned permutation of the
   output was indistinguishable from a correct render.
2. **The sampled oracle.** The same commit asserted the render against its input on a stride,
   `for (i = 0; i < TestFrames; i += 97)` (`:910-920`, the assertion at `:914`), instead of on the whole
   sequence.
3. **The overclaiming comment.** `:47-48` ("a render that dropped or reordered blocks is visible in the
   samples") and `:108-109` ("a block that was dropped, reordered or processed twice shows up as a
   displaced sample") claimed a property the test did not measure.

False mechanism, recorded and not claimed as fixed: **"The pool returns blocks in the wrong order."**
The offline render keeps one block in flight by contract - `src/wasm/WasmOfflineRender.h:152-156`: "Offline
means one block in flight at a time: a block is always collected before the next is submitted, so a
module's own state advances in block order and no block can be reordered or dropped" - and the
implementation matches it: `src/wasm/WasmOfflineRender.cpp:184-193` submits one block, waits for its
`collect()` and only then submits the next, writing it at `render.output[offset ...]` (`:201-205`).
`WasmWorker::collect()` is a FIFO pop of the oldest result (`src/wasm/WasmWorker.cpp:500-511`); with one
block in flight there is nothing to reorder. So no live misordering was ever possible on this path, and
the finding's "when" is false even though its "what" (the stimulus cannot show a block permutation) is
true. What the render *can* express is a block dropped, served twice, or overwritten by the one before it
(a module that does not advance its state) - that is the fault the oracle test below injects.

## What changed (this round, on top of the two earlier commits)

- `testTheStimulusRevealsBlockReordering` and its `swapBlocks()` helper are **removed**. That test
  compared two renders with two input blocks swapped, which only means something if the pool can reorder
  blocks - the false mechanism above.
- `testTheFullSequenceCheckReportsASequencingFault()` (lines 1051-1076, slot 354) replaces it at the
  predicate level: it builds a correct output (`RenderParam0 * input`) and requires
  `firstDisplacedFrame()` to accept it; then it overwrites block 2 (frames 256-511) with block 1 (frames
  0-255) and requires the report to name **frame 256**. With a stimulus that repeats per block the
  overwrite is invisible and the test fails, so this one test holds both the stimulus and the oracle.
- `testTheFullSequenceCheckReportsNaNSamples()` (lines 1078-1097, slot 355) is kept from round 2: a NaN
  output must be reported, and a silent render of a silent input must not be.
- Kept from the earlier rounds: the per-block stimulus (`:108-127`), the full-sequence assertion for the
  pooled and inline runs (`:954-969`), and the NaN-rejecting predicate `!(fabs(...) < 1e-6f)` (`:151`).
- Comments that said "reordered" now name the faults this path can express (`:47-48`, `:108-113`,
  `:129-134`, `:956`). No product file, header, command or undo path is touched
  (`git diff -- src/ include/ plugins/` empty, log 021).

## Proof in this run

Every command below was run in this session; all logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-369.r3/logs/`. The binary is built from this
worktree's sources by `logs/scratch-build-WasmWorkerPoolTest.sh` (same defines as the CMake target:
`LMMS_TESTING`, `WASM_TEST_DISABLE_PARALLEL_COMPILATION`, `WASM_MODULE_DIR`; the subject module is
assembled from this worktree's `modules/wasm/gain.wat` by the project's own `tools/wasm/wat2wasm.cpp`).
The log folder's `fix.patch` reverts the three fix hunks and keeps both regression tests;
`nan-negative-control.patch` reverts only the NaN predicate.

| # | Command | EXIT | Result |
| --- | --- | --- | --- |
| 001 | `bash scratch-build-WasmWorkerPoolTest.sh` (HEAD state) | 0 | baseline binary |
| 002 | `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 003 | rebuild after replacing the ordering test with the sequencing test | 0 | |
| 004 | `./WasmWorkerPoolTest` | 0 | `24 passed`; `PASS testTheFullSequenceCheckReportsASequencingFault` |
| 005 | `git apply -R logs/fix.patch` (stimulus, full-sequence check and NaN predicate reversed; both tests kept) | 0 | RED state |
| 006 | rebuild | 0 | |
| 007 | `./WasmWorkerPoolTest` (fix reversed) | 2 | `FAIL! testTheFullSequenceCheckReportsASequencingFault ... (the overwritten block was reported as a match, not at frame 256)` at line 1057, and `FAIL! testTheFullSequenceCheckReportsNaNSamples ... (a NaN output sample was accepted as matching its input)` at line 1078; `22 passed, 2 failed` |
| 008 | `git apply logs/fix.patch` | 0 | fix restored |
| 009 | rebuild | 0 | |
| 010 | `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 011 | `git apply -R logs/nan-negative-control.patch` (NaN predicate only) | 0 | |
| 012 | rebuild | 0 | |
| 013 | `./WasmWorkerPoolTest` (NaN control) | 1 | one failure: `testTheFullSequenceCheckReportsNaNSamples`; the sequencing test passes, so the two checks are independent; `23 passed, 1 failed` |
| 014 | `git apply logs/nan-negative-control.patch` | 0 | predicate restored |
| 015 | rebuild | 0 | |
| 016 | `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 017 | `sed -n '/WANT_WASM/p' build/CMakeCache.txt` | 0 | `WANT_WASM:BOOL=OFF` |
| 018 | `cmake -S . -B build -DWANT_WASM=ON -DWASMTIME_ROOT=.../zene-cachyos/third_party/wasmtime` | 97 | `bunny-guard: configuring is the parent's job; the lane build tree is already configured.` |
| 019 | `cmake --build build --target WasmWorkerPoolTest -j4` | 2 | `make: *** No rule to make target 'WasmWorkerPoolTest'.  Stop.` |
| 020 | `ctest -N -R Wasm` (from `build/tests`) | 0 | `Total Tests: 0` |
| 021 | `git diff --stat -- src/ include/ plugins/` | 0 | empty: no product file changed |
| 022 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 .../feature_check.py <worktree>` | 0 | 8/8 PASS; every row `PASS`, ratchets "no new item in your files" |
| 023 | final rebuild (after aligning the comments with the contract) | 0 | |
| 024 | final `./WasmWorkerPoolTest` | 0 | `24 passed, 0 failed, 0 skipped` |
| 025 | `python3 .../submit_check.py <worktree> new-p14-369` | 0 | `RESULT: PASS - submit`; the ASK list is answered below |
| 026 | provenance assertion over `logs/proof.json` | 0 | every `path` in the manifest starts with this run's log directory |

Step 4b is logs 005-010: the reversal (005 exit 0) makes the regression fail (007 exit 2), the restore
(008 exit 0) makes it pass (010 exit 0). Round 2's 4b is in that run's folder; this run's is the one
recorded here.

## The ctest gap (stated once)

`WasmWorkerPoolTest` cannot be configured or run through CTest in this lane: the tree is
`WANT_WASM:BOOL=OFF` (017), lane configure is refused by the owner guard with exit 97 (018), the build
target does not exist - `make: *** No rule to make target 'WasmWorkerPoolTest'. Stop.`, exit 2 (019) -
and `ctest -N -R Wasm` lists `Total Tests: 0` (020). This is a missing capability of the build tree, not a
test result, and it is not claimed as one. CTest evidence appears as soon as the parent configures a tree
with `-DWANT_WASM=ON` and the pinned wasmtime 48.0.1 C API (already present at
`zene-cachyos/third_party/wasmtime`, the path `scripts/fetch-wasmtime.sh` installs); the same file then
runs as `ctest -R '^WasmWorkerPoolTest$'` from `build/tests`. Until then the runs above are a direct
compile of the same sources with the same defines and that C API. No cross-run log is cited as evidence:
everything in this report and in `logs/proof.json` is from this run.

## Registration and files changed

- `tests/src/wasm/WasmWorkerPoolTest.cpp`: the sequencing test replaces the render-level swap test,
  `swapBlocks()` removed, comments aligned with the header contract. The earlier rounds' stimulus,
  full-sequence check and NaN predicate remain.
- `tests/upstream-modifications.txt:2301`: the reason for this inherited file's change (added in round 1).
- `docs/qwen-fixes-2026-10/cluster-new-p14-369.md`: this report.

The test source is already registered in `tests/all-sources.txt:3849`; no new file is added, so
`tests/fork-sources.txt` is unchanged. `git status` is clean after the commit.

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** With the three fix hunks reversed
  (`git apply -R logs/fix.patch`, log 005 exit 0) and rebuilt (006 exit 0), the run fails: exit 2, the
  sequencing test reports "the overwritten block was reported as a match, not at frame 256" and the NaN
  test reports the accepted NaN (007). Restored (`git apply logs/fix.patch`, 008 exit 0), rebuilt (009),
  the run passes: exit 0, 24 passed (010). Re-applied again in this round's final state: 24 passed (024).
- **The two checks are independent.** Reverting only the NaN predicate (011 exit 0) and rebuilding (012)
  fails only `testTheFullSequenceCheckReportsNaNSamples` (013 exit 1, 23 passed); the sequencing test
  passes, so the NaN test is not riding on the stimulus change. Restored: 24 passed (016).
- **The test is deterministic.** No sleeps, threads, timers, RNG or wall-clock reads are added. The
  inputs are `stimulus(TestFrames)` (a pure function of `frames`, `scale` and the constants
  `TestFrames=8192`, `TestBlockFrames=256`), the fixed overwrite of block 2 by block 1, and one
  `std::nanf("")` at the fixed frame 775. The expectation `RenderParam0 * input` is exact: 0.5 is a power
  of two.
- **Fix at the cause and complete.** The cause is the test's measurement: the stimulus structure, the
  stride oracle, and the claim. The stimulus and the oracle are changed, the claim is corrected
  everywhere it appeared, and the render-level swap test that rested on the false mechanism is replaced
  by the predicate-level fault the render can express. Callers of `stimulus()` are the determinism test
  (`:929`), `testADifferentStimulusRendersDifferently` (`:1032`/`:1033`) and the new sequencing test
  (`:1063`); all ran green in every run above, including the 0.25/0.75-scale comparison (`MEASURED 8192
  frames differ, max |d| 0.241481`, log 024). No header changed, so there is no rebuild list.
- **No collateral damage.** Only test-local `std::vector<float>` data and comments are touched; no project
  file, save/load path, limit or product check changes, so old projects cannot be affected. `git diff --
  src/ include/ plugins/` is empty (021).
- **Realtime, undo, commands.** No product code runs on any thread differently: nothing is added to an
  audio path, no allocation, lock, wait or log. No undo step or control command is added and no
  `commands_snapshot.json` entry moves.
- **Verdict evidence for the false mechanism.** `WasmOfflineRender.h:152-156` states one block in flight
  and no reordering; `WasmOfflineRender.cpp:184-193` collects before the next submit;
  `WasmWorker.cpp:500-511` pops the oldest result. The finding's "when" is therefore not reachable in this
  path, which is why the fix targets the oracle instead of the render.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not the verdict: the repeated ramp and the stride were real at the
  base commit (`:108-118`, `:910-920` there) and are fixed here. Only the finding's harm mechanism is
  false, and that is recorded above rather than used as a verdict.
- **Provenance.** `logs/proof.json` lists only artifacts under this run's log directory, and `026`
  (exit 0) asserts that property over the manifest itself before submission; no r1 or r2 path appears
  in it.

## Other findings

- The lane's build tree cannot host any `Wasm*` test (`WANT_WASM=OFF`, no `third_party/wasmtime` in this
  worktree, lane configure refused). A lane expected to verify wasm findings needs the parent to
  configure with `-DWANT_WASM=ON -DWASMTIME_ROOT=<checkout>/third_party/wasmtime`.
- `WasmWorker::collect()` (`src/wasm/WasmWorker.cpp:500-511`) returns the oldest queued result with no
  block identity. That is correct for the serial offline render, but a future pipelined path would need
  an identity check rather than a FIFO pop. Not changed here - it is not this finding.
- `initTestCase()` in this test file `QSKIP`s when `gain.wasm` is absent (pre-existing, not added or
  copied by me). The runs above report `0 skipped` because the module is present.
