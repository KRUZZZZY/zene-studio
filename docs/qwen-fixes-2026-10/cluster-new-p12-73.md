FIXED

# Cluster new-p12-73: `DspEffectLibrary::Chain` cannot instantiate

**Verdict: FIXED** (the finding is REAL). All logs named below are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-73.r1/logs`.

## What was wrong

The finding is reproducible exactly as written. A translation unit that only includes the
header and instantiates the chain

```cpp
lmms::DspEffectLibrary::Chain<lmms::DspEffectLibrary::Distortion> chain{Distortion{0.5f, 1.0f}};
```

fails with `error: no type named 'sample_t' in 'class lmms::DspEffectLibrary::Distortion'`
at [include/DspEffectLibrary.h:178](../../include/DspEffectLibrary.h) (`probe-1.log`,
EXIT=1). Two defects sit on the same contract, and both have to go for the chain to be
usable:

1. **The sample-type alias.** `Chain` declared `using sample_t = typename FX0::sample_t;`.
   No effect in the header (nor `MonoBase`/`StereoBase`, nor the adaptors) declares a
   nested `sample_t`; the library's sample type is `lmms::sample_t`
   ([include/LmmsTypes.h:39](../../include/LmmsTypes.h)). It is now
   `using sample_t = lmms::sample_t;` at
   [include/DspEffectLibrary.h:185](../../include/DspEffectLibrary.h).
2. **The buffer entry point.** `MonoBase::process` / `StereoBase::process` were declared
   `static` but call `T::nextSample(...)`, which is an instance member: no effect in this
   header can compile through them. After fixing only the alias, the build still failed
   with `error: cannot call member function ... without object` (`build-3.log`, EXIT=2).
   Both entry points are now non-static and reach the effect through the CRTP type
   (`static_cast<T *>(this)`) at
   [include/DspEffectLibrary.h:46](../../include/DspEffectLibrary.h) and
   [include/DspEffectLibrary.h:61](../../include/DspEffectLibrary.h), which is what
   `Chain::process` ([include/DspEffectLibrary.h:192](../../include/DspEffectLibrary.h))
   calls.

## Evidence

- [include/DspEffectLibrary.h:185](../../include/DspEffectLibrary.h) — the chain's sample
  type is the library's.
- [include/DspEffectLibrary.h:46](../../include/DspEffectLibrary.h),
  [include/DspEffectLibrary.h:61](../../include/DspEffectLibrary.h) — the mono and stereo
  buffer entry points call `nextSample` on the object.
- [tests/src/plugins/PluginPortsMigrationTest.cpp:1127](../../tests/src/plugins/PluginPortsMigrationTest.cpp)
  and
  [tests/src/plugins/PluginPortsMigrationTest.cpp:1690](../../tests/src/plugins/PluginPortsMigrationTest.cpp)
  — `dspEffectChainComposesProvidedMonoEffects`: `Chain<FoldbackDistortion, Distortion>`
  over a four-frame `sample_t*` buffer, compared frame by frame with the same two effects
  applied one sample at a time; it also asserts `Chain<Distortion>::sample_t` is
  `lmms::sample_t`.
- [tests/src/plugins/PluginPortsMigrationTest.cpp:1128](../../tests/src/plugins/PluginPortsMigrationTest.cpp)
  and
  [tests/src/plugins/PluginPortsMigrationTest.cpp:1718](../../tests/src/plugins/PluginPortsMigrationTest.cpp)
  — `dspEffectChainAppliesItsDefaultBypassTail`: the finding's own `Chain<Distortion>`
  (second effect defaulting to `Distortion::bypassType`) and `Chain<StereoEnhancer>` on a
  `SampleFrame`, both compared against the effect alone.
- [tests/upstream-modifications.txt:6272](../../tests/upstream-modifications.txt) — the
  ledger entry for the inherited header.

The assertions are not vacuous: `probe-2.log` prints the same inputs through the chain and
through the first effect only (`in=0.25000 foldbackOnly=0.50000 chain=0.61765`,
`in=-0.50000 foldbackOnly=-1.00000 chain=-1.50000`,
`in=0.12500 foldbackOnly=0.25000 chain=0.19565`,
`in=0.75000 foldbackOnly=1.50000 chain=1.86585`), so a chain that dropped its second effect
cannot match the expectation.

## Callers and siblings checked

- `DspEffectLibrary::Chain` had no instantiation anywhere in the product, plugin or test
  trees before this fix (`DspEffectLibrary::Chain` has no match outside the header's own
  comment block), so nothing else had to be updated; the regression is the first user.
- Siblings that share the changed code: `MonoToStereoAdaptor`, `StereoToMonoAdaptor`,
  `MonoBypass`, `StereoBypass`, `FastBassBoost`, `DistortionBase`/`Distortion`/
  `FoldbackDistortion` and `StereoEnhancer` all declare a non-static `nextSample` that the
  CRTP call reaches. The stereo test drives `MonoToStereoAdaptor`-free
  `Chain<StereoEnhancer>` and the mono test drives `FoldbackDistortion` + `Distortion`;
  `Chain<Distortion>` covers the default `FX0::bypassType` tail.
- Every target that includes the header was rebuilt: the `bassbooster`, `kicker`, `lb302`
  and `stereoenhancer` plugin modules, the `partc_ref_*` reference builds
  (`build-4.log`), and `zene` + `DeviceDspTest` (`build-7.log`, EXIT=0).
- Per-sample behaviour: the affected effects are used through `nextSample` everywhere in
  the tree (BassBooster, Kicker, Lb302, StereoEnhancer, DeviceDspTest,
  PluginPortsMigrationTest); none of those call sites changes.

## Commands and exit codes

Build and test commands were run in the worktree; `ctest` and the test binary were run from
`build/tests`.

| Run | Command | Exit | Result |
| --- | --- | ---: | --- |
| Reproduce, header only | `/usr/bin/c++ -std=c++20 -fsyntax-only -DLMMS_STATIC_DEFINE -I<worktree> -I<worktree>/include -I<worktree>/build -I<worktree>/build/include -isystem /usr/include/qt6 -isystem /usr/include/qt6/QtCore -isystem /usr/lib/qt6/mkspecs/linux-g++ probe.cpp > logs/probe-1.log 2>&1` | 1 | `no type named 'sample_t' in 'class lmms::DspEffectLibrary::Distortion'` at `include/DspEffectLibrary.h:178` |
| Baseline target build (before the test) | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 | Target built unchanged |
| RED (test added, product untouched) | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-2.log 2>&1; echo EXIT=$?` | 2 | Same alias error at `include/DspEffectLibrary.h:178` |
| Alias-only fix | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-3.log 2>&1; echo EXIT=$?` | 2 | `cannot call member function ... without object` — the second half is load-bearing |
| GREEN build | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-4.log 2>&1; echo EXIT=$?` | 0 | Test target linked |
| GREEN focused run | `cd build/tests && ./PluginPortsMigrationTest dspEffectChainComposesProvidedMonoEffects dspEffectChainAppliesItsDefaultBypassTail > logs/test-direct-1.log 2>&1; echo EXIT=$?` | 0 | `Totals: 4 passed, 0 failed` |
| Capture product patch | `git diff -- include/DspEffectLibrary.h > logs/fix.patch; echo EXIT=$?` | 0 | 48-line patch |
| Reverse product patch | `git apply -R logs/fix.patch; echo EXIT=$?` | 0 | Header back to the base |
| Revert-proof build | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-5.log 2>&1; echo EXIT=$?` | 2 | Alias error again; no binary produced |
| Revert-proof run | `cd build/tests && rm -f PluginPortsMigrationTest && ./PluginPortsMigrationTest dspEffectChainComposesProvidedMonoEffects dspEffectChainAppliesItsDefaultBypassTail > logs/test-2.log 2>&1; echo EXIT=$?` | 127 | No binary to run; the stale fixed binary was deleted first so it could not mask the failure |
| Restore product patch | `git apply logs/fix.patch; echo EXIT=$?` | 0 | Fix back |
| Rebuild | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-6.log 2>&1; echo EXIT=$?` | 0 | Linked |
| Run | `cd build/tests && ./PluginPortsMigrationTest dspEffectChainComposesProvidedMonoEffects dspEffectChainAppliesItsDefaultBypassTail > logs/test-3.log 2>&1; echo EXIT=$?` | 0 | `Totals: 4 passed, 0 failed` |
| Other header consumers | `cmake --build build --target zene DeviceDspTest -j 4 > logs/build-7.log 2>&1; echo EXIT=$?` | 0 | `zene` and `DeviceDspTest` rebuilt |
| Device DSP family | `cd build/tests && ctest -R '^DeviceDspTest$' --output-on-failure > logs/test-4.log 2>&1; echo EXIT=$?` | 0 | 1/1 passed |
| Big family, with fix | `cd build/tests && ctest -R '^PluginPortsMigrationTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | 8 | 4 pre-existing failures, see below |
| Full binary, with fix | `cd build/tests && ./PluginPortsMigrationTest -o logs/qt-results-green2.txt,txt > /dev/null 2>&1; echo EXIT=$?` | 4 | `Totals: 101 passed, 4 failed, 2 skipped` |
| Capture test patch | `git diff -- tests/src/plugins/PluginPortsMigrationTest.cpp > logs/test.patch; echo EXIT=$?` | 0 | 79-line patch |
| Revert both files | `git apply -R logs/fix.patch; git apply -R logs/test.patch; echo EXIT=$?` | 0 | Pristine product and test |
| Baseline build | `cmake --build build --target PluginPortsMigrationTest -j 4 > logs/build-8-baseline.log 2>&1; echo EXIT=$?` | 0 | Base tree builds |
| Baseline suite | `cd build/tests && ./PluginPortsMigrationTest -o logs/qt-results-baseline.txt,txt > /dev/null 2>&1; echo EXIT=$?` | 4 | `Totals: 99 passed, 4 failed, 2 skipped` — the same four |
| Restore both | `git apply logs/fix.patch; git apply logs/test.patch; echo EXIT=$?` | 0, 0 | Working tree back to the fix |
| Final rebuild | `cmake --build build --target PluginPortsMigrationTest DeviceDspTest -j 4 > logs/build-9.log 2>&1; echo EXIT=$?` | 0 | Both targets linked |
| Final focused run | `cd build/tests && ./PluginPortsMigrationTest dspEffectChainComposesProvidedMonoEffects dspEffectChainAppliesItsDefaultBypassTail > logs/test-6.log 2>&1; echo EXIT=$?` | 0 | `Totals: 4 passed, 0 failed` |
| Gates | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1; echo EXIT=$?` | 0 | Every row PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length |
| Gates again, with this report present | the same command `> logs/gate-2.log 2>&1; echo EXIT=$?` | 0 | Same eight rows PASS (4 changed files) |

## Pre-existing failures in the same ctest binary

Four slots fail on this machine before and after the change, for missing fixtures, not for
this defect:

- `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`,
  `slice8PluginsAreLiveAndExact` — the STK Mallets instrument cannot open
  `.../zene-studio-program/thirdparty/stk-rawwaves/*.raw`; that directory does not exist on
  this box (`ls` output: `No such file or directory`).
- `nonRealtimeLadspaEffectsAreInvalid` — the SWH Decimator fixture is not among
  `build/tests/ladspa-fixtures` (only `partial_init_failure.so`).

Baseline without the change: 99 passed / 4 failed (`qt-results-baseline.txt`). With the
change: 101 passed / 4 failed (`qt-results-green2.txt`). The two extra passes are the new
regression, and the failure list is identical.

## Self-check

- **The regression test fails with the product change reverted and passes with it (exit
  codes).** Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=2 with the
  reported alias error at `include/DspEffectLibrary.h:178`, run EXIT=127 because the
  reverted source cannot produce the binary (the stale binary was deleted so it could not
  pass in its place). Restored: `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, run
  EXIT=0 with `Totals: 4 passed`. The defect is a compile error, so the RED run is a build
  failure by construction.
- **The test is deterministic.** No wall-clock time, sleeps, threads or ordering races: the
  test feeds four fixed sample values and one fixed `SampleFrame` through the stack and
  compares them with the same effects applied one sample at a time. Its RED assertion is
  the compiler's, which is deterministic.
- **The fix is at the cause and complete.** Both halves of the broken contract are fixed
  (alias, buffer entry point), every sibling effect/adaptor in the header was checked
  against the CRTP call, and every target that includes the header was rebuilt
  (`build-4.log`, `build-7.log`). A chain of any provided effect now instantiates and
  processes; `Chain` had no other caller to update.
- **No collateral damage.** Old projects and saved data are untouched: the change is
  header-only template code with no serialisation, undo or command surface. The full
  `PluginPortsMigrationTest` suite reports the same four pre-existing environment failures
  with and without the change (99/4 baseline vs 101/4 with the fix), and `DeviceDspTest`,
  which also includes the header, passes (`test-4.log`, EXIT=0). No limit or check was
  added. The per-sample DSP arithmetic of every effect is unchanged; only the buffer entry
  points that used to be uncompilable now run.
- **Realtime.** `MonoBase::process`/`StereoBase::process` are the per-frame loops that
  effects run on the audio path. The change replaces `T::nextSample(x)` with
  `static_cast<T *>(this)->nextSample(x)` — the same call, an extra pointer cast that
  compiles away. Nothing allocates, frees, locks, waits, logs or emits a signal, and no
  buffer is sized or copied. `Chain::process` only calls those two loops.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable; the verdict is FIXED and the
  REAL evidence is `probe-1.log` (EXIT=1) and `build-2.log` (EXIT=2), both showing the
  reported error at `include/DspEffectLibrary.h:178`.

## Other findings

- The comment block above `Chain`
  ([include/DspEffectLibrary.h:160-175](../../include/DspEffectLibrary.h)) still documents a
  `DspEffectLib` namespace and effects such as `bassBoost<>` that do not exist in this
  header. Documentation only; not changed here.
- `MonoToStereoAdaptor::setGain` calls `leftFX().setGain(gain)` unconditionally, so the
  adaptor cannot wrap an effect that has no `setGain`. Not part of this finding.
