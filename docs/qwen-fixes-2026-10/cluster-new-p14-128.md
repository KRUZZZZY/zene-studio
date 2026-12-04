FIXED

# Cluster new-p14-128: reversed keymap bounds silently make every key unmapped

## Verdict: REAL

`Keymap::loadSettings()` clamped `first_key` and `last_key` independently and never ordered them
(`src/core/Keymap.cpp:151-152` at HEAD). `Keymap::getDegree()` rejects a key outside
`[m_firstKey, m_lastKey]` (`src/core/Keymap.cpp:78` at HEAD, now `:79`), so a stored pair
`first_key="100" last_key="10"` loads as an empty range: every key from 0 to 127 is rejected and the
instrument is silent.

The intended contract is an ordered range. The sibling `.kbm` loader already enforces it: `keyBoundsOf()`
returns false with "first key %1 is above last key %2" (`src/core/SessionTuningScala.cpp:278-283`). A
project element has no refusal channel (`SerializingObject::restoreState` calls the `void`
`loadSettings()`, `src/core/SerializingObject.cpp:69-71`), so the loader must normalize instead.

How a reversed pair reaches a project file: the Microtuner editor fills its two spin boxes from the
stored keymap (`src/gui/MicrotunerConfig.cpp:317-318`), `applyKeymap()` builds a `Keymap` from those
models without checking their order (`src/gui/MicrotunerConfig.cpp:480-489`), and
`Keymap::saveSettings()` writes both values back as-is (`src/core/Keymap.cpp:133-134`). The loaded
project then rejects every key. This report fixes the loader only; the editor path is listed under
Other findings and is unchanged.

## Fix

`src/core/Keymap.cpp:154-158` — after the two clamps, read the pair in order:

```cpp
	m_firstKey	= std::clamp(element.attribute("first_key").toInt(), 0, NumKeys - 1);
	m_lastKey	= std::clamp(element.attribute("last_key").toInt(), 0, NumKeys - 1);
	// A reversed pair would make getDegree() reject every key and silence the
	// whole instrument. The .kbm loader refuses such a file (SessionTuningScala's
	// keyBoundsOf), but a project element has no refusal path here, so the two
	// endpoints of the one range are read in order instead of dropped.
	if (m_firstKey > m_lastKey) {std::swap(m_firstKey, m_lastKey);}
```

`<utility>` is included for `std::swap` (`src/core/Keymap.cpp:30`). Nothing else changed: an ordered
pair is stored exactly as it was, `getDegree()`/`getOctave()` are untouched, and `saveSettings()` then
writes the ordered pair so a re-save cannot persist the broken one again.

Callers and siblings checked:

- `Song::restoreKeymapStates()` -> `SerializingObject::restoreState()` -> `loadSettings()`
  (`src/core/Song.cpp:2816-2823`, `src/core/SerializingObject.cpp:69-71`) is the project path;
- `MicrotunerConfig::updateKeymapForm()`/`applyKeymap()` and the `Microtuner` readers only consume
  `getFirstKey()`/`getLastKey()`/`getDegree()`, which keep their signatures and ordered-range meaning;
- `SessionTuningScala::keyBoundsOf()` already refuses a reversed `.kbm` before a `Keymap` is built, so
  the value constructor's callers cannot deliver a reversed pair from that path;
- the value constructor keeps its historical behaviour (`src/core/Keymap.cpp:52-68`); the finding is
  about persisted settings, and changing the constructor would alter the editor's in-session state,
  which is out of scope.

## Regression test

`tests/src/core/SessionTuningTest.cpp::aKeymapWithReversedLoadedBoundsKeepsItsKeysMapped`
(the existing test file for this area, next to the earlier keymap-bounds regression
`aKeymapWithOutOfRangeLoadedMiddleKeyIsClampedBeforeMapping`). It builds the XML itself and injects
every value, so it is deterministic: no clock, no sleep, no thread, no fixture file.

Test matrix:

| path | covered by | result |
| --- | --- | --- |
| normal path | ordered pair `36/96` loads as `36..96`, key 35 unmapped; existing middle-key slot still loads `0/127` and maps key 60 | PASS |
| failure (the finding) | reversed `100/10` loads as `10..100`; keys 10, 60, 100 mapped; keys 9 and 101 unmapped | PASS with fix, FAIL without |
| limits / exhaustion | `first_key=5000 last_key=-5` is clamped to `127/0` first, then ordered to `0..127` (empty map -> linear 1:1) | PASS |
| reconfiguration | the same `Keymap` object is loaded three times in a row; each load replaces the previous range and map | PASS |
| save after load | `saveSettings()` writes `10`/`100`, so the normalised pair round-trips | PASS |
| audio thread | `loadSettings()` is load-time only; `getDegree()` is unchanged, so no work is added per period | n/a by design |
| platforms | `std::swap` + `QDomElement` only; no Qt 6-only API; no header changed, so no other target needs a rebuild | n/a by design |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-128.r1/logs/`. Builds used `-j4`.
`ctest` ran from `build/tests`.

| Log | Command | Exit | Result |
| --- | --- | ---: | --- |
| `build-1.log` | `cmake --build build --target zene SessionTuningTest tripleoscillator -j4` | 0 | Test and engine built with the new test, product code unfixed. |
| `test-1.log` | `ctest -R '^SessionTuningTest$' --output-on-failure` | 8 | RED: 29 passed, 1 failed. `FAIL! : SessionTuningTest::aKeymapWithReversedLoadedBoundsKeepsItsKeysMapped() ... Actual (loaded.getFirstKey()): 100`, `Expected (10): 10`, `SessionTuningTest.cpp(1304)`. |
| `build-2.log` | `cmake --build build --target zene SessionTuningTest tripleoscillator -j4` | 0 | Rebuilt after the fix in `src/core/Keymap.cpp`. |
| `test-2.log` | `ctest -R '^SessionTuningTest$' --output-on-failure` | 0 | GREEN: 1/1 passed. |
| `build-3.log` | `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest -j4` | 0 | The rest of the `ctest -R SessionTuning` family built. |
| `test-3.log` | `ctest -R 'SessionTuning' --output-on-failure` | 0 | Family GREEN: SessionTuningTest, SessionTuningPublicationTest, SessionTuningMenuTest - 3/3 passed. |
| `fix.patch` | `git diff -- src/core/Keymap.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-128.r1/logs/fix.patch` | 0 | 24-line patch holding only the product change. |
| - | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-128.r1/logs/fix.patch` | 0 | Product change removed; `git diff --stat` then showed only the test file. |
| `build-4.log` | `cmake --build build --target zene SessionTuningTest -j4` | 0 | Rebuilt without the product change. |
| `test-4.log` | `ctest -R '^SessionTuningTest$' --output-on-failure` | 8 | Reverse-patch RED: 29 passed, 1 failed, same slot, same `Actual 100 / Expected 10`. |
| - | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-128.r1/logs/fix.patch` | 0 | Product change restored. |
| `build-5.log` | `cmake --build build --target zene SessionTuningTest -j4` | 0 | Rebuilt with the fix restored. |
| `test-5.log` | `ctest -R 'SessionTuning' --output-on-failure` | 0 | Recovery GREEN: 3/3 passed. |

The regression fails without the product change (exit 8, both before the fix and after the reverse
patch) and passes with it (exit 0).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exited 1
(`gate-1.log`) without printing a table, because the ratchet baseline for this branch's base commit
`23cd3568d9a36b46186ada831ed4f536e29749f2` is not in the read-only cache
`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/`, and the bunny git guard refuses the
checkout the helper needs:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane
OSError: [Errno 30] Read-only file system: '/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/.warm.lock'
```

This is the failure mode `warm_feature_baselines.py` documents; the cache is filled outside the jail and
cannot be written from this session. A second run with this report and the registration lines present
(`gate-5.log`) repeated the same exit 1. The six simple gates ran before the crash and passed (their logs
are in `build/feature-check/`):

| Gate | Exit | Evidence |
| --- | ---: | --- |
| fork-sources | 0 | "PASS: every tracked source in scope is registered" |
| all-sources-reproduce | 0 | "REPRODUCES: the entry list in all-sources.txt is the recipe's own output." |
| no-upstream-regression | 0 | "PASS: every change to upstream-inherited code ... is declared" |
| check-namespace | 0 | "0 errors." |
| no-tautology | 0 | "PASS: every registered test file has test slots and real assertions" |
| doc-figures | 0 | "RESULT: PASS" |

The two ratchets were run directly, the complexity one with `lizard` installed in an isolated venv
(system python is PEP 668 managed, so the gate's own `pip install lizard` hint cannot be followed
globally):

| Log | Command | Exit | Result |
| --- | --- | ---: | --- |
| `gate-3-file-length.log` | `bash tests/file-length-gate.sh --check` | 0 | 0 `REGRESSION` lines, none in my files. |
| `gate-4-complexity.log` | `PATH=<venv>/bin:$PATH bash tests/complexity-gate.sh --check` | 0 | "PASS (check mode: no regressions; baseline not written)", 0 `REGRESSION` lines; `tests/complexity-baseline.tsv` holds no entry for `src/core/Keymap.cpp` or the test file. |
| `gate-2-complexity.log` | `bash tests/complexity-gate.sh --check` (without the venv) | 2 | `complexity-gate: lizard is not installed - run: pip install lizard`; that is a missing tool, not a gate finding. |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED `test-1.log` exit 8 and reverse-patch RED `test-4.log` exit 8, both naming
  `aKeymapWithReversedLoadedBoundsKeepsItsKeysMapped()` with `Actual 100 / Expected 10`; GREEN
  `test-2.log` and `test-5.log` exit 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The test constructs the XML and
  every attribute itself (`first_key`, `last_key`, `middle_key`, `base_key`, the 12 degrees) and calls
  `Keymap::loadSettings()`/`saveSettings()` synchronously; there is no clock, thread, file or fixture.
- **The fix is at the cause and complete; every caller and sibling was checked.** The project path
  (`Song::restoreKeymapStates` -> `SerializingObject::restoreState` -> `loadSettings`) is the only
  writer of these fields; `getDegree()`/`getOctave()`/`getFirstKey()`/`getLastKey()` keep their
  contract; the `.kbm` sibling already refuses a reversed pair (`SessionTuningScala.cpp:278-283`); the
  value constructor's callers were enumerated above and keep their behaviour.
- **No collateral damage.** Only a reversed pair changes behaviour, and that state was previously
  unusable. Every persisted keymap in the tree is ordered: `data/projects/templates/default.mpt:144,146`
  (`0/127`) and all nine entries of `tests/data/legacy-projects/vst2-vestige-vsteffect.mmp:101-109`
  (`0/127`); the new test also verifies an ordered pair (`36/96`) loads unchanged, so the check cannot
  reject a caller that legitimately uses a range.
- **Undo and commands.** `Keymap::loadSettings()` is load-time code; no command, undo step,
  reversibility class or `ControlCommandsSnapshot` changed.
- **Realtime.** `loadSettings()` is not on the render path, adds no allocation/lock/log beyond the
  `QDomElement::attribute()` reads it already made, and `getDegree()` - which the render path calls -
  is byte-identical.
- **Gates.** Six simple gates PASS; `file-length` and `complexity` PASS with no regression lines in my
  files. `feature_check.py` itself cannot print its table in this session for the missing, read-only
  base baseline described above; the pre-submit check will repeat that exit 1 for the same reason.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the bug was reproduced in a running test before the
  fix.

## Other findings

- `MicrotunerConfig::applyKeymap()` (`src/gui/MicrotunerConfig.cpp:475-495`) still accepts a reversed
  pair from its two spin boxes and only warns when the base key is unmapped; the loaded copy is now
  ordered, the in-session object is not. A GUI-side ordering check would be a separate finding.
- `SessionTuning::feedKeymap()` -> `buildTable()` (`src/core/SessionTuning.cpp:197-238`) publishes an
  all-zero (silent) table for such a keymap instead of refusing it; it is unreachable from project load
  after this fix but still reachable from the editor. Not changed here.
- Harness: `feature_check.py`'s ratchet baseline for base `23cd3568d9` is missing from the read-only
  `gate-baselines` cache, and `warm_feature_baselines.py` fails inside the jail with
  `OSError: [Errno 30] Read-only file system` on `.warm.lock`; the system `python3` also lacks `lizard`
  (PEP 668), so `tests/complexity-gate.sh --check` exits 2 unless a `lizard` binary is on `PATH`.
