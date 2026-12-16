FIXED

# Cluster new-p10-279: Partial ONNX output names can map two stems to one output

**Verdict: FIXED (REAL).** Each stem's output was resolved independently — by name if
present, otherwise by its contract index (`Stem::Other` = 2, `include/StemSeparation/StemTypes.h:40-44`) — so a model whose only named output is `drums` at index 2 mapped both `drums` (by name) and `other` (by fallback) to output 2, writing the same model block into two stems. The names are now resolved together and a duplicate mapping is refused with an error in both backends that implement the model contract; the stacked single-output layout is unchanged (every stem deliberately reads output 0 at a stride).

## Evidence

- Before the fix: `src/core/OnnxRuntimeStemSeparator.cpp:55` `outputIndexFor(names, wanted, fallback)` returned `fallback` per stem with no cross-stem check, called at the old `:93-94` for each stem. The Python sibling had the identical logic in `tools/stem_split_cli.py` `resolve_output_indices` (old `:203-207`: `names.index(stem)` if present else `position`).
- Reproduction probe before any fix (`probe-output-names.log`, EXIT=0): the new fixture `tests/data/stub-4stem-partial-names.onnx` has outputs `['out0', 'out1', 'drums', 'out3']` and the unfixed Python resolver returned `[2, 1, 2, 3]` — output 2 twice (drums, other).
- Fix, C++: `src/core/OnnxRuntimeStemSeparator.cpp:55` `namedOutputIndex` returns the named index or -1; `:69` `findDuplicateStemOutput` reports the first pair of stems sharing an output; `:105` `resolveStemOutputs` resolves every stem (`:124-128`, named index else contract position), then refuses a duplicate at `:131-139` with "Model outputs map two stems (%1 and %2) to the same output %3; name the stem outputs so each stem maps to a different output". The stacked layout returns earlier at `:115-123` with all-zero stem outputs and the existing stride, so it is not mistaken for a duplicate. Only caller: `initializeSession` at `:216`.
- Fix, Python sibling: `tools/stem_split_cli.py:198` `resolve_output_indices` now raises the same worded `ValueError` at `:215-221` when two stems resolve to one index; its only caller is `separate()` at `:245`, and `main()` surfaces it as an inference failure (exit 2), which `ExternalProcessStemSeparator::separate` returns as `Status::Failed` with that error text. After the fix the probe (`probe-output-names-fixed.log`, EXIT=0) shows the colliding fixture raising "model outputs map two stems (drums and other) to the same output 2; ..." while the partial-ok, linear and stacked fixtures still resolve to `[0, 1, 2, 3]`.
- Why reject rather than reassign the unnamed stem to a leftover output: with only `drums` named at index 2 the intended outputs of the unnamed stems are unknowable (output 0 may be auxiliary, or the drums-position output renamed), so guessing would silently produce wrong stems, just distinct ones. Refusing names the ambiguity. Models that worked correctly before are unaffected: all-named (any order), all-unnamed (fallbacks 0,1,2,3 are distinct), non-colliding partial names, more than four outputs whose named index hits no fallback, and the stacked layout.
- Fixtures: `tools/make_stub_model.py:198` `build_partial_names_model(drums_at=...)` with `--partial-names` (drums at 2, colliding) and `--partial-names-ok` (drums at 0, its contract position), generating `tests/data/stub-4stem-partial-names.onnx` (450 B, sha256 `b65c62c10d2945f0c0f525b8efdaf963eaa04b20cfeccd19ea051d31e230277d`) and `tests/data/stub-4stem-partial-names-ok.onnx` (450 B, sha256 `3be06a1f9fe1a590f6aaf12d26b14c3287df587396771e73b0a151182d3b7798`). Regenerating all six fixtures (linear, stacked, transposed, int64, both partial) reproduces the committed files byte-for-byte (`cmp` EXIT=0 each).
- Tests: `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp:84` helper `expectAmbiguousOutputNamesRefused`; `:288` `testPartialOutputNamesMappingTwoStemsToOneOutputAreRefused`; `:295` `testPartialOutputNamesWithoutCollisionSeparate` (the ok fixture reconstructs the mix, proving partial names are not blanket-rejected); `tests/src/core/StemSplitPipelineTest.cpp:355` `testPartialOutputNamesThroughCliAreRefused` (same fixture through the external-process/Python backend). Deterministic: committed fixtures, fixed sine mix, no sleeps, clocks or hooks.
- Realtime/undo/commands: `resolveStemOutputs` runs once at session load inside the offline `separate()` worker path (`initializeSession`, `:216`), never per audio period; the only new work is a fixed four-element scan and, on refusal, the same kind of `QString` error the existing output-count refusal already builds. No control commands added, no saved-project or undo surface touched.
- Registration: `src/core/OnnxRuntimeStemSeparator.cpp` is already in `tests/fork-sources.txt`; `tools/stem_split_cli.py` is already in `tests/upstream-modifications.txt` and `tests/tools-sources.txt`; `tools/make_stub_model.py` is already in `tests/tools-sources.txt`. New `.onnx` test fixtures follow the existing stub fixtures and are not listed in either source list. No header changed. Round 2: `.gitattributes` gained an explicit `*.onnx binary` line (see Round 2 below) and is declared with a reason in `tests/upstream-modifications.txt`.

## Evidence table

All build/test logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-279.r1/logs/`. `ctest` commands were run from `build/tests`.

| Check | Command | EXIT / result |
| --- | --- | --- |
| Generate fixtures | `python3 tools/make_stub_model.py --partial-names tests/data/stub-4stem-partial-names.onnx` (`gen-partial-1.log`) and `--partial-names-ok ...` (`gen-partial-ok-1.log`) | EXIT=0 both |
| Pre-fix probe | python probe over the three fixtures (`probe-output-names.log`) | EXIT=0; partial fixture resolved `[2, 1, 2, 3]` |
| RED build | `cmake --build build --target OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-1-red.log 2>&1` | EXIT=0 |
| RED onnx | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure > test-1-red-onnx.log 2>&1` | EXIT=8; new test Actual `0` (Success), Expected `2` (Failed), Totals: 17 passed, 1 failed; the without-collision test already passed |
| RED pipeline | `ctest -R '^StemSplitPipelineTest$' --output-on-failure > test-2-red-pipeline.log 2>&1` | EXIT=8; new CLI test Actual `0`, Expected `2`, Totals: 17 passed, 1 failed |
| GREEN build | `cmake --build build --target OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-2-green.log 2>&1` | EXIT=0 |
| GREEN onnx / pipeline | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure > test-3-green-onnx.log 2>&1`; `ctest -R '^StemSplitPipelineTest$' --output-on-failure > test-4-green-pipeline.log 2>&1` | EXIT=0 both, 1/1 passed each |
| Proof: save product diff | `git diff -- src/core/OnnxRuntimeStemSeparator.cpp tools/stem_split_cli.py > .../logs/fix.patch` | EXIT=0 |
| Proof: revert fix | `git apply -R .../logs/fix.patch` | EXIT=0 |
| Proof: unfixed build | `cmake --build build --target OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-3-proof-unfixed.log 2>&1` | EXIT=0 |
| Proof: unfixed tests | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure > test-5-proof-unfixed-onnx.log 2>&1`; `ctest -R '^StemSplitPipelineTest$' --output-on-failure > test-6-proof-unfixed-pipeline.log 2>&1` | EXIT=8 both; only the new refused-tests fail (Actual `0`, Expected `2`; Totals: 17 passed, 1 failed each) |
| Proof: restore fix | `git apply .../logs/fix.patch` | EXIT=0 |
| Proof: fixed build | `cmake --build build --target zene OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-4-proof-fixed.log 2>&1` | EXIT=0 |
| Proof: fixed tests | `ctest -R '^OnnxRuntimeStemSeparatorTest$' -V > test-7-proof-fixed-onnx.log 2>&1`; `ctest -R '^StemSplitPipelineTest$' -V > test-8-proof-fixed-pipeline.log 2>&1` | EXIT=0 both; Totals: 18 passed, 0 failed each |
| Stem family build | `cmake --build build --target StemExportTest ControlStemExportTest StemJobManagerTest StemJobLoaderTest StemModelStoreTest StemQualityTest StemSplitMenuTest StemSplitBackgroundTest ControlStemWavTest StemPythonDiscoveryTest StemPythonDiscoveryServiceTest -j4 > build-5-family.log 2>&1` | EXIT=0 |
| Stem family | `ctest -R Stem --output-on-failure > test-9-family-stem.log 2>&1` | EXIT=0; 17/17 passed |
| Post-fix probe + fixture regeneration | python probe (`probe-output-names-fixed.log`), regenerate both partial fixtures to scratch and `cmp` | probe EXIT=0 (colliding fixture raises, others resolve `[0, 1, 2, 3]`); `cmp` EXIT=0 both |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-279 > gate-1-feature-check.log 2>&1` | EXIT=0; RESULT: PASS (all 8 rows PASS, complexity/file-length: no new item in these files) |

## Round 2 re-verification

Round 1 was sent back by the external check (`kads_submit_extra.py`, rc 1): its `weakening()` step runs `git diff -U0` as UTF-8 text for every changed `tests/` file and crashed with `UnicodeDecodeError: 'utf-8' codec can't decode byte 0xa3` on the new `.onnx` fixtures — they contain no NUL byte, so git classified them as text and emitted raw bytes into the diff (reproduced locally with the same diff command before the fix: decode FAILED at byte 0xa3). Fix: `.gitattributes` now has an explicit `*.onnx binary` line after the `* text=auto` line (the pre-existing brace-expansion line above it does not match — `git check-attr` showed even `.png` files as `text: auto` — so the explicit line is what takes effect; after it, `git check-attr` reports `binary: set, text: unset` for the fixtures and the same diff prints `Binary files /dev/null and b/tests/data/stub-4stem-partial-names.onnx differ`). `.gitattributes` is declared in `tests/upstream-modifications.txt`; the first gate run after that change failed only `no-upstream-regression` with `VIOLATION: undeclared change to upstream-inherited code` for `.gitattributes` (`gate-2-upstream.log`, EXIT=1), and passes after the declaration.

Re-run in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-279.r2/logs/` (product code unchanged since round 1):

| Check | Command | EXIT / result |
| --- | --- | --- |
| GREEN build | `cmake --build build --target OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-1-green.log 2>&1` | EXIT=0 |
| GREEN tests | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure > test-1-green-onnx.log 2>&1` and `ctest -R '^StemSplitPipelineTest$' --output-on-failure > test-2-green-pipeline.log 2>&1` (from `build/tests`) | EXIT=0 both, 1/1 passed each |
| Proof patch | `git diff 8e48d6bd35..4785e4ceaf -- src/core/OnnxRuntimeStemSeparator.cpp tools/stem_split_cli.py > fix.patch` | EXIT=0 |
| Proof revert | `git apply -R fix.patch` | EXIT=0 |
| Proof unfixed build | `cmake --build build --target OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-2-proof-unfixed.log 2>&1` | EXIT=0 |
| Proof unfixed tests | `ctest -R '^OnnxRuntimeStemSeparatorTest$' --output-on-failure > test-3-proof-unfixed-onnx.log 2>&1`; `ctest -R '^StemSplitPipelineTest$' --output-on-failure > test-4-proof-unfixed-pipeline.log 2>&1` | EXIT=8 both; Totals: 17 passed, 1 failed each (only the new refused-tests) |
| Proof restore | `git apply fix.patch` | EXIT=0 (working tree back to HEAD, clean) |
| Proof fixed build | `cmake --build build --target zene OnnxRuntimeStemSeparatorTest StemSplitPipelineTest -j4 > build-3-proof-fixed.log 2>&1` | EXIT=0 |
| Proof fixed tests | `ctest -R '^OnnxRuntimeStemSeparatorTest$' -V > test-5-proof-fixed-onnx.log 2>&1`; `ctest -R '^StemSplitPipelineTest$' -V > test-6-proof-fixed-pipeline.log 2>&1` | EXIT=0 both; Totals: 18 passed, 0 failed each |
| External extra check | `python3 .../kads_submit_extra.py --worktree <worktree> > extra-2.log 2>&1` | EXIT=0; "weakening, registration and ratchet checks pass against base 8e48d6bd35" |
| Gates | `python3 .../feature_check.py <worktree> > gate-3-feature-check.log 2>&1` | EXIT=0; RESULT: PASS (all 8 rows) |

## Commits

Files committed with this fix:

- `src/core/OnnxRuntimeStemSeparator.cpp`
- `tools/stem_split_cli.py`
- `tools/make_stub_model.py`
- `tests/src/core/OnnxRuntimeStemSeparatorTest.cpp`
- `tests/src/core/StemSplitPipelineTest.cpp`
- `tests/data/stub-4stem-partial-names.onnx`
- `tests/data/stub-4stem-partial-names-ok.onnx`
- `.gitattributes` and `tests/upstream-modifications.txt` (round 2: fixtures classified binary; see Round 2 above)
- `docs/qwen-fixes-2026-10/cluster-new-p10-279.md` (this report)

## Self-check

- **Regression fails without the fix, passes with it:** with both product files reverted (`git apply -R fix.patch`, EXIT=0), `test-5-proof-unfixed-onnx.log` and `test-6-proof-unfixed-pipeline.log` exit 8 and the only failures are the two new refused-tests (Actual `0`, Expected `2`). With the fix restored (`git apply fix.patch`, EXIT=0) the same binaries exit 0 with Totals: 18 passed, 0 failed (`test-7-proof-fixed-onnx.log`, `test-8-proof-fixed-pipeline.log`). The pre-fix RED run (`test-1-red-onnx.log`, `test-2-red-pipeline.log`, EXIT=8) showed the same two failures before the fix existed.
- **Deterministic:** the new tests load committed stub fixtures and run `separate()` synchronously on the fixed injected input `makeSineMix(1)` at segment 16384 (pure arithmetic on sample indexes); no wall-clock, sleep, thread race or test hook is involved, and no skip was added to any test.
- **Callers and siblings:** C++ `resolveStemOutputs` has one caller (`initializeSession`, `src/core/OnnxRuntimeStemSeparator.cpp:216`); the Python `resolve_output_indices` has one caller (`separate()`, `tools/stem_split_cli.py:245`). These are the only two implementations of stem-output resolution in the tree (the external-process backend consumes the CLI's per-stem files by stem name, `src/core/ExternalProcessStemSeparator.cpp:124-125`, and does no output resolution itself). Both backends now refuse a duplicate mapping with the same wording, and each has a committed regression test (`OnnxRuntimeStemSeparatorTest`, `StemSplitPipelineTest`).
- **No collateral damage:** the without-collision partial-name fixture separates and reconstructs the mix (`testPartialOutputNamesWithoutCollisionSeparate`, passed already in RED and in GREEN); the all-named linear stub, the stacked stub, and the rest of the stem family pass (`test-9-family-stem.log`, EXIT=0, 17/17, including `StemSplitPipelineTest::testStackedOutputModelSplitsLikeTheFourOutputOne`). The refusal is not a size limit: fallback indexes are only 0..3 (`src/core/OnnxRuntimeStemSeparator.cpp:124-128`), so a model with more than four outputs whose named output sits at index 4 or beyond collides with nothing and is accepted exactly as before, as is every other non-duplicating mapping. Saved projects and model files are untouched (the separator only reads the model and returns in-memory buffers), so old projects load as before.
- **Gates:** `gate-1-feature-check.log` — `feature_check.py` EXIT=0, RESULT: PASS, all eight rows PASS, including complexity and file-length (no new item in the changed files; the new helpers split the duplicate scan so `resolveStemOutputs` stays within the limit). `git diff --check` EXIT=0. Round 2, in the r2 log folder: `kads_submit_extra.py` EXIT=0 (`extra-2.log`: weakening, registration and ratchet checks pass; this is the check that crashed in round 1 on the text-classified `.onnx` fixtures, now fixed via `.gitattributes`), `feature_check.py` EXIT=0 with all rows PASS including `no-upstream-regression` (`gate-3-feature-check.log`, after declaring `.gitattributes` in `tests/upstream-modifications.txt` — the first attempt failed only that row, `gate-2-upstream.log` EXIT=1). The r2 reverse-patch proof repeats the fails-without/passes-with result: `test-3-proof-unfixed-onnx.log`/`test-4-proof-unfixed-pipeline.log` EXIT=8, `test-5-proof-fixed-onnx.log`/`test-6-proof-fixed-pipeline.log` EXIT=0.
- **Verdict item:** not applicable (verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE).

## Other findings

None. No broader static rule is proposed: the defective pattern (per-stem name-or-position resolution) existed in exactly the two backends fixed here, and both now have regression tests.
