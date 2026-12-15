ALREADY-FIXED

new-p9-502: ALREADY-FIXED — Vibed no longer passes decoded graph data to the fixed-size setter. `Vibed::loadSettings` calls the shared validating loader (`plugins/Vibed/Vibed.cpp:201-202`), which accepts only exactly `graph.length()` = `s_sampleLength` = 128 finite values (`src/core/WaveformData.cpp:123-130`, count/alignment/finiteness checks at `src/core/WaveformData.cpp:76-86`) and otherwise keeps the string's current or default shape and records one project-load error (`src/core/WaveformData.cpp:113-121`). The `assert` plus unbounded `setSamples(shp)` is gone from the product file; only the counted overload is used (`src/gui/widgets/Graph.cpp:556-564`). The fix is commit `dfff5c0f1c` (Q050-486), an ancestor of this branch's HEAD.

## Decision and evidence

The finding's own line 190 now resolves to the frozen pre-migration snapshot `tests/reference/Vibed/Vibed.cpp:188-193`, which still reads

```
int size = 0;
float* shp = nullptr;
base64::decode(elem.attribute("graph" + is), &shp, &size);

assert(size == 128 * sizeof(float));
m_graphModels[i]->setSamples(shp);
delete[] shp;
```

That file is verbatim pre-Part-C evidence for the migration harness, built only as `partc_ref_vibedstrings` for `PluginPortsMigrationTest` and explicitly not editable (`tests/CMakeLists.txt:4416-4426` "extracted verbatim", `tests/CMakeLists.txt:4632-4635` "the reference sources … cannot be edited"). The shipping plugin source is the fixed one:

| What | Where | State |
| --- | --- | --- |
| Vibed graph load | `plugins/Vibed/Vibed.cpp:201-202` | `waveform::loadGraph(elem, "graph"+is, *m_graphModels[i], "Vibed")` |
| Exact-count check | `src/core/WaveformData.cpp:74-80` | `count < max(minCount,1) \|\| count > maxCount` → `WrongLength`, no samples handed back |
| Strict base64, byte alignment, size bound | `src/core/WaveformData.cpp:50-73` | `AbortOnBase64DecodingErrors`, `bytes.size() % sizeof(float)`, `maxEncodedLength` before any allocation |
| NaN/inf refusal | `src/core/WaveformData.cpp:81-87` | `std::all_of(..., isfinite)` → `NonFinite` |
| Loader contract | `src/core/WaveformData.cpp:123-130` | `setSamples(decoded.samples.get(), decoded.count)` only when `ok()`; else `reportRefused` and the graph keeps its shape |
| Bounded setter | `src/gui/widgets/Graph.cpp:556-564` | `std::min(std::max(count, 0), length())`, null and zero guarded |
| Owner of the graph | `plugins/Vibed/Vibed.cpp:125` | `graphModel(-1.0, 1.0, s_sampleLength, this)`; `s_sampleLength = 128` (`plugins/Vibed/Vibed.h:74`) — saved count equals expected count |

The finding's premise "release builds can disable the assertion" is real for the old code: this build is `CMAKE_BUILD_TYPE:STRING=RelWithDebInfo` (`build/CMakeCache.txt:62`), so the mutation below ran with `NDEBUG` and the assert did not fire. The product file no longer has that assert; the only `assert` left is unrelated (`plugins/Vibed/Vibed.cpp:80`, `harm < octave.size()`).

Every caller and sibling was checked. `saveSettings` still encodes 128 values per string (`plugins/Vibed/Vibed.cpp:165`). The one decode site is `plugins/Vibed/Vibed.cpp:202`; no `base64::decode` remains in `plugins/` (only the frozen reference tree and `src/core/base64.cpp` itself). `VibedWaveformHandoffTest` covers the `samplesChanged` → `publishWaveform` hand-off that a loaded graph now drives.

## Regression evidence: the test catches the bug

The existing `GraphWaveformLoadTest::vibedStrings` (`tests/src/plugins/GraphWaveformLoadTest.cpp:374-376`, subject at `:86`, contract in `checkPlugin` at `:274`, graph-kept assertion at `:318-319`, one-diagnostic assertion at `:333`) drives the shipping plugin through `saveState`/`restoreState` for graph0, graph4 and graph8 with eleven payloads each (empty, absent, invalid, truncated, one value, excessive, huge, misaligned, NaN, +inf, -inf), and requires the graph to be unchanged and one diagnostic per malformed payload.

To show that this test detects the reported defect, I restored the historical block above in `plugins/Vibed/Vibed.cpp` for the duration of one run (uncommitted, saved as `logs/mutation.patch`, reverted afterwards) and re-ran it. In the table, `…/logs` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-502.r1/logs`.

| Step | Command (from the worktree unless stated) | Exit |
| --- | --- | --- |
| Baseline build | `cmake --build build --target vibedstrings GraphWaveformLoadTest -j4 > …/logs/build-1-baseline.log 2>&1` | log ends `[100%] Built target GraphWaveformLoadTest` (exit not captured; the binary is the one later rebuilt and used) |
| Baseline test | `cd build/tests && ctest -R "^GraphWaveformLoadTest$" --output-on-failure > …/logs/test-1-baseline.log 2>&1` | EXIT=0, `1/1 … Passed` |
| Mutation saved | `git diff -- plugins/Vibed/Vibed.cpp > …/logs/mutation.patch` | EXIT=0, 20 lines |
| Mutation build | `( cmake --build build --target vibedstrings GraphWaveformLoadTest -j4; echo BUILD_EXIT=$? ) > …/logs/build-2-mutation.log 2>&1` | BUILD_EXIT=0 |
| RED run | `cd build/tests && ( ctest -R "^GraphWaveformLoadTest$" --output-on-failure; echo CTEST_EXIT=$? ) > …/logs/test-2-mutation-red.log 2>&1` | **CTEST_EXIT=8** |
| Revert | `git apply -R …/logs/mutation.patch` | GIT_APPLY_R_EXIT=0, `git status --short` empty |
| Restored build | `( cmake --build build --target vibedstrings GraphWaveformLoadTest -j4; echo BUILD_EXIT=$? ) > …/logs/build-3-restored.log 2>&1` | BUILD_EXIT=0 |
| GREEN run | `cd build/tests && ( ctest -R "^GraphWaveformLoadTest$\|^ControlGraphWaveformLoad$" --output-on-failure; echo CTEST_EXIT=$? ) > …/logs/test-3-green-family.log 2>&1` | **CTEST_EXIT=0**, 2/2 passed |
| Family build | `( cmake --build build --target WaveformDataTest VibedWaveformHandoffTest VibedSubBaseRateTest SlicerTWaveformTest ClipWaveformEditTest GraphWaveformEditorGuiTest -j4; echo BUILD_EXIT=$? ) > …/logs/build-4-family.log 2>&1` | BUILD_EXIT=0 |
| Family run | `cd build/tests && ( ctest -R "Vibed\|Waveform" --output-on-failure; echo CTEST_EXIT=$? ) > …/logs/test-5-vibed-waveform-family.log 2>&1` | **CTEST_EXIT=0**, 8/8 passed |

The RED run aborts in the mutated code exactly as the finding describes:

```
==4452==ERROR: AddressSanitizer: heap-buffer-overflow …
READ of size 512 at 0x7bbb84b54210 thread T0
SUMMARY: AddressSanitizer: heap-buffer-overflow … in lmms::graphModel::setSamples(float const*)
==4452==ABORTING
0% tests passed, 1 tests failed out of 1
```

512 bytes is 128 floats: `vibedStrings(empty)` reached `setSamples(nullptr)` because `graph0` was absent (last `PASS` before the abort is `freeBoyShape(-infinity)`; the test order puts `vibedStrings(empty)` next). With the tree's loader restored the same test passes, `ControlGraphWaveformLoad` passes (2/2) and the wider `Vibed|Waveform` family passes 8/8.

The leak half of the contract was run on its own so the result is visible rather than hidden behind `--output-on-failure`: `cd build/tests && ( ./GraphWaveformLoadTest repeatedLoadsLeaveNothingBehind 2>&1; echo DIRECT_EXIT=$? ) > …/logs/test-6-leakcheck-direct.log 2>&1` → `PASS … repeatedLoadsLeaveNothingBehind()`, `Totals: 3 passed, 0 failed, 0 skipped`, DIRECT_EXIT=0. Zero skipped means `GRAPH_TEST_ASAN` is defined here, so LeakSanitizer really ran the checks.

## Test matrix

| Path | Coverage | Result |
| --- | --- | --- |
| Normal | `vibedStrings` writes a valid 128-value waveform into each of graph0/4/8 and requires a bit-exact resave; `bundledPresetsRoundTripExactly` loads every bundled `.xpf`/`.mmp`/`.mmpz` graph (>=100 graphs) with no diagnostics and identical values | PASS |
| Failure | all eleven damage kinds per attribute keep the graph (or its default) and report exactly one diagnostic for malformed payloads, none for empty/absent | PASS |
| Exhaustion | `huge` (512x the table) and `excessive` refused by `maxEncodedLength`/`WrongLength` before any decode allocation; `repeatedLoadsLeaveNothingBehind` (50 valid loads, then 100 alternating damaged/valid loads per subject) runs under LeakSanitizer in this ASan build and finds no leak (test-6: 0 skipped) | PASS |
| Reconfiguration | `repeatedLoadsLeaveNothingBehind` alternates valid→truncated→valid 50 times per subject; `VibedWaveformHandoffTest` covers the model→audio hand-off after each `samplesChanged` | PASS |
| Audio thread | no change in this job; `loadSettings` is main-thread only (`include/WaveformData.h:31-35`), and the audio thread reads the published immutable waveform (`plugins/Vibed/Vibed.h:78-91`, `plugins/Vibed/Vibed.cpp:131-139`) | n/a (nothing added) |
| Platform | nothing added; the loader uses `QByteArray::fromBase64Encoding` (Qt 5.15+/6) already in tree, and the test is portable QTest | n/a (nothing added) |

## Gates

`( python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>; echo FEATURE_CHECK_EXIT=$? ) > …/logs/gates-2-feature-check-with-report.log 2>&1` (the same table came from the pre-report run in `gates-1-feature-check.log`; this one has this report as the only changed file)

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
FEATURE_CHECK_EXIT=0
```

## Self-check

- **? The regression test FAILS with the product change reverted and PASSES with it.** Not applicable as a patch of this job: this job changes no product code. The equivalent counterfactual is the mutation table above — restoring the reported pre-fix block in `plugins/Vibed/Vibed.cpp`, rebuilding (`BUILD_EXIT=0`) and running `ctest -R "^GraphWaveformLoadTest$"` gives `CTEST_EXIT=8` with `AddressSanitizer: heap-buffer-overflow … in lmms::graphModel::setSamples(float const*)`; reverting with `git apply -R` (`GIT_APPLY_R_EXIT=0`) and rebuilding gives `CTEST_EXIT=0` (2/2, then 8/8 family). That is a test that detects the defect, not one that passes either way.
- **? Deterministic.** `GraphWaveformLoadTest` drives the plugins only through `saveState`/`restoreState` with injected base64 payloads built by `pattern()`/`damaged()` (fixed seeds, no clock); the leak check is `__lsan_do_recoverable_leak_check()`, not timing. No sleeps, no wall-clock, no races.
- **? Cause complete.** Checked every caller and sibling: the single decode site is `plugins/Vibed/Vibed.cpp:202`; `saveSettings` still writes `s_sampleLength` floats (`:165`); the graph model's length is the same `s_sampleLength` (`:125`, `plugins/Vibed/Vibed.h:74`), so "exactly `length()` values" is exactly the saved format. No `base64::decode` feeding a graph remains under `plugins/`. The frozen reference copy `tests/reference/Vibed/Vibed.cpp` is comparison evidence for the migration harness and is out of scope by its own build comment.
- **? No collateral damage.** The validator accepts exactly the count the writer saved, so valid old projects load as before: `bundledPresetsRoundTripExactly` loads the bundled corpus (>=100 graphs) with zero diagnostics and bit-exact resaves; empty/absent attributes stay silent by contract (`include/WaveformData.h:31-34`), which is what pre-0.2 writers produce. No limit was added or moved by this job.
- **? ALREADY-FIXED evidence.** `plugins/Vibed/Vibed.cpp:201-202`, `src/core/WaveformData.cpp:50-87` and `:123-130`, `src/gui/widgets/Graph.cpp:556-564`; fixing commit `dfff5c0f1c` "feat(plugins): load saved waveform data through one validating loader (Q050-486)", proven an ancestor of HEAD by `git merge-base --is-ancestor dfff5c0f1c HEAD` → EXIT=0.
- **Worktree state.** `git status --short` was empty after the revert and before adding this report; the only change this job commits is this document. No registration lists change, no control command is added, no header or product file changes.

## Other findings

- The patrol's line 190 matches `tests/reference/Vibed/Vibed.cpp:190`, the frozen pre-Q050-486 copy. Findings that quote a line from `tests/reference/` will keep reappearing as long as that evidence tree keeps the old code; it cannot be fixed there (`tests/CMakeLists.txt:4632-4635`) because `PluginPortsMigrationTest` compares against it.
- This cluster repeats the shared cause already closed in `docs/qwen-fixes-2026-10/cluster-new-p9-180.md` (Q050-486); the report count (7) suggests the same text was filed from several patrol passes.
