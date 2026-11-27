FIXED

# Cluster new-p17-111: an invalid envelope attack text loaded as zero

Product code and its regression test are committed in `1717dbe608`; the commits after it touch this
report only (the product files are byte-identical to that commit).

Finding (Luna patrol, BUG 8): `src/core/ModulationLayer.cpp:103` — `toFloat()` returns 0 for text it
cannot convert when no success flag is asked for, and the finite check then accepted that 0 instead of
using the fallback attack. A project with `shape="envelope" attack="bad"` loaded with attack 0, an
immediate peak.

## Decision

**REAL.** At HEAD the value was read by
`source.attack = boundedValue(element.attribute(QStringLiteral("attack"), QStringLiteral("0.1")), 0.f, 0.1f);`
(`src/core/ModulationLayer.cpp:172` at HEAD, now deleted). `boundedValue()`
(`:103` at HEAD) did `const float value = text.toFloat();` - Qt documents that failure
returns 0.0 (`qstring.html`, `QString::toFloat`: "str2.toFloat(&ok); // returns 0.0, sets ok to
false") - and `std::isfinite(0)` is true, so `std::clamp(0, 0, 1) = 0` was accepted as the attack.
`validSource()` (`:408`) bounds the rate and the phase only, so nothing downstream caught it.
Reproduced before any change: the RED run below has
`FAIL! : ModulationLayerTest::aMalformedAttackIsRefused() ... Actual (layer.loadSettings(root)): 1
Expected (false): 0` at `tests/src/core/ModulationLayerTest.cpp(448)` (`test-1-red.log`,
`test-10-final-red-reverted.log`).

## Contract (why the block is refused, not repaired)

- The file already states the rule next to the reader that this one skipped:
  `hasAttribute()` (`src/core/ModulationLayer.cpp:109-112`) — "An absent attribute has a documented
  default; a PRESENT one that is not a number is a corrupt block, which is a different thing and must
  not read as that default." `0.1` is attack's documented default (`include/ModulationLayer.h:161`),
  so reading `bad` as `0.1` would be the forbidden case, not the fix the finding lists second.
- `docs/MODULATION.md` §6: "**A corrupt or empty block loads as an EMPTY layer**, never a repaired
  one ... Nothing is guessed".
- Siblings already do exactly this: `readSourcePhase` (`:152`), `readSourceFlags` (`:159`),
  `readRoute`'s address and flag checks (`:188-193`), fixed by clusters 5182 / new-p16-138 / 5184 in
  this same file (`docs/qwen-fixes-2026-10/cluster-new-p16-138.md`).

## The fix (src/core/ModulationLayer.cpp, no header change)

- `:119-129` `floatAttribute()`: a present attribute now also fails when the number is **not finite**
  (`if (!ok || !std::isfinite(value)) { return false; }`, `:124`). This is the checked reader the
  phase already used; it makes "present and not a usable number" one condition for both callers.
  Identical outcome for the phase: `validSource()` already refused a NaN or infinite phase
  (`!(NaN >= 0)` is true, `!(inf < 1)` is true), so the same modulator is refused one step earlier.
- `:233-238` `loadModulator()`: the attack joins the checked reads
  (`|| !floatAttribute(node, QStringLiteral("attack"), 0.1f, &source.attack)`, `:236`), and a numeric
  attack keeps the clamp boundedValue() gave it (`source.attack = std::clamp(source.attack, 0.f, 1.f);`,
  `:238`). `readSource()` no longer reads the attack (the `boundedValue()` line is gone).
- `QString why;` in the same function was dead (`validSource(source, &why)` never read it) and is now
  `validSource(source, nullptr)` (`:239`). It is removed because the file-length ratchet left no room:
  the measured CODE lines of this file are **499 at HEAD and 499 after the change** (same awk counter
  the gate uses, `scratch-codelines.awk` + `scratch-base-ModulationLayer.cpp`).
- `boundedValue()` itself is left as it was, with a comment naming the trap (`:99-107`): its two
  remaining call sites are `steps` (`:174`) and `depth` (`:194`), whose fallback **is 0** - the same
  value a failed conversion produces - so neither can read something nobody authored, and the test
  asserts that they still read 0 (no collateral change).

Callers and siblings checked: `floatAttribute` has one other caller, `readSourcePhase` (`:154`);
`boundedValue` has the two callers above; `readSource` is called only from `loadModulator` (`:232`);
`loadModulator` only from `loadSettings` (`:597`); `saveSource` (`:79`) writes `attack` only for the
envelope shape and only as a number, so saved projects are unchanged; the command path validates
`attack` as a JSON number in `ControlCommandsModulator.cpp:337` (JSON cannot carry NaN) and is
untouched. No other XML reader of `<modulator>` exists.

Realtime, undo and commands: load path only. Nothing runs per period, no allocation, lock or log is
added; no control command, no undo step, no `ControlCommandsSnapshot` change.

## Regression test

`tests/src/core/ModulationLayerTest.cpp:436` `aMalformedAttackIsRefused` (new slot, same file, next to
`aMalformedPhaseIsRefused`). Deterministic: the XML is a DOM built in memory, no clock, no sleeps, no
threads, no seam needed. It asserts:
1. `shape="envelope" attack="bad"` refuses the block: `loadSettings` false, `modulatorCount() == 0`
   (this is the line that fails without the fix).
2. `attack="nan"` is refused too.
3. absent attack keeps 0.1, `attack="0.25"` reads as written, `attack="2"` is still clamped to 1.
4. no collateral change: `steps="bad,0.5"` still reads as `{0, 0.5}` and a route `depth="bad"` still
   reads as 0.

## Evidence (exact commands, EXIT codes; logs in `…/runs/new-p17-111.r1/logs/`)

| step | command | EXIT | result |
|---|---|---|---|
| build RED | `cmake --build build --target ModulationLayerTest -j4` | 0 | built (`build-1-red.log`) |
| RED | `cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure` | 8 | 20 passed, 1 failed; `aMalformedAttackIsRefused` `Actual (layer.loadSettings(root)): 1` `Expected (false): 0` at `ModulationLayerTest.cpp(448)` (`test-1-red.log`) |
| build GREEN (first version) | `cmake --build build --target zene ModulationLayerTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4` | 0 | `build-2-green.log` |
| GREEN | `cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure` | 0 | 1/1 passed (`test-2-green.log`) |
| single case | `./ModulationLayerTest aMalformedAttackIsRefused` | 0 | `PASS : ModulationLayerTest::aMalformedAttackIsRefused()`, 3 passed (`test-3-green-single.log`) |
| family targets | `cmake --build build --target ModulationLayerValueTest ModulationAudioViewTest ModulatorToolsTest -j4` | 0 | `build-3-family.log` |
| family (first fix) | `cd build/tests && ctest -R '^(ModulationLayerTest\|ModulationLayerProjectRoundTripTest\|ModulationRateTest\|ModulationLayerValueTest\|ModulationAudioViewTest\|ModulatorToolsTest)$'` | 8 then 0 | first run: 3 `Not Run` (executables not built, `test-4-family.log`); after the build: 6/6 passed (`test-5-family.log`) |
| file-length ratchet | `bash tests/file-length-gate.sh --check` | 1 | `REGRESSION: new file over 500 lines: src/core/ModulationLayer.cpp (510)` while the first version of the fix added a helper (`gate-8-file-length.log`) - the fix was restructured to 499 lines |
| 4b proof, revert | `git diff -- src/core/ModulationLayer.cpp > $LOG/fix.patch`; `git apply -R $LOG/fix.patch` | 0, 0 | `step4b-final-revert-build.log` |
| 4b proof, RED | `cmake --build build --target ModulationLayerTest -j4`; `cd build/tests && ctest -R '^ModulationLayerTest$'` | 0, 8 | fails at `ModulationLayerTest.cpp(448)`, `Actual 1 Expected 0` (`test-10-final-red-reverted.log`) |
| 4b proof, restore | `git apply $LOG/fix.patch`; `cmake --build build --target zene ModulationLayerTest -j4` | 0, 0 | `step4b-final-reapply-build.log` |
| 4b proof, GREEN | `cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure` | 0 | 1/1 passed (`test-11-final-green-restored.log`) |
| final build | `cmake --build build --target zene ModulationLayerTest ModulationLayerProjectRoundTripTest ModulationRateTest ModulationLayerValueTest ModulationAudioViewTest ModulatorToolsTest -j4` | 0 | `build-4-final.log` |
| final family | `cd build/tests && ctest -R '^(ModulationLayerTest\|ModulationLayerProjectRoundTripTest\|ModulationRateTest\|ModulationLayerValueTest\|ModulationAudioViewTest\|ModulatorToolsTest)$' --output-on-failure` | 0 | 6/6 passed (`test-8-final-family.log`) |
| final single case | `./ModulationLayerTest aMalformedAttackIsRefused` | 0 | 3 passed (`test-9-final-single.log`) |
| related paths | `cmake --build build --target ControlModulatorCommandsTest ProjectOpenIntegrityTest InstrumentRoutingTest -j4`; `cd build/tests && ctest -R '^(ControlModulatorCommandsTest\|ProjectOpenIntegrityTest\|InstrumentRoutingTest)$' --output-on-failure` | 0, 0 | the command surface, project open and instrument routing that read this layer: 3/3 passed (`test-12-related.log`) |

## Gates

`feature_check.py` **cannot complete in this sandbox**, and it is an environment limit, not a code
result: its baseline step runs `git -C …/qwen/gate-baselines/tree checkout --detach <base>`, which
this lane's git shim refuses (`bunny-guard … is not allowed in a Bunny lane`, exit status 97), and the
`~/.local/share/zene-bunny-fix` mount is read-only (`findmnt`: `… btrfs ro,...`; `touch` → `Read-only
file system`), so its `gate-baselines/<base>.json` cache can never be written. `lizard`, which the
complexity gate needs, was also missing; I installed it into this run's log folder
(`pip3 install --target $LOG/pylib lizard`, 1.26.1, `gate-0-lizard-install.log`) and ran the gates
with `PYTHONPATH=$LOG/pylib`.

`gates-2-feature-check-final.log` is that run: `EXIT=1`, ending in
`subprocess.CalledProcessError: … ['git', '-C', '…/gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9…'] returned non-zero exit status 97`.

So each gate row was run directly from the worktree, exactly as `feature_check.py` runs it (its
`SIMPLE` and `RATCHET` lists), with the exit code kept unpiped:

| gate (feature_check row) | command | EXIT | log |
|---|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-final-1-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-final-2-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-final-3-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-final-4-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-final-5-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-final-6-doc-figures.log` |
| complexity (gate 4) | `PYTHONPATH=$LOG/pylib bash tests/complexity-gate.sh --check` | 0 | `PASS (check mode: no regressions; baseline not written)`, no item in `src/core/ModulationLayer.cpp` (`gate-7-complexity-2.log`, first attempt without lizard: `gate-7-complexity.log` EXIT=2) |
| file-length (gate 7) | `bash tests/file-length-gate.sh --check` | 0 | `PASS (check mode: no regressions…)`, file at 499 code lines (`gate-8-file-length-2.log`) |

Registration: no new file. `src/core/ModulationLayer.cpp` is already listed in
`tests/fork-sources.txt:2148`; `tests/src/core/ModulationLayerTest.cpp` is registered in
`tests/all-sources.txt:3128` (stated at `tests/fork-sources.txt:3027`), and it is not in the fork scope
the file-length gate measures, so the new slots do not enter that ratchet. Both list gates pass above.

`submit_check.py` (`submit-check-2.log`, EXIT 1) reports:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p17-111.md
  PASS  tests added or changed - tests/src/core/ModulationLayerTest.cpp
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The one FAIL is `feature_check.py` itself, for the environment reasons above; every gate it would run
passes when run directly (the eight-row table). This patch cannot make that script's baseline cache
writable from inside the lane.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R $LOG/fix.patch`, EXIT 0), rebuilt (EXIT 0), `ctest -R '^ModulationLayerTest$'`
  → **EXIT 8**, `FAIL! … aMalformedAttackIsRefused … Actual (layer.loadSettings(root)): 1 Expected
  (false): 0 … ModulationLayerTest.cpp(448)` (`test-10-final-red-reverted.log`). Restored
  (`git apply $LOG/fix.patch`, EXIT 0), rebuilt (EXIT 0), same command → **EXIT 0**, 1/1 passed
  (`test-11-final-green-restored.log`).
- **The test is deterministic.** A DOM built in memory (`QDomDocument`/`createElement`), no clock, no
  sleep, no thread, no fixture file, no injected time; it reads the layer through `loadSettings()`.
- **The fix is at the cause and complete.** The cause was reading `attack` through a helper that
  cannot report a failed conversion. `attack` is now read by `floatAttribute()` (`:119`), the checked
  primitive the phase already used, and that primitive now also refuses a non-finite number (`:124`),
  which is the one place a NaN could still have reached `std::clamp` and then a parameter. Every
  caller of the two helpers was checked (`floatAttribute`: `readSourcePhase` `:154`; `boundedValue`:
  `steps` `:174`, `depth` `:194`), as were `readSource`, `loadSettings` (`:597`), the writer
  (`saveSource` `:79`) and the command schema (`ControlCommandsModulator.cpp:337`). The phase's
  behaviour is unchanged: `validSource()` refused NaN/±inf phase before, and the same blocks are
  refused now, one step earlier.
- **No collateral damage.** `saveSource()` writes `attack` only for the envelope shape and only as a
  number, so every project this build can save reloads exactly as before; a numeric attack still
  reads as written and `attack="2"` is still clamped to 1 (asserted); a corrupt `step` value and a
  corrupt route `depth` still read as 0, their fallback (asserted), because `boundedValue()` is
  untouched. The file's measured code lines are 499 before and 499 after, so the file-length ratchet
  is not moved. The check added is the file's existing "present and not a number refuses the block"
  rule, which no legitimate writer output violates (the writer emits a number for `attack`).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED with the RED run above.
- **Completion check (`submit_check.py`, `submit-check-1.log`):** every row PASS except
  `FAIL gates (feature_check.py)`, which is the environment limit described above and not a result of
  this patch: the gate script cannot write its baseline cache on the read-only
  `zene-bunny-fix` mount, and the `git checkout` it runs there is refused by this lane's git shim
  (`gates-2-feature-check-final.log`: `CalledProcessError … 'git', '-C', '…/gate-baselines/tree',
  'checkout', '-q', '--detach', '23cd3568d9…' … exit status 97`; `findmnt` shows
  `… btrfs ro,…` and `touch` in that tree returns `Read-only file system`). The eight gate rows that
  FAIL is computed from were therefore run directly, all exit 0 (table above). The image also lacks
  `lizard`; the complexity row above was run after installing it into this run's log folder
  (`pip3 install --target $LOG/pylib lizard`, 1.26.1), because `~/.local/lib` is read-only too
  (`gate-0-lizard-install.log`).

## Other findings

- `boundedValue()` (`src/core/ModulationLayer.cpp:103`) still calls `toFloat()` without the success
  flag. Today that is harmless because both remaining call sites (`steps` `:174`, `depth` `:194`) pass
  a fallback of 0, the same value a failed conversion returns; passing a non-zero fallback to it again
  would recreate this bug. The header comment now says so.
- `src/core/ModulationLayer.cpp` measures 499 CODE lines against the 500-line ratchet; the first
  version of this fix (a named `readSourceAttack()` helper) tripped it
  (`gate-8-file-length.log`, `REGRESSION: new file over 500 lines: src/core/ModulationLayer.cpp (510)`),
  which is why the fix is written inline in `loadModulator()`. The file has one line of headroom.
- `feature_check.py` and `submit_check.py`'s gate row cannot pass in this lane: the
  `zene-bunny-fix` mount is read-only, so the gate script cannot cache its base listings, and the
  checkout it runs first is refused by the git shim. `lizard` is not installed in the image either.
- `tests/src/core/ModulationLayerTest.cpp` is 612 code lines and is not measured by the file-length
  gate because it is registered only in `tests/all-sources.txt`; the fork-scope ratchet therefore does
  not constrain it.
