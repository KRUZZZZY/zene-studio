FIXED

new-p22-11: `readCrossovers` accepted a NaN crossover frequency, because `hz < MinCrossoverHz || hz > MaxCrossoverHz` is false for NaN. The handler now refuses any non-finite frequency before the range test, and the other way into the same storage - a project's `crossovers` attribute, which Qt reads as a NaN float for the text `nan` - no longer loads one. Two regression tests in `tests/src/core/DeviceToolsTest.cpp` fail with the product change reverted (EXIT 2) and pass with it (EXIT 0).

## Verdict: REAL

**The bug is where the finding says** (`src/core/ControlCommandsDeviceTools.cpp:118-131`, the loop of `readCrossovers` at line 109):

- Line 120 read `const double hz = value.toDouble(-1.0);` and line 121 was `if (!value.isDouble() || hz < RackSplit::MinCrossoverHz || hz > RackSplit::MaxCrossoverHz)`. For a NaN both comparisons are false, so the only remaining guard was `isDouble()`, which a NaN `QJsonValue` passes.
- Line 128 then stored it (`split->crossovers[...] = static_cast<float>(hz)`) and line 130 sorted the array, so the NaN reached `RackSplit::crossovers` and from there `RackSplitFilter::configureBands` -> `designBiquad` (an IIR biquad whose coefficients and then output become NaN).

**The arguments really can carry a NaN at this point:**

- `rack.split` declares `crossovers` as `arrayProperty()` - a bare `{"type":"array"}` with no `items` (`src/core/ControlCommandsDeviceTools.cpp:420-421`, `src/core/ControlVocabulary.cpp:98-101`), so the schema never inspects the elements.
- Even an element schema of `{"type":"number"}` would not stop it: `ControlSchema.cpp:46-62` accepts any `QJsonValue` with `isDouble()`, and `checkRange` (`ControlSchema.cpp:84-104`) compares `<`/`>`, both false for NaN. This is the same reading the codebase already documents for another command: `consoleApply` guards `drive` with `!std::isfinite(drive)` and the comment "NaN compares false against every bound, so the range test alone lets it through" (`src/core/ControlCommandsDeviceTools.cpp:317-318`).
- An in-process caller is enough: `ControlRegistry::invoke` is the public path used by the tests and the GUI, and `QJsonValue(double)` stores a NaN happily. (A JSON *text* line cannot spell NaN, so the socket is not the only entrance that matters here; the handler is the gate for every in-process caller, which is exactly where `consoleApply` puts its check.)

**The other way into the same field is the project file** (`src/core/RackSplit.cpp:81-96`): `load` read each `crossovers` attribute value with `QString::toFloat`, and Qt parses the text `nan` as a NaN float. Verified in this session with a standalone probe built against this box's Qt 6.12 (`pkg-config Qt6Core`): `"nan"` -> `ok=1, value=nan`, `"inf"` -> `ok=1, value=inf`, `"abc"` -> `ok=0`. `std::clamp(NaN, 20, 20000)` returns the NaN unchanged, so a project saved by the buggy build (which writes NaN as `nan`, `RackSplit.cpp:77`) re-loaded the NaN and poisoned the filters on every open.

**Harm, if it were left:** the rack's band filters are built from the stored frequency (`RackSplit.cpp:108-124`), so a NaN crossover makes every band's biquad NaN and the channel's output silent/NaN for as long as that split is active.

## Change

Product code:

- `src/core/ControlCommandsDeviceTools.cpp:121-122` - one condition added before the range test: `!std::isfinite(hz)`, with the same one-line reason `consoleApply` carries. Nothing else in the handler changed; a refused call returns `ControlErrorKind::InvalidArgs` before `rack.setSplit`, so the split it had stays and no undo step is taken.
- `src/core/RackSplit.cpp:90-92` - `load` skips a NaN frequency (`std::isnan(hz)`) exactly as it already skips text it cannot read. `std::isnan`, not `!std::isfinite`, on purpose: a finite out-of-range frequency and `inf` keep the clamp they had (`std::clamp` already maps `inf` to `MaxCrossoverHz`), so existing saved data loads exactly as before and only the value that had no clamp is dropped.

Tests, both in `tests/src/core/DeviceToolsTest.cpp`:

- `aNonFiniteCrossoverIsRefused()` (line 336) - a fresh channel with two chains and a `none` split. `rack.split` with `crossovers: [NaN]`, `[+inf]` and `[-inf]` must each return `InvalidArgs`, leave `mode`/`crossoverCount` untouched and add no undo step; a mixed `[1000, NaN]` must be refused whole (the 1000 is not stored either); `[1000, 15000]` must then apply as exactly one undo step, be stored sorted, and the undo must restore the split. `ErrorKind` was 0 (success) before the fix, at line 353.
- `aNonFiniteStoredCrossoverIsDroppedOnLoad()` (line 378) - a `<rack split="bands" crossovers="nan,1000,40000">` element loads to two crossovers, 1000 Hz and `MaxCrossoverHz`: the NaN is dropped where it is read, the finite out-of-range value keeps its clamp. `crossoverCount` was 3 before the fix (line 387).

Test matrix the cases cover: normal path (in-range frequencies, one undo step, sorted storage), failure path (NaN/+-inf/NaN-inside-an-array, `InvalidArgs`, state and undo depth unchanged), reconfiguration (a good call right after a refused one), persistence (project attribute load; saved data unchanged for every finite value and for `inf`), exhaustion (the 5-frequency bound is unchanged and already covered by `anOverlongCrossoverCountIsClampedAndSavedSafely`), audio thread (nothing on it changed - both edits run on the control thread only, allocate nothing and take no lock), platform (only `<cmath>` functions from C++11; no Qt-6-only API, no platform API).

Registration: no new files. `src/core/ControlCommandsDeviceTools.cpp` (fork-sources.txt:1793), `src/core/RackSplit.cpp` (fork-sources.txt:2229) and `tests/src/core/DeviceToolsTest.cpp` (fork-sources.txt:2874) are fork files already listed, so `tests/upstream-modifications.txt` is untouched; the fork-sources gate passes.

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-11.r1/logs`. Every command below was run in this session; the EXIT value is the one printed by the command itself.

| Step | Command | EXIT |
| --- | --- | --- |
| Build, RED (test only, product code unpatched) | `cmake --build build --target zene DeviceToolsTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED run | from `build/tests`: `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad -v2 > logs/test-1-red.log 2>&1` | **2** |
| Build, GREEN | `cmake --build build --target zene DeviceToolsTest DeviceToolsChainTest -j4 > logs/build-2.log 2>&1` | 0 |
| GREEN run | `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad -v2 > logs/test-2-green.log 2>&1` | **0** |
| Family (`DeviceTools\|Rack`, whole textbook) | `ctest -R 'DeviceTools\|Rack' --output-on-failure > logs/test-3-family.log 2>&1` | 8 (see note) |
| Family, the two binaries this tree builds | `ctest -R DeviceTools --output-on-failure > logs/test-4-family-deviceTools.log 2>&1` | **0** (2/2) |

`test-1-red.log`: `FAIL! : aNonFiniteCrossoverIsRefused() ... Actual (run("rack.split", refused).errorKind): 0, Expected (ControlErrorKind::InvalidArgs): 3` and `FAIL! : aNonFiniteStoredCrossoverIsDroppedOnLoad() Actual (loaded.crossoverCount): 3, Expected: 2`; `Totals: 2 passed, 2 failed`. `test-2-green.log`: both `PASS`, `Totals: 4 passed, 0 failed, 0 skipped`.

### Step 4b - the test catches the bug, with the final test file

The final round was run after the test definitions were moved into `DeviceToolsTest.cpp` (see "Gate finding" below), so these exit codes belong to the test file that is committed:

| Step | Command | EXIT |
| --- | --- | --- |
| GREEN, final test file | `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad -v2 > logs/test-8-green-final.log 2>&1` | **0** |
| Patch of the product files only | `git diff -- src/core/ControlCommandsDeviceTools.cpp src/core/RackSplit.cpp > logs/fix.patch` | 0 |
| Reverse it | `git apply -R logs/fix.patch` | 0 |
| Rebuild | `cmake --build build --target DeviceToolsTest -j4 > logs/build-6-revert-final.log 2>&1` | 0 |
| RED again (product change reverted) | `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad -v2 > logs/test-9-red-final.log 2>&1` | **2** |
| Restore the fix | `git apply logs/fix.patch` | 0 |
| Rebuild (`ControlCommandsDeviceTools.cpp` and `RackSplit.cpp` are listed as compiled in `logs/build-7-restore-final.log`) | `cmake --build build --target zene DeviceToolsTest DeviceToolsChainTest -j4 > logs/build-7-restore-final.log 2>&1` | 0 |
| GREEN again | `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad -v2 > logs/test-10-green-restored-final.log 2>&1` | **0** |
| Family ctest | `ctest -R DeviceTools --output-on-failure > logs/test-11-family-final.log 2>&1` | **0** (2/2) |
| Whole test binary | `./DeviceToolsTest > logs/test-12-full-binary.log 2>&1` | **0** (`24 passed, 0 failed, 0 skipped`) |

`test-9-red-final.log`: `Actual (run("rack.split", refused).errorKind): 0 / Expected (ControlErrorKind::InvalidArgs): 3` and `Actual (loaded.crossoverCount): 3 / Expected (2)`; `Totals: 2 passed, 2 failed`.

An earlier round of the same proof (`logs/build-3-revert.log`, `logs/test-5-red-after-revert.log` EXIT 2, `logs/build-4-restore.log`, `logs/test-6-green-restored.log` EXIT 0, `logs/test-7-family-restored.log` EXIT 0) was run before that move and showed the same result.

**Note on `test-3-family.log` (EXIT 8):** this build tree has only two test binaries (`build/tests/DeviceToolsTest`, `build/tests/DeviceToolsChainTest`); of the 15 tests matching `DeviceTools|Rack`, 11 are reported `***Not Run` because their executables are not built here, and the two that passed are those two binaries. The two script tests that did run, `ControlDrumRackPads` and `ControlDrumRackChains`, fail with `FAIL: build lists no loadable audiofileprocessor module` - a missing plug-in binary in this tree, on a path this change does not touch. Both `DeviceTools*` binaries passed in that same run. The clean family run for the files I changed is `test-4`/`test-11`: `100% tests passed out of 2`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped exit code saved in `logs/gates-2.exit`):

```
feature-check kads-new-p22-11 (base 3f0657056, 3 changed files; logs in .../build/feature-check)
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

EXIT 0 (`logs/gates-2.log`, `logs/gates-2.exit`).

### Gate finding, fixed rather than waived

The first gate run (`logs/gates-1.log`, EXIT 1) failed `file-length`: `NEW: new file over 500 lines: tests/src/core/DeviceToolsTestParts1.h (504)` - my two test definitions had pushed that fixture header over the 500-line ratchet. Instead of touching the ratchet, I moved the two definitions from `DeviceToolsTestParts1.h` back into `tests/src/core/DeviceToolsTest.cpp` (the pattern `DeviceToolsChainTest.cpp` already uses: definitions in the test's own `.cpp`), which puts `DeviceToolsTestParts1.h` back at 515 physical lines / under the ratchet and leaves `DeviceToolsTest.cpp` at 393 lines. `logs/build-5-moved.log` EXIT 0, then the final green/red/green proof above. That is the only reason the file `DeviceToolsTestParts1.h` is not in this commit.

## Self-check

**1. Each new test FAILS with the product change reverted, then PASSES restored (exit codes).** `git apply -R logs/fix.patch` (EXIT 0) + rebuild (`logs/build-6-revert-final.log`, EXIT 0) + `./DeviceToolsTest aNonFiniteCrossoverIsRefused aNonFiniteStoredCrossoverIsDroppedOnLoad` -> **EXIT 2**, with `errorKind` 0 vs 3 at `DeviceToolsTest.cpp:353` and `crossoverCount` 3 vs 2 at `DeviceToolsTest.cpp:387` (`logs/test-9-red-final.log`). Restored with `git apply logs/fix.patch` (EXIT 0), rebuilt, same command -> **EXIT 0**, `Totals: 4 passed, 0 failed` (`logs/test-10-green-restored-final.log`). Both cases are in the red run, so neither passes without the fix.

**2. The tests are deterministic: no wall-clock timing, sleeps or races.** They drive `ControlRegistry::invoke` synchronously and inject the values themselves (`std::numeric_limits<double>::quiet_NaN()`, `+-infinity`, and the literal project attribute text `nan,1000,40000`); the audio device is stopped by the fixture (`DeviceToolsTestParts1.h:32`) and no audio thread is involved. The only ordering they depend on is the undo stack they read immediately after each call (`journal->undoDepth()`), on one thread. They use a freshly created channel (`Engine::mixer()->createChannel()`) so the starting split is `none` whatever the earlier cases left behind, and they undo the one step they take.

**3. The fix is at the cause and complete: every caller and sibling was checked.**

- Callers of `readCrossovers`: one, `rackSplit` (`src/core/ControlCommandsDeviceTools.cpp:158`). It already returns the error and never reaches `rack.setSplit`, so the refusal is a plain `InvalidArgs` with the previous split intact - the test asserts exactly that, including the unchanged undo depth.
- The other path into `RackSplit::crossovers`: `RackSplit::load` (`src/core/RackSplit.cpp:81`), fixed in the same commit and covered by the second test. `Rack::setSplit` (`src/core/Rack.cpp:246`) does not clamp values (only the count) and is left alone: with both readers fixed, nothing can hand it a NaN.
- `RackSplit::save` (`src/core/RackSplit.cpp:70-79`) needs no guard: it can no longer be given a NaN. (Noted under Other findings.)
- The wider type the value flows into - `float` in `RackSplitFilter::configureBands`/`designBiquad` - is not changed, because a finite in-range float is what it already contracts for.
- Other `rack.*` commands (`rack.add_chain`, `rack.get_state`, `rack.layer_*`, `rack.macro_*`, `rack.remove_chain`, `rack.set_selected`, `rack.wrap`, `rack.zone_*` - the full group is listed in `tools/mcp-zene-control/zene_control/commands_snapshot.json`) do not write crossover frequencies at all: `setSplit` is called only from `applySplit`/`rackSplit` (`src/core/ControlCommandsDeviceTools.cpp:137,169`), and `crossovers` appears nowhere else in `src/`. `rack.get_state` reads the split through `rackSplitJson` (`src/core/ControlRackSupport.cpp:224`) and reports whatever is stored, unchanged by this fix.
- The schema was not changed. Making `crossovers` an `{"items":{"type":"number"}}` array would not reject a NaN (`ControlSchema.cpp:46-62,84-104`), and adding non-finite rejection to the shared validator would change every command's behaviour, far outside this finding.

**4. No collateral damage: old projects and saved data load as before.** The command path rejects nothing it accepted before except NaN: `+-inf` were already out of range, and every finite in-range value still applies (the test asserts 1000 and 15000 Hz are stored). In `load`, exactly one value changes behaviour - a NaN is dropped like unreadable text; finite values keep their clamp, `40000` still becomes `MaxCrossoverHz`, and `inf` still clamps to `MaxCrossoverHz` as before (`logs/test-10-green-restored-final.log`). The 5-frequency bound is untouched, and `anOverlongCrossoverCountIsClampedAndSavedSafely` still passes in the same binary. Nothing was added to the audio thread, the undo step stays one per `rack.split` call (the test counts them), and no command was added or renamed, so `commands_snapshot.json` is unchanged.

**5. Verdict evidence.** This is not an ALREADY-FIXED or FALSE-POSITIVE case: the pre-fix code is `src/core/ControlCommandsDeviceTools.cpp:120-121` (`!value.isDouble() || hz < Min || hz > Max`, which is false for NaN) and the pre-fix `src/core/RackSplit.cpp:88-92` (`toFloat` + `clamp`, both NaN-transparent); the RED runs above show the NaN being accepted (`errorKind` 0) and stored (`crossoverCount` 3).

**Sibling commands in the command file I changed.** `src/core/ControlCommandsDeviceTools.cpp` registers `rack.split`, `mixer.console_apply` and `plugin.impulse_load`. Only `rack.split` reaches `readCrossovers`/`RackSplit`: `mixer.console_apply` already guards its one free number with `!std::isfinite(drive)` (`:317-318`) and refuses NaN/inf, and `plugin.impulse_load` takes a file path, not a frequency.

**The `rack.*` siblings the check lists** - `rack.add_chain`, `rack.get_state`, `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`, `rack.layer_zone_add`, `rack.layer_zone_remove`, `rack.layers`, `rack.macro_add`, `rack.macro_remove`, `rack.macro_set`, `rack.macro_set_pair`, `rack.macro_target_add`, `rack.macro_target_remove`, `rack.remove_chain` (and `rack.set_selected`, `rack.wrap`, `rack.zone_add`, `rack.zone_remove`, `rack.zone_resolve` in the same group) - are not affected and need no change: none of them reads, validates or stores a crossover frequency. `Rack::m_split` is written only by `Rack::setSplit` (`src/core/Rack.cpp:246-256`) and by `Rack::clear` (`:226-244`, which resets it to `none` without reading a frequency); `setSplit` is called only from `rack.split`'s two call sites (`ControlCommandsDeviceTools.cpp:137,169`). Chain/layer/zone/macro/selection commands work on the chain list (`Rack::addChain` `:179`, `Rack::removeChain` `:192`, `Rack::setSelectedChain` `:215`) and never touch the split; `rack.get_state` only reports what is stored (`ControlRackSupport.cpp:224`). They stay consistent with the fix because the value they can observe is now never NaN.

**What is unverified.** Only the X11/Qt 6/libstdc++ build on this box was built and run; Qt 5.15 and MSVC were not, though `std::isfinite`/`std::isnan` are C++11 `<cmath>` and no Qt-specific API was added. Local TSan does not run here; the change adds no shared state, no lock and no allocation, so there is no race to reason about. The plug-in-less drum rack tests and the 13 unbuilt `Rack` tests could not be run in this tree (see the note above) - neither touches `rack.split`'s argument parsing or `RackSplit::load`.

## Other findings

- `RackSplit::save` writes a NaN crossover as the text `nan` (`src/core/RackSplit.cpp:77`); it is only unreachable now because both readers refuse NaN. A future caller that bypasses `readCrossovers`/`load` would reintroduce the poisoning. Not changed here (no path reaches it).
- This build tree builds only `DeviceToolsTest` and `DeviceToolsChainTest`, so `ctest -R 'DeviceTools|Rack'` reports 11 of its 15 tests `***Not Run`; `ControlDrumRackPads` and `ControlDrumRackChains` fail with `build lists no loadable audiofileprocessor module`. Environment gaps, not regressions from this change.
