ALREADY-FIXED

# Cluster new-p17-204 — saved base64 wave data passed to fixed-size graphs without a length check

## Verdict

ALREADY-FIXED on this branch. Both loaders the finding names no longer decode into a raw buffer and
hand it to the length-reading setter: they go through one validating loader that refuses a payload
whose float count is not exactly the graph's length, so a truncated project field can no longer cause
an out-of-bounds read. No product change was needed in this pass; this commit adds only this report
and its registration line, so the product tree is byte-identical to `HEAD` before it
(`git status --porcelain` printed 0 lines after the negative control was reverted).

## The code the finding points at

Finding: `plugins/Watsyn/Watsyn.cpp:556-563`, `plugins/WaveShaper/WaveShaperControls.cpp:78-81`,
"both loaders ignore the decoded byte count before casting the buffer to `float*` and calling
`setSamples`".

The shipping loaders are now:

- `plugins/Watsyn/Watsyn.cpp:586-590` — `a1_wave`, `a2_wave`, `b1_wave`, `b2_wave` all load through
  `waveform::loadGraph(...)`; no `base64::decode` buffer and no `(float*)` cast remains in the file.
- `plugins/WaveShaper/WaveShaperControls.cpp:91-92` — `waveShape` loads through
  `waveform::loadGraph(...)`; `base64` is used only to *encode* on save (`WaveShaperControls.cpp:110`).
- `src/core/WaveformData.cpp:123-130` — `loadGraph` takes `expected = graph.length()` (line 125),
  calls `decode(element.attribute(attribute), expected, expected)` (line 126), and only on
  `decoded.ok()` calls `graph.setSamples(decoded.samples.get(), decoded.count)` (line 127); otherwise
  it reports the refusal (line 128) and leaves the graph untouched.
- `src/core/WaveformData.cpp:47-89` — `decode` bounds the encoded text at `maxEncodedLength(maxCount)`
  **before allocating anything** (lines 50-55), refuses non-strict base64 (lines 57-62), a byte count
  that is not a whole number of floats (lines 61-66), a count outside `[minCount, maxCount]`
  (lines 67-72) and any NaN/infinity (lines 76-82). A truncated field is therefore
  `DecodeStatus::WrongLength` and never reaches a `setSamples` call.
- `src/gui/widgets/Graph.cpp:556-564` — `graphModel::setSamples(const float*, int)` copies
  `min(count, length())` values. The old one-argument setter (`Graph.cpp:547-552`, which reads
  `length()` floats with no source length) still exists but no decoded file data reaches it: the only
  remaining product-code callers are `WaveShaperControls::setDefaultShape`
  (`WaveShaperControls.cpp:126`, a local `std::array<float,200>` of exactly the length it copies) and
  Xpressive's in-memory graph copies (`plugins/Xpressive/Xpressive.cpp:729, 793`).

Fix commit: `dfff5c0f1c` "feat(plugins): load saved waveform data through one validating loader
(Q050-486)", an ancestor of `HEAD` (`git merge-base --is-ancestor dfff5c0f1c HEAD` → EXIT=0). It
touched `plugins/Watsyn/Watsyn.cpp` and `plugins/WaveShaper/WaveShaperControls.cpp` among the eight
graph-saving plug-ins. `docs/050-features/Q050-486.md:11-19` records the base lines this finding was
read from — `plugins/Watsyn/Watsyn.cpp:589`, `plugins/MultitapEcho/MultitapEchoControls.cpp:90`,
`plugins/WaveShaper/WaveShaperControls.cpp:78` — and the heap-buffer-overflow each one produced on the
base build, so the finding describes the pre-`dfff5c0f1c` tree.

### Why the finding's line numbers still show the buggy code

`tests/reference/Watsyn/Watsyn.cpp:554-566` and `tests/reference/WaveShaper/WaveShaperControls.cpp:75-81`
contain exactly the pattern the finding quotes (`base64::decode(..., &dst, &size)` then
`setSamples((float*)dst)`), and the finding's `Watsyn.cpp:556` / `WaveShaperControls.cpp:78` land on it.
Those files are the pre-migration snapshot: `tests/reference/ORIGIN.tsv` maps them to git blob ids from
`4ac5c3e38`, and `tests/CMakeLists.txt:5075-5083` says the reference sources are verbatim copies that
cannot be edited and are built only as the separate `partc_ref_*` reference modules for
`PluginPortsMigrationReference`. They are not the shipping loaders and are not what a project load runs.

## Regression coverage that already exists

| Test | What it proves |
|---|---|
| `tests/src/plugins/GraphWaveformLoadTest.cpp` (`watsynWaves`, `waveShaperShape`, plus the other six plug-ins) | driven only through `saveState`/`restoreState`; the `truncated` row feeds `length-1` values and requires the graph to keep its previous values, one diagnostic, and no out-of-range read (built with AddressSanitizer on Linux by `tests/CMakeLists.txt:4049-4057`) |
| `tests/src/plugins/GraphWaveformLoadTest.cpp` (`bundledPresetsRoundTripExactly`) | every graph in the bundled presets/projects loads with no diagnostic and saves back identically (asserts ≥100 graphs) |
| `tests/src/core/WaveformDataTest.cpp` | `decode` refuse/accept contract per status, the pre-allocation length bound, and `loadGraphKeepsTheGraphOnARefusal` |
| `tests/src/gui/GraphWaveformEditorGuiTest.cpp` | the Wave Shaper editor shows a loaded curve, keeps it on damaged saved data and saves a drawn edit |
| `tests/control-graph-waveform-load.py` (`ControlGraphWaveformLoad`) | the same loading behaviour through the control surface |

## Evidence (this session)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-204.r1/logs`. Builds ran in
`.../kads-new-p17-204/build`, `ctest` in `.../build/tests`.

| Step | Command | EXIT | Log / result |
|---|---|---|---|
| GREEN | `cmake --build . --target GraphWaveformLoadTest WaveformDataTest -j4` | 0 | `build-1.log` |
| GREEN | `ctest -R 'GraphWaveformLoadTest\|WaveformDataTest' --output-on-failure` | 0 | `test-1.log` — 2/2 passed (GraphWaveformLoadTest 7.45 s) |
| negative control applied | `git checkout`-reversible edit of `src/core/WaveformData.cpp` restoring the pre-Q050-486 contract: `decode(..., 1, INT_MAX)` + `graph.setSamples(decoded.samples.get())` | — | `reverse-control.patch` (3 lines, `loadGraph` only) |
| reverse build | `cmake --build . --target GraphWaveformLoadTest -j4` | 0 | `build-2-reverse.log` |
| **RED** | `ctest -R GraphWaveformLoadTest --output-on-failure` | **8** | `test-2-reverse.log` — `watsynWaves(truncated)` aborts: `AddressSanitizer: heap-buffer-overflow ... READ of size 880` in `lmms::graphModel::setSamples(float const*)` ← `lmms::waveform::loadGraph` ← `lmms::WatsynInstrument::loadSettings` `plugins/Watsyn/Watsyn.cpp:587` |
| restore | `git checkout -- src/core/WaveformData.cpp` | 0 | `git status --porcelain` → 0 lines |
| rebuild | `cmake --build . --target GraphWaveformLoadTest -j4` | 0 | `build-3-restored.log` |
| GREEN | `ctest -R 'GraphWaveformLoadTest\|WaveformDataTest' --output-on-failure` | 0 | `test-3-restored.log` — 2/2 passed |
| sibling GUI | `cmake --build . --target GraphWaveformEditorGuiTest -j4` | 0 | `build-4-gui.log` |
| sibling GUI + control | `ctest -R 'GraphWaveformEditorGuiTest\|ControlGraphWaveformLoad' --output-on-failure` | 0 | `test-4-gui-control.log` — 2/2 passed |
| gates (before the report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` — 0 changed files, 8 PASS, `RESULT: PASS` |
| gates (report + registration line) | same command | 0 | `gates-2.log` — 2 changed files, 8 PASS, `RESULT: PASS` |

The RED run reaches an assertion about the reported behaviour, not a build error: `setSamples` is
handed a 876-byte buffer (219 floats) for a 220-float graph and reads 880 bytes. This is the proof that
the committed regression test detects this defect and is not vacuous.

## Test matrix (prerequisites confirmed before the work)

| Path | Case | Where |
|---|---|---|
| normal | a valid 220-value wave in every attribute round-trips bit-exact | `GraphWaveformLoadTest::checkPlugin` (first half), `bundledPresetsRoundTripExactly` |
| failure | truncated, one value, excessive, empty, absent, not base64, misaligned, NaN, ±infinity | `GraphWaveformLoadTest` data rows; `WaveformDataTest::refusals` data rows |
| exhaustion | `Huge` (512× length) refused by the pre-allocation bound; repeated valid/damaged loads leak nothing (LeakSanitizer) | `WaveformDataTest::aHugePayloadIsRefusedWithBoundedMemory`, `theEncodedBoundIsExact`, `GraphWaveformLoadTest::repeatedLoadsLeaveNothingBehind` |
| reconfiguration | loaded curve kept on damaged data, then edited and saved (Wave Shaper editor); Watsyn selected-graph switch | `GraphWaveformEditorGuiTest`, `tests/src/plugins/WatsynSelectedGraphTest.cpp` |
| audio thread | nothing here is on the audio path: the loader runs in `loadSettings` on the main thread only (`include/WaveformData.h:34-35`); this unit changes no product code | — |
| platform | the guard is plain Qt 5.15+/C++20 (`QByteArray::fromBase64Encoding` with `AbortOnBase64DecodingErrors`); MSVC has no LeakSanitizer, which the test guards with `GRAPH_TEST_ASAN`. Not re-built on MSVC/Qt 5 in this session | `tests/CMakeLists.txt:4049-4057`, test header |

## Self-check

1. **Regression test fails with the product change reverted and passes with it (exit codes).** There is
   no product change of mine; I reversed the *existing* guard instead. Guard reversed (`loadGraph`
   accepting any float count and using the length-reading setter, `reverse-control.patch`): rebuild
   EXIT=0 (`build-2-reverse.log`), `ctest -R GraphWaveformLoadTest` **EXIT=8**
   (`test-2-reverse.log`, ASan heap-buffer-overflow READ of 880 bytes in
   `graphModel::setSamples` ← `waveform::loadGraph` ← `WatsynInstrument::loadSettings`
   `Watsyn.cpp:587`). Guard restored: rebuild EXIT=0 (`build-3-restored.log`),
   `ctest -R 'GraphWaveformLoadTest|WaveformDataTest'` **EXIT=0** (`test-3-restored.log`).
2. **Determinism.** No timing, sleeps or threads: the test drives the plug-ins through
   `saveState`/`restoreState` only, with payloads built in-process (`encode`, `damaged`, `pattern`).
   The only non-determinism guard is ASan/LSan, which is a memory oracle, not a clock.
3. **At the cause and complete.** The cause is the caller-side contract "decode, cast, call the
   length-reading setter". It is fixed for all eight graph-saving plug-ins in one place
   (`waveform::loadGraph`, cited above), and `decode` validates before allocating. I re-checked every
   product caller of both `setSamples` overloads (a content search for `setSamples(` under `plugins/`
   plus a read of `Xpressive`): the remaining one-argument callers take in-memory graphs or the 200-element local
   array in `setDefaultShape`, never file bytes. Xpressive's loader calls the same `waveform::loadGraph`
   for `W1sample`/`W2sample`/`W3sample` (`plugins/Xpressive/Xpressive.cpp:265-267`). Siblings: MultitapEcho, FreeBoy, Vibed, BitInvader, Xpressive and
   DynamicsProcessor are all migrated (`dfff5c0f1c`) and covered by the same test.
4. **No collateral damage.** Valid data loads bit-for-bit: `bundledPresetsRoundTripExactly` asserts
   identical float values for ≥100 bundled graphs and no diagnostic; `GraphWaveformLoadTest`'s first
   half asserts a valid wave round-trips exactly for every attribute. The check is per-attribute and
   per-graph-length, so a caller that legitimately saves a different count (BitInvader's older
   8-128 `sampleLength` files) keeps working (`bitInvaderOlderWriterLengths`).
5. **ALREADY-FIXED proof.** The code: `plugins/Watsyn/Watsyn.cpp:586-590`,
   `plugins/WaveShaper/WaveShaperControls.cpp:91-92`, `src/core/WaveformData.cpp:123-130`,
   `src/core/WaveformData.cpp:47-89`, `src/gui/widgets/Graph.cpp:556-564`; the fix commit
   `dfff5c0f1c` is an ancestor of `HEAD`; the pre-fix text the finding quotes lives only in
   `tests/reference/Watsyn/Watsyn.cpp:554-566` and `tests/reference/WaveShaper/WaveShaperControls.cpp:75-81`,
   which are non-shipped reference snapshots.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-204`
→ EXIT=0, `logs/submit-check-1.log`:

```
PASS  commits on the branch
PASS  working tree clean
PASS  report docs/qwen-fixes-2026-10/cluster-new-p17-204.md
PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
PASS  gates (feature_check.py)
RESULT: PASS - submit
```

Its five ASK items are answered in the `## Self-check` section above (items 1-5, in order).

## Other findings

- `tests/reference/Watsyn/Watsyn.cpp:554-566` and `tests/reference/WaveShaper/WaveShaperControls.cpp:75-81`
  still contain the raw `base64::decode` → `setSamples((float*)dst)` pattern, deliberately (they are the
  verbatim pre-migration comparison sources). A patrol that reads `tests/reference/` will keep filing
  this bug; a narrowly scoped follow-up would be to exclude `tests/reference/` from the patrol's
  code search, or to add a header line to `tests/reference/ORIGIN.tsv`-covered files saying they are
  frozen. Not changed here.
- `graphModel::setSamples(const float*)` (`src/gui/widgets/Graph.cpp:547-552`) is still a trap: it
  reads `length()` floats from any pointer. Its remaining callers are safe today; a one-line static
  check (new callers must use the two-argument overload outside `setDefaultShape`) would be the narrow
  prevention. Not added here — it is outside this unit's scope.
