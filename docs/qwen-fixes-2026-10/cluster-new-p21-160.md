FIXED
new-p21-160: FIXED

## new-p21-160 — Default resonance is initialized from cutoff

**Decision: REAL.** `FilterDescription::resonance` was default-initialized from the cutoff spec.

- `plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h:18` (before this change): `float resonance { Default::filterCutoff };`. The finding said line 19; the line moved by one, the declaration is the one it describes.
- The intended contract is stated three times by the code that consumes the struct: `FilterPool.h:50` declares `float baseResonance { Default::filterResonance };` and `FilterPool.cpp:54` copies the struct field into it (`baseResonance = description->resonance;`); `Region.cpp:589` parses the opcode with `filters[filterIndex].resonance = opcode.read(Default::filterResonance);`; `plugins/SfzPlayer/sfizz/src/sfizz/effects/Filter.cpp:78` does the same for the effect filter (`desc.resonance = opc.read(Default::filterResonance);`). The struct initializer was the only one of the four that named `filterCutoff`, so it is out of line with its own consumers.

**Latent, not audible — and that decides how it is tested.** Both specs hold the same default value: `Default::filterCutoff` is `{ 0.0f, {0.0f, 20000.0f}, kPermissiveBounds }` (`Defaults.cpp:100`) and `Default::filterResonance` is `{ 0.0f, {0.0f, 96.0f}, kPermissiveBounds }` (`Defaults.cpp:102`). Neither carries a normalize flag, and `OpcodeSpec::operator T()` is `normalizeInput(defaultInputValue)` (`Defaults.h:128`), which is the identity without `kNormalizePercent`/`kNormalizeMidi`/`kNormalizeBend`/`kDb2Mag`. So `FilterDescription{}.resonance` was `0.0f` before the fix and is `0.0f` after it: no region, render or project file can observe a difference today. The defect is in the declaration — a copy-paste of the cutoff spec that would silently inherit any future cutoff default — so a comparison of values cannot be the regression test, and this report does not pretend otherwise.

## Fix

`plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h:18`:

```cpp
    float resonance { Default::filterResonance };
```

One line, one token. No other line changes; the struct's layout, size and the values it constructs are identical.

## Test matrix and the regression test

| Path | Case | Covered by |
| --- | --- | --- |
| normal path | every `float` default in `FilterDescription.h` comes from the spec of its own field (`cutoff`, `resonance`, `gain`, `keytrack`, `veltrack`, `random`) | `descriptionDefaultsNameTheirOwnSpec`, red before the fix |
| sibling type | same rule for `EQDescription.h` (`bandwidth`, `frequency`, `gain`, `vel2frequency`, `vel2gain`) | same slot; it passes before and after, which is the point: the rule does not fire on correct headers |
| exhaustion / reconfiguration / audio-thread | not applicable: the change is a constant initializer in a POD description struct. No allocation, lock, wait, log or I/O is added or removed, and nothing runs on the audio thread that did not run there before | - |
| failure (scan goes silent) | if the regex stops matching a header, the slot fails on "no default initializer seen for <field>" instead of passing vacuously | the per-field `QVERIFY2` before the spec check |
| supported-platform build | Qt 5.15 / Qt 6 / MSVC: `QFile`, `QHash`, `QRegularExpression`, `QStringList`, `QString::endsWith(QString, Qt::CaseSensitivity)` are all Qt 5.0-era API. The path is built from a compile-time `ZENE_SOURCE_DIR`, no POSIX assumption | `tests/CMakeLists.txt` |

`tests/src/plugins/SfzFilterEqDescriptionTest.cpp` gained two slots (the file already covers the filter and EQ descriptions; cluster new-p21-156 put it in the same place):

- `descriptionDefaultsNameTheirOwnSpec` — the detector. It reads the two description headers through `ZENE_SOURCE_DIR`, extracts every `float <field> { Default::<spec> };` initializer, first requires that each declared field was actually seen (so a scan that stopped matching fails instead of passing), then requires `<spec>` to end with `<field>` (case-insensitive). Before the fix it fails with `"/plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h: resonance defaults from Default::filterCutoff"`. It also covers the six other filter defaults and the five EQ defaults, so the same copy-paste on any of them fails the test.
- `filterDescriptionResonanceDefaultIsTheResonanceValue` — records the value contract (`description.resonance == static_cast<float>(Default::filterResonance)`, `description.cutoff == static_cast<float>(Default::filterCutoff)`). It passes in both states because both specs are `0.0f`; it is there to prove the fix does not move the value, not to catch the bug. Said plainly: it is not the regression test.

Registration: `tests/CMakeLists.txt` now gives `SfzFilterEqDescriptionTest` the `ZENE_SOURCE_DIR` definition (inside its existing `if(LMMS_TEST_NAME STREQUAL ...)` block, the shape `MidiWinMMShortMessageTest` established); `tests/upstream-modifications.txt` gains a `tests/CMakeLists.txt` line for that and its `plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h` line no longer says "unmodified". The test file was already registered in `tests/fork-sources.txt` and `tests/all-sources.txt` by cluster new-p21-156, so no list entry is added for it, and no product file is new.

## Commands and exit codes

Run from the worktree; ctest is run from `build/tests`. Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-160.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (unfixed product code, new test) | `cmake --build build --target SfzFilterEqDescriptionTest -j4` | 0 | build-1-red.log |
| **RED test** | `ctest -R "^SfzFilterEqDescriptionTest$" --output-on-failure` | **8** | test-1-red.log |
| GREEN build (fix + every target that includes the header) | `cmake --build build --target zene SfzFilterEqDescriptionTest FilterPoolTest SfzEQPoolExhaustionTest SfzPlayerTest -j4` | 0 | build-2-green.log |
| **GREEN test** | `ctest -R "^(SfzFilterEqDescriptionTest\|FilterPoolTest\|SfzEQPoolExhaustionTest\|SfzPlayerTest)$" --output-on-failure` | **0** | test-2-green.log |
| GREEN, direct binary | `./SfzFilterEqDescriptionTest` | 0 | test-3-green-direct.log |
| 4b save patch | `git diff -- plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h > .../logs/fix.patch` | 0 | fix.patch |
| 4b revert | `git apply -R .../logs/fix.patch` | 0 | - |
| 4b rebuild reverted | `cmake --build build --target SfzFilterEqDescriptionTest -j4` | 0 | build-3-reverted.log |
| **4b test reverted** | `ctest -R "^SfzFilterEqDescriptionTest$" --output-on-failure` | **8** | test-4-reverted.log |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 | - |
| 4b rebuild restored | `cmake --build build --target SfzFilterEqDescriptionTest zene -j4` | 0 | build-4-restored.log |
| **4b test restored** | `ctest -R "^SfzFilterEqDescriptionTest$" --output-on-failure` | **0** | test-5-restored.log |
| sfizz family build | `cmake --build build --target SfzPlayerTest SfzPlayerRealtimeTest SfizzLeakDetectorTest SfzFilePoolTest SfzEffectBusViewTest SfzDistoBuffersTest SfzSimdHelperAlignmentTest SfzEQPoolExhaustionTest SfzFlexEnvelopeZeroStageTest SfzGateStereoLinkTest SfzCompressorStereoLinkTest SfzSimdGainAVXTest -j4` | 0 | build-5-sfzfamily.log |
| sfizz family tests | `ctest -R "Sfz\|Sfizz" --output-on-failure` | **0** | test-6-sfzfamily.log |
| gates | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gate-1.log |

RED output (`test-1-red.log`, EXIT 8) — the assertion that fails without the fix:

```
FAIL!  : SfzFilterEqDescriptionTest::descriptionDefaultsNameTheirOwnSpec() 'spec.endsWith(field, Qt::CaseInsensitive)' returned FALSE. (/plugins/SfzPlayer/sfizz/src/sfizz/FilterDescription.h: resonance defaults from Default::filterCutoff)
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 9ms
0% tests passed, 1 tests failed out of 1
```

The same slot fails again with the product change reversed (`test-4-reverted.log`, EXIT 8) and passes with it restored (`test-5-restored.log`, EXIT 0). GREEN direct run (`test-3-green-direct.log`, EXIT 0): `descriptionDefaultsNameTheirOwnSpec` PASS, `filterDescriptionResonanceDefaultIsTheResonanceValue` PASS, `Totals: 8 passed, 0 failed`.

Affected family: `100% tests passed out of 14` (`test-6-sfzfamily.log`), including `SfzPlayerTest`, `SfzPlayerRealtimeTest`, `FilterPoolTest` and `SfzEQPoolExhaustionTest`, the consumers of `FilterDescription`. `zene` relinked in `build-2-green.log` and `build-4-restored.log`.

## Gates

`feature_check.py` on the committed-adjacent tree (`gate-1.log`):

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
EXIT=0
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R fix.patch` (EXIT 0, one file, one hunk reverted) → rebuild EXIT 0 → `ctest` EXIT **8** with the message quoted above. `git apply fix.patch` (EXIT 0) → rebuild EXIT 0 → `ctest` EXIT **0**. The first RED run, before the fix existed, is EXIT 8 with the same assertion (`test-1-red.log`).
- **The test is deterministic.** No sleeps, no timing, no threads, no clock. Its inputs are two fixed file paths under the compiled-in `ZENE_SOURCE_DIR` and one fixed regular expression; the header text is the repository's own file. The value slot compares two constants.
- **The fix is at the cause and complete.** Cause: the initializer in the struct, now `Default::filterResonance`. Callers checked — `FilterPool.cpp:54` (`baseResonance = description->resonance`), `Region.cpp:589` (opcode parse), `effects/Filter.cpp:78` (effect filter): all three already used `Default::filterResonance` as the default they hand to `opcode.read`, so they agree with the struct now instead of contradicting it. Siblings checked: `FilterPool.h:50` and `EQDescription.h:16-22` (bandwidth, frequency, gain, vel2frequency, vel2gain) all name their own spec; the new slot asserts that for both headers, so the sibling set is now pinned rather than only inspected. Nothing else in `FilterDescription` changed.
- **No collateral damage.** No limit or check was added or removed. The constructed value is `0.0f` before and after (`Defaults.cpp:100` and `Defaults.cpp:102` both hold `0.0f`, and `Defaults.h:128`'s conversion is the identity for these specs), so old projects, saved SFZ regions, mixer state and rendered audio are unchanged; no file format stores a `FilterDescription`. The only behaviour that changes is which *spec object* the compiler reads the (identical) constant from. `test-6-sfzfamily.log` shows the 14-test sfizz family unchanged.
- **Verdict evidence.** Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE, so the code chain above (`FilterDescription.h:18`, `Defaults.cpp:100`, `Defaults.cpp:102`, `FilterPool.h:50`, `Region.cpp:589`, `effects/Filter.cpp:78`) is the decision record. I did not run a render A/B of a region that omits `filter_resonance`, because the value cannot differ; that is argued from the two spec literals, not measured.

Known gap: the detector is a declaration check, not a signal-level measurement. That is forced by the two specs holding the same default value; the report states it rather than hiding it, and the test's failure mode is exact (the field name and the spec it took).

## Other findings

- None noticed in scope. `EQDescription`, `FilterPool` and the effect filter already used the resonance spec; no second copy-paste of the cutoff default exists in the filter/EQ descriptions (the new slot checks all 11 float defaults across the two headers).
