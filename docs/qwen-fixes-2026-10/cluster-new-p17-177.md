FIXED

# Cluster new-p17-177: Stereo Matrix reports one control despite having four

## Finding

`plugins/StereoMatrix/StereoMatrixControls.h:51-54` returned `1` from
`controlCount()` while the same class declares four `FloatModel` controls
(`StereoMatrixControls.h:69-72`: `m_llModel`, `m_lrModel`, `m_rlModel`,
`m_rrModel`), the four knobs `StereoMatrixControlDialog` shows. It now returns
`4`.

The intended contract is "the number of control models": the base class
declares it as the count of an effect's controls (`include/EffectControls.h:59`),
and its implementations derive it from their models - `include/ParameterControls.h:55`
returns `m_parameters.size()`, `plugins/AuEffect/AuEffectControls.h:56` returns
`m_params.models().size()`, `include/Lv2Proc.h:188` returns
`LinkedModelGroup::modelNum()`. The stereo siblings follow it: `AmplifierControls.h:54`
returns 4 for four models, `BassBoosterControls.h:51-54` returns 3 for three,
`StereoEnhancerControls.h:51-54` returns 1 for one. Stereo Matrix was the
outlier. The fix matches the accepted precedent for the same defect class,
cluster new-p12-89 (`docs/qwen-fixes-2026-10/cluster-new-p12-89.md`: an effect
returned 4 for 15 models and was corrected to 15).

Callers: the only product reader of `EffectControls::controlCount()` is
`src/gui/EffectView.cpp:82`, `if( effect()->controls()->controlCount() > 0 )`.
It is a visibility predicate, so it stays true (`4 > 0`) and the "Controls"
button and dialog are unchanged. No generic product listing uses the value:
`controlEffectParameters()` (`src/core/ControlDeviceSupport.cpp:329-344`), the
device-card / `plugin.param_get` enumeration, walks child `AutomatableModel`s,
not this count. `Lv2ControlBase::controlCount()` / `LadspaBase::controlCountOf()`
are unrelated types. The regression therefore pins the public API value against
the models every generic reader sees.

## Test matrix

| Path | What the test does | Result |
|---|---|---|
| Normal | Constructs the real `StereoMatrixEffect` and its controls; counts the named `AutomatableModel` children the controls own (4) and requires `controlCount()` to equal that | passes with the fix |
| Failure | Same assertion with the pre-fix value: actual `1`, expected `4` | RED, exit 8 |
| Exhaustion | Not applicable: no resource, queue, pool or count cap exists; the value is a plain `int` returned from a header override | - |
| Reconfiguration | Not applicable: the count is static; no sample-rate, device or view state feeds it. The dialog and the generic listing were read to confirm they do not recompute it | - |
| Audio thread | Not applicable: not on `processImpl`/`playImpl`/render paths; no allocation, lock, wait, signal or log added (a constant) | - |
| Platforms | The plugin sources are compiled into the test binary (the `DelayControlsTest` pattern), so the test does not load a plugin module and needs no Windows/macOS skip; it uses only C++20 and Qt 5.15-compatible API (`QList`, `QStringLiteral`, `std::make_unique`) | builds here; no Qt-6-only API |

## Changes

- `plugins/StereoMatrix/StereoMatrixControls.h:51-54` - `controlCount()` returns `4`, the count of the four control models.
- `tests/src/plugins/StereoMatrixControlsTest.cpp` (new) - compiled with the real plugin sources; two slots: the count equals the controls' four named models; the generic `controlEffectParameters` listing exposes the four matrix gains and the count covers them.
- `tests/CMakeLists.txt` - `StereoMatrixControlsTest` target (plugin sources compiled in, `lmmsobjs`, offscreen).
- `tests/upstream-modifications.txt:836` - the inherited header change and its regression, as required.
- `tests/all-sources.txt` - the new test file in the whole-tree manifest.

## Evidence and exact commands

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-177.r1/logs`.
Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-177`.

| Log | Exact command (from the worktree) | Exit | Result |
|---|---|---:|---|
| `test-2.log` | `cd build/tests && ctest -R '^StereoMatrixControlsTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` (before the fix) | 8 | RED: `Actual (controls->controlCount()): 1`, `Expected (... owned.size() ): 4` and `... listed.size() ): 4`; 2 passed, 2 failed |
| `build-3.log` | `cmake --build build --target StereoMatrixControlsTest -j 4 > .../logs/build-3.log 2>&1; echo BUILD_EXIT=$? >> ...` | 0 | built the new test |
| `build-4.log` | `cmake --build build --target StereoMatrixControlsTest stereomatrix zene -j 4 > .../logs/build-4.log 2>&1; echo BUILD_EXIT=$? >> ...` (after the fix) | 0 | rebuilt the test, the `stereomatrix` module and `zene` |
| `test-3.log` | `cd build/tests && ctest -R '^StereoMatrixControlsTest$' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` (after the fix) | 0 | GREEN: `100% tests passed out of 1` |
| `reverse.log` | `git diff -- plugins/StereoMatrix/StereoMatrixControls.h > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo REVERSE_EXIT=$?` | 0 | `REVERSE_EXIT=0`; header back to `return( 1 )` |
| `build-5.log` | `cmake --build build --target StereoMatrixControlsTest stereomatrix -j 4 > .../logs/build-5.log 2>&1; echo BUILD_EXIT=$? >> ...` | 0 | rebuilt without the product change |
| `test-4.log` | `cd build/tests && ctest -R '^StereoMatrixControlsTest$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | 8 | RED again: `Actual ...: 1`, `Expected ...: 4`, 0% passed |
| `restore.log` | `git apply .../logs/fix.patch; echo RESTORE_EXIT=$?` | 0 | `RESTORE_EXIT=0`; header back to `return( 4 )` |
| `build-6.log` | `cmake --build build --target StereoMatrixControlsTest stereomatrix zene -j 4 > .../logs/build-6.log 2>&1; echo BUILD_EXIT=$? >> ...` | 0 | rebuilt the test, module and `zene` |
| `test-5.log` | `cd build/tests && ctest -R '^StereoMatrixControlsTest$' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?` | 0 | GREEN again: `100% tests passed out of 1` |
| `build-7.log` | `cmake --build build --target PluginPortsMigrationTest -j 4 > .../logs/build-7.log 2>&1; echo BUILD_EXIT=$? >> ...` | 0 | built the migration test that loads `libstereomatrix.so` |
| `test-8.log` | `cd build/tests && QT_QPA_PLATFORM=offscreen ./PluginPortsMigrationTest migratedPluginsPreserveBehaviour > .../logs/test-8.log 2>&1; echo TEST_EXIT=$? >> ...` | 0 | the slot that renders every migrated effect (Stereo Matrix included) passes: 3 passed, 0 failed |
| `test-7.log` | `cd build/tests && ctest -R 'StereoMatrix\|PluginPortsMigrationTest' --output-on-failure > .../logs/test-7.log 2>&1; echo TEST_EXIT=$? >> ...` | 8 | `StereoMatrixControlsTest` passed; `PluginPortsMigrationTest` has 4 failures in other plugins (see Other findings), 99 passed |

The first build attempt (`build-1.log`) failed with `make: *** No rule to make
target 'StereoMatrixControlsTest'` because the target needed a configure; the
wrapper's `; echo` hid that status. I re-ran the generated check
(`cmake --build build --target cmake_check_build_system`, `build-2.log`, exit 0,
`-- Build files have been written`), then built. Likewise `test-1.log` reports
`No tests were found!!!` before registration; zero tests were never treated as
evidence.

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-2.log 2>&1; echo GATE_EXIT=$? >> ...`

```
feature-check kads-new-p17-177 (base 005dcb217, 5 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATE_EXIT=0
```

`gate-1.log` (exit 1) is the same check before the new test file was staged:
`git ls-files` did not derive it, so `all-sources-reproduce` saw an extra
manifest line. Staging the test file (`git add tests/src/plugins/StereoMatrixControlsTest.cpp`)
made the recipe derive it; `gate-2.log` is the passing run.

## Self-check

- **Regression test fails with the product change reverted, passes with it:**
  yes. Without the fix, `test-2.log` exit 8 and `test-4.log` exit 8 (reverse
  patch, rebuilt), both with `Actual ...: 1`, `Expected ...: 4`. With it,
  `test-3.log` and `test-5.log` exit 0. The reverse/restore commands and their
  `REVERSE_EXIT=0` / `RESTORE_EXIT=0` are in `reverse.log` and `restore.log`.
- **Deterministic:** the test constructs a real `StereoMatrixEffect` and reads
  QObject children; no clock, sleep, timer, thread, random value or ordering
  dependency. The only seam is the public object under test.
- **Cause and complete:** the wrong literal was corrected at its declaration;
  every product caller was searched (`controlCount` across `src/`, `include/`,
  `plugins/`): only `src/gui/EffectView.cpp:82` (`> 0`, unchanged) and the
  unrelated LADSPA/LV2 types. Siblings compared: `AmplifierControls.h:54` (4/4),
  `BassBoosterControls.h:51-54` (3/3), `StereoEnhancerControls.h:51-54` (1/1);
  Stereo Matrix is now 4/4. The dialog uses the four models directly.
- **No collateral damage:** `controlCount()` is not serialized; `saveSettings` /
  `loadSettings` (`StereoMatrixControls.cpp:66-79`) still read and write the same
  `l-l`, `l-r`, `r-l`, `r-r` model values, so old projects load exactly as
  before. No limit or check was added. The module was rebuilt
  (`build-4.log`, `build-6.log`) and the migration slot that renders Stereo
  Matrix passes (`test-8.log`).
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable, the verdict is
  FIXED. The pre-fix value is shown by the RED runs and the reference copy
  `tests/reference/StereoMatrix/StereoMatrixControls.h` (diff against the
  plugin was empty before this change).

## Other findings

- `PluginPortsMigrationTest` has four pre-existing environment failures in this
  build, all in other plugins: `malletsVoiceLimitIsEnforcedPerInstrument`,
  `malletsVoiceLimitSurvivesDeviceChange`, `nonRealtimeLadspaEffectsAreInvalid`
  ("SWH Decimator test fixture was not loaded") and
  `slice8PluginsAreLiveAndExact` ("malletsstk rendered silence") - `test-7.log`.
  Earlier reports record the same set as pre-existing
  (`docs/qwen-fixes-2026-10/cluster-new-p10-162.md:38`,
  `cluster-new-p12-104-port.md:107`). The Stereo Matrix slot in the same binary
  passes (`test-8.log`). Not touched here.
- `DelayControlsTest` is registered in this build tree but its executable was
  not built (`test-6.log`: `Not Run`); unrelated to this fix.
