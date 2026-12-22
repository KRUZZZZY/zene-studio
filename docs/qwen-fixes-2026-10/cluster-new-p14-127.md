FIXED

# Cluster new-p14-127: "Invalid keymap frequency data becomes zero hertz"

## Verdict: REAL. `Keymap::loadSettings()` wrote `QString::toDouble()`'s `0.0` failure answer over the 440 Hz default

`src/core/Keymap.cpp:155` (before this fix) read

```cpp
m_baseFreq	= element.attribute("base_freq").toDouble();
```

`QString::toDouble()` without the `bool*` form cannot report a failed conversion, and `QDomElement::attribute()`
answers an empty string for an attribute that is not there: a keymap element with no `base_freq`, or with a
value the conversion rejects, therefore stored `0.0f` over the constructor's `DefaultBaseFreq`
(`include/Note.h:97`, `const float DefaultBaseFreq = 440.f`, set by `Keymap::Keymap()` at
`src/core/Keymap.cpp:70`). The stored value is the reference frequency every keymap-derived pitch is a
multiple of, so the whole keymap became 0 Hz:

| Consumer | Line | What a zero reference does |
| --- | --- | --- |
| `Microtuner::keyToFreq()` | `src/core/Microtuner.cpp:109` | `middleFreq = getBaseFreq() / pow(...)`; every mapped key returns `0.0f` |
| `Microtuner::keyToFreq()`, single-interval scale | `src/core/Microtuner.cpp:86` | returns `getBaseFreq()` directly, i.e. `0` |
| `SessionTuning::referenceOf()` | `src/core/SessionTuning.cpp:95` | the table's reference `middleFreq` becomes 0 |
| `SessionTuning::frequencyForKey()` | `src/core/SessionTuning.cpp:138`, `:144` | the constant-scale branch returns 0; every other key is `middleFreq * ...` = 0 |
| `SessionTuning::tableFrequenciesAreRenderable()` | `src/core/SessionTuning.cpp:148-150` | 0 is allowed **only** for an intentionally unmapped key, so a zero reference makes a fed table non-renderable |
| `InstrumentTrack::baseFreq()` | `src/tracks/InstrumentTrack.cpp:206` | a microtuned track's base frequency is 0 |

The test written first for this finding printed the stored value for each unusable spelling
(`test-1-red.log`): `(absent) -> 0`, `not-a-frequency -> 0`, `0 -> 0`, `-440 -> -440`, `inf -> inf`,
`nan -> nan`, `1e-320 -> 0` Hz. The last three show the same line also let a non-finite value (and a
value that narrows to float zero) into the member untouched.

The intended contract already exists one file over: the `.kbm` loader rejects a base frequency that is
not `ok`, not finite, not positive, above `float`'s range, or that narrows to `0.0f`
(`src/core/SessionTuningScala.cpp:244-256`, "field 6 must be a positive base frequency the render path
can use"). `loadSettings()` cannot refuse - it returns `void` (`include/SerializingObject.h:67`) - so the
XML loader applies the same usability rule and keeps the documented default instead.

## The fix

| File:line | Before -> after |
| --- | --- |
| `src/core/Keymap.cpp:48-59` (new, file-local) | `baseFreqOf(const QString&)`: `toDouble(&ok)`, and unless the result is `ok`, finite, `> 0`, `<= std::numeric_limits<float>::max()` and not `static_cast<float>(v) == 0.0f`, returns `DefaultBaseFreq` |
| `src/core/Keymap.cpp:179` | `element.attribute("base_freq").toDouble()` -> `baseFreqOf(element.attribute("base_freq"))` |
| `src/core/Keymap.cpp:28` | `#include <cmath>` for `std::isfinite` |

`saveSettings()` (`src/core/Keymap.cpp:160`) is unchanged: it writes the member, so a keymap that kept the
default saves `base_freq="440"` - the shape every existing project file already has
(`tests/data/legacy-projects/vst2-vestige-vsteffect.mmp:101`). The member's sources are now either the
default, a validated `.kbm` field (`src/core/SessionTuningScala.cpp:324-327`), or the Microtuner dialog's
model, whose range starts at `0.1f` (`src/gui/MicrotunerConfig.cpp:66`); the loader was the one unguarded
producer.

Only `base_freq` is narrowed this way. The four key attributes are clamped into `[0, NumKeys-1]` on the
lines above (`src/core/Keymap.cpp:175-178`), and a missing one lands on a *valid* MIDI key (0), so they do
not share this defect and are untouched (the existing `aKeymapWithOutOfRangeLoadedMiddleKeyIsClampedBeforeMapping`
slot still holds them).

## Regression tests

Both are new slots in `tests/src/core/SessionTuningTest.cpp`, the file that already holds the keymap-loader
regressions (`new-p9-209`, `new-p10-201`):

- `aKeymapWithAnUnusableBaseFrequencyKeepsTheReferencePitch()` (`:1307`) - through
  `checkUnusableBaseFrequencyKeepsTheDefault()` (`:1345`) for seven spellings of an unusable attribute:
  absent, `not-a-frequency`, `0`, `-440`, `inf`, `nan`, `1e-320`. Each case asserts
  `getBaseFreq() == DefaultBaseFreq`, then installs the loaded keymap in the Song over a 12-tone scale and
  asserts `Microtuner::keyToFreq(69, 69)` is 440 Hz - the keymap's own base key, so the pitch assertion
  cannot be satisfied by an interval ratio.
- `aUsableBaseFrequencyIsLoadedAsWritten()` (`:1323`) - `432.5` is kept, an unusable value falls back, and
  `415` replaces the fallback on the same object (the fallback does not stick).

The fixture `twelveDegreeKeymapElement()` (`:227`) builds the element shape `Song::saveKeymapStates()` writes:
a 12-entry 1:1 map, middle and base key 69.

Test matrix:

| Path | Test | Result |
| --- | --- | --- |
| Normal: usable attribute | `aUsableBaseFrequencyIsLoadedAsWritten` (`432.5`) | RED `EXIT=8` -> GREEN `EXIT=0` |
| Failure: seven unusable spellings | `aKeymapWithAnUnusableBaseFrequencyKeepsTheReferencePitch` | RED `EXIT=8` -> GREEN `EXIT=0` |
| Reconfiguration: invalid then valid on one object | `aUsableBaseFrequencyIsLoadedAsWritten` (fallback -> `415`) | GREEN |
| Reconfiguration: project load path | `Song::restoreKeymapStates()` (`src/core/Song.cpp:2845`) calls the same `loadSettings()` per keymap; `ProjectStateTest`, `ProjectSectionTest`, `ProjectOpenIntegrityTest`, `LegacyVst2ProjectTest`, `LegacyVst2ConversionTest` | pass |
| Exhaustion | not applicable: one scalar attribute is validated, no buffer, count or allocation is involved; the `<degree>` child walk (`src/core/Keymap.cpp:181-200`) is untouched | - |
| Audio thread | `loadSettings()` is reached only from project load / control / GUI loaders on the loader thread; the new code is a scalar comparison, no allocation, mutex, log or wait. Nothing new runs per period | not applicable |
| Platform/build | `std::isfinite` (`<cmath>`) and `QString::toDouble(bool*)` exist on Qt 5 and Qt 6 and on GCC/Clang/MSVC; no platform branch, no Qt-6-only API | built and run here with the worktree's Qt 6 + GCC |

## Commands run and exit codes (copied from the logs)

| # | Command (from the worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target SessionTuningTest -j4` (test added, product unmodified) | 0 | `build-1-red.log` |
| 2 | `ctest -R '^SessionTuningTest$' --output-on-failure` (from `build/tests`) | 8 | `test-1-red.log` |
| 3 | `cmake --build build --target SessionTuningTest -j4` (fix applied) | 0 | `build-2-green.log` |
| 4 | `ctest -R '^SessionTuningTest$' --output-on-failure` | 0 | `test-2-green.log` |
| 5 | `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest MicrotunerScaleFileTest ScaleIntervalOverflowTest LegacyVst2ProjectTest LegacyVst2ConversionTest ProjectOpenIntegrityTest ProjectStateTest ProjectSectionTest SongEmptyLoopRangeTest -j4` | 0 | `build-3-family.log` |
| 6 | `ctest -R '^(SessionTuningTest\|SessionTuningPublicationTest\|SessionTuningMenuTest\|MicrotunerScaleFileTest\|ScaleIntervalOverflowTest\|LegacyVst2ProjectTest\|LegacyVst2ConversionTest\|ProjectOpenIntegrityTest\|ProjectStateTest\|ProjectSectionTest\|SongEmptyLoopRangeTest)$' --output-on-failure` | 0 (11/11) | `test-4-family.log` |
| 7 | `git diff -- src/core/Keymap.cpp > .../logs/fix.patch` | 0 | `git-1-diff.log` |
| 8 | `git apply -R .../logs/fix.patch` | 0 | `git-2-revert.log` |
| 9 | `cmake --build build --target SessionTuningTest -j4` (product change reverted) | 0 | `build-5-reverted.log` |
| 10 | `ctest -R '^SessionTuningTest$' --output-on-failure` (product change reverted) | 8 | `test-5-red-reverted.log` |
| 11 | `git apply .../logs/fix.patch` | 0 | `git-3-reapply.log` |
| 12 | `cmake --build build --target SessionTuningTest -j4` | 0 | `build-6-reapplied.log` |
| 13 | `ctest -R '^SessionTuningTest$' --output-on-failure` | 0 | `test-6-green-reapplied.log` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8 gates) | `gates-1-feature-check.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-127` | 1 (pre-commit: no commit, no report - the items this commit closes) | `submit-1-check.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-127` (after the fix commit and again after this report's docs-only follow-ups) | 0 (`RESULT: PASS - submit`, five PASS, clean tree) | `submit-2-check.log`, `submit-3-check.log`, `submit-4-check.log` |

Runs 2 and 10 are the RED proofs: `0% tests passed`, `Totals: 29 passed, 2 failed`, and the eight
`FAIL!` lines name each unusable value and the usable-frequency slot. Run 13 is the same binary with the
product change back: `100% tests passed out of 1`.

`test-3-family.log` is an earlier family run in which ten of the eleven binaries were "Not Run" because
they had not been built yet; run 5 built them and run 6 is the result that counts.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED without `src/core/Keymap.cpp`: `test-5-red-reverted.log`, `EXIT=8`, eight `FAIL!` lines
  (`base_freq (absent) loaded as 0 Hz`, `not-a-frequency loaded as 0 Hz`, `0 loaded as 0 Hz`,
  `-440 loaded as -440 Hz`, `inf loaded as inf Hz`, `nan loaded as nan Hz`, `1e-320 loaded as 0 Hz`,
  plus `aUsableBaseFrequencyIsLoadedAsWritten` fuzzy-compare 0 vs 440). GREEN with it:
  `test-6-green-reapplied.log`, `EXIT=0`. `git apply -R`/`git apply` both returned 0
  (`git-2-revert.log`, `git-3-reapply.log`).
- **Deterministic.** No clock, sleep, thread or randomness: the test builds a `QDomElement` in memory,
  injects the attribute text (or leaves the attribute out), and reads the keymap through
  `Microtuner::keyToFreq(69, 69)` with a fixed 12-tone scale and a fixed base key. The same input runs in
  both directions and the RED log shows the same eight failures on every run.
- **Fix at the cause and complete.** The cause is the single parse at `src/core/Keymap.cpp:179`; the new
  `baseFreqOf()` sits on it and mirrors the existing `.kbm` rule (`src/core/SessionTuningScala.cpp:244-256`).
  Every reader of `getBaseFreq()` was checked and listed above (`Microtuner.cpp:86,109`,
  `SessionTuning.cpp:95,138,144`, `InstrumentTrack.cpp:206`); none of them validates, so none is left
  inconsistent. The four key attributes on the lines above are a different contract (clamped into the MIDI
  range) and are unchanged.
- **No collateral damage.** A project file written by `saveSettings()` carries `base_freq` as a plain
  float, so every existing project keeps loading the same value - `LegacyVst2ProjectTest`,
  `LegacyVst2ConversionTest`, `ProjectStateTest`, `ProjectSectionTest`, `ProjectOpenIntegrityTest`,
  `SessionTuningMenuTest`, `MicrotunerScaleFileTest`, `ScaleIntervalOverflowTest` and both
  `SessionTuningPublicationTest`/`SessionTuningTest` pass (`test-4-family.log`, 11/11). The only inputs
  that change are those that were unusable: missing, malformed, non-finite, non-positive, or below
  `float`'s smallest normal. The GUI cannot produce them (its model floor is `0.1f`,
  `src/gui/MicrotunerConfig.cpp:66`) and the `.kbm` loader refused them already. A project that a
  pre-fix build saved *after* loading such a keymap holds `base_freq="0"` and now loads as 440 Hz - the
  constructor default it was meant to have. No new limit applies to any other caller: the check is on one
  keymap attribute, and 440 Hz passes it.
- **Verdict ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED, with the RED run above
  as the proof that the defect was present on this branch.

## Other findings

- The four key attributes in the same function (`src/core/Keymap.cpp:175-178`) turn a malformed value into
  key 0 through `toInt()`'s failure answer. Key 0 is inside the MIDI range and the existing clamping
  regression accepts that, so it is not this bug - but a malformed `middle_key` silently moves the map's
  origin. Left alone here.
- `QString::toDouble()` accepting `inf`/`nan` with `ok == true` is what allows non-finite values past an
  `ok`-only check; the guarded call sites elsewhere in the tree that test only `ok` deserve a sweep
  (not done here).
