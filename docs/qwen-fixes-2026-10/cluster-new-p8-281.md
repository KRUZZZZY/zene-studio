FIXED

# Cluster new-p8-281: failed CLAP state restoration was silently treated as success

**Verdict: FIXED (real bug)**

`ClapEffectControls::loadSettings()` (before the change, `plugins/ClapEffect/ClapEffectControls.cpp:99`)
called `HostedPlugin::loadState(...)` and dropped its `bool`, then pulled the parameter models
as though restoration had succeeded. `loadState()` returns `false` when the plug-in has no
`clap.state` extension (`plugins/ClapEffect/ClapHostParams.cpp:337`) and when the plug-in's own
`state.load` refuses the bytes (`ClapHostParams.cpp:356`); the in-tree fixture refuses a bad
magic/short blob (`tests/data/clap-test-plugin/clap-test-gain.c:397-399`). So a project whose
saved `<state>` the plug-in rejects loaded with the plug-in at its default state and no
indication anywhere — the state-borne settings were lost in silence. The host's saved
`<parameters>` fallback (stress-4) still applied, which is preserved.

## The fix

- `plugins/ClapEffect/ClapEffectControls.cpp:99-117` — keep the `loadState()` result; when a
  non-empty `<state>` was refused, report through the project load's error path
  (`Song::collectError`, shown in the load-error report; the LV2 lane's channel since cluster
  new-p17-83, `src/core/lv2/Lv2ControlBase.cpp:257-264`), naming the plug-in by its CLAP id
  (`classInfo().id`, falling back to `className()`). An empty `<state>` carries no bytes, so
  nothing can be lost and nothing is reported (the LV2 rule); an absent `<state>` is untouched.
- `plugins/ClapInstrument/ClapInstrument.cpp:399-417` — the identical sibling
  (`ClapInstrument::loadSettings` dropped `m_plugin.loadState()`'s bool the same way). These
  are the only two product callers of `clap::HostedPlugin::loadState` (verified by searching
  `loadState` in `plugins/ClapEffect` and `plugins/ClapInstrument`).
- Checked the wider family and left it alone: AU already warns inside `loadAuState`
  (`plugins/AuEffect/AuState.cpp:54`), and VST3 warns at its load callers
  (`plugins/Vst3Effect/Vst3EffectControls.cpp:144-148`, `plugins/Vst3Instrument/Vst3Instrument.cpp:501-505`).

No audio-thread code is touched (both `loadSettings` run on the control/GUI thread), no new
command, no undo step, no header change, no format change: documents without `<state>` and
documents whose state loads behave exactly as before.

## Regression tests

- `tests/src/plugins/ClapEffectIntegrationTest.cpp:440` `testFailedStateRestoreIsReportedToTheProjectLoad`
- `tests/src/plugins/ClapInstrumentViewTest.cpp:272` `aFailedStateRestoreIsReportedToTheProjectLoad`

Both drive the real save/load path against the in-tree CLAP fixtures with a precondition
assertion that the fixture refuses the corrupted bytes. Matrix (both):

| Path | Assertion |
| --- | --- |
| Normal: valid `<state>` saved and reloaded | gain restored, `Song::errors()` empty |
| Failure: `<state>` replaced with bytes the plug-in rejects | error reported, names the plug-in id (`org.lmms.test.clap-gain` / `org.lmms.test.clap-instrument`), host `<parameters>` fallback still restores the gain |
| Old document: no `<state>` element | loads as before (fallback), nothing reported |
| Empty `<state></state>` | nothing reported (no bytes to lose) |
| Audio thread / timing | no sleeps, clocks or threads; the only seam is the saved DOM element and `Song::errors()` |

Note on running the effect suite: `ClapEffectIntegrationTest`'s `add_dependencies`
(`tests/CMakeLists.txt:6425`) does not list `clap-test-gain`, so building that target alone
leaves the fixture unbuilt and the suite skips in `initTestCase`. The commands below build
`clap-test-gain` explicitly; see “Other findings”.

## Evidence (commands and EXIT codes, logs in the run's log folder)

RED (tests written before the product change):

```text
cmake --build build --target ClapEffectIntegrationTest ClapInstrumentViewTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?   # EXIT=0
ctest -R 'ClapEffectIntegrationTest|ClapInstrumentViewTest' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?        # EXIT=8 (instrument test FAILs on '!Engine::getSong()->errors().isEmpty()'; effect suite skipped, fixture not yet built)
cmake --build build --target clap-test-gain -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?                                      # EXIT=0
QT_QPA_PLATFORM=offscreen ./ClapEffectIntegrationTest testFailedStateRestoreIsReportedToTheProjectLoad > .../logs/test-3.log 2>&1; echo EXIT=$?  # EXIT=1 (first run: test located <state> as a direct child instead of under <clap>; corrected)
cmake --build build --target ClapEffectIntegrationTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?                           # EXIT=0
QT_QPA_PLATFORM=offscreen ./ClapEffectIntegrationTest testFailedStateRestoreIsReportedToTheProjectLoad > .../logs/test-4.log 2>&1; echo EXIT=$?  # EXIT=1, FAIL '!Engine::getSong()->errors().isEmpty()' returned FALSE
```

GREEN:

```text
cmake --build build --target zene ClapEffectIntegrationTest ClapInstrumentViewTest clap-test-gain -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'ClapEffectIntegrationTest|ClapInstrumentViewTest' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?                          # EXIT=0, 2/2 passed
QT_QPA_PLATFORM=offscreen ./ClapEffectIntegrationTest testFailedStateRestoreIsReportedToTheProjectLoad > .../logs/test-6.log 2>&1; echo EXIT=$?    # EXIT=0, PASS (3 passed, 0 skipped)
QT_QPA_PLATFORM=offscreen ./ClapInstrumentViewTest aFailedStateRestoreIsReportedToTheProjectLoad > .../logs/test-7.log 2>&1; echo EXIT=$?          # EXIT=0, PASS (3 passed, 0 skipped)
```

Reversal proof (step 4b) — product patch out, both tests FAIL; patch in, both PASS:

```text
git diff -- plugins/ClapEffect/ClapEffectControls.cpp plugins/ClapInstrument/ClapInstrument.cpp > .../logs/fix.patch; echo DIFF_EXIT=$?   # DIFF_EXIT=0
git apply -R .../logs/fix.patch; echo REVERSE_APPLY_EXIT=$?                                                                                # REVERSE_APPLY_EXIT=0
cmake --build build --target zene ClapEffectIntegrationTest ClapInstrumentViewTest clap-test-gain -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'ClapEffectIntegrationTest|ClapInstrumentViewTest' --output-on-failure > .../logs/test-8.log 2>&1; echo EXIT=$?                          # EXIT=8, 0/2 passed (both new tests FAIL on the errors assertion)
git apply .../logs/fix.patch; echo APPLY_EXIT=$?                                                                                                   # APPLY_EXIT=0
cmake --build build --target zene ClapEffectIntegrationTest ClapInstrumentViewTest clap-test-gain -j4 > .../logs/build-6.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
ctest -R 'ClapEffectIntegrationTest|ClapInstrumentViewTest' --output-on-failure > .../logs/test-9.log 2>&1; echo EXIT=$?                          # EXIT=0, 2/2 passed
```

Family and gates:

```text
cmake --build build --target ClapBusMapTest ClapNoteQueueTest ClapHostTest ClapLoaderErrorTest ClapTestInstrumentUnitTest -j4 > .../logs/build-7.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'Clap' --output-on-failure > .../logs/test-10.log 2>&1; echo EXIT=$?                                                                                         # EXIT=0, 9/9 passed
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-281 > .../logs/gates-1.log 2>&1; echo EXIT=$?  # EXIT=0, RESULT: PASS (8/8 gates PASS)
```

## Self-check

1. **Does the regression test FAIL with the product change reverted and PASS with it?**
   Yes — `.../logs/test-8.log` EXIT=8 with both new tests failing on
   `'!Engine::getSong()->errors().isEmpty()' returned FALSE`, and `.../logs/test-9.log`
   EXIT=0 after `git apply` (commands above).
2. **Is the test deterministic?** Yes. Fixed DOM elements and fixed corrupted byte strings
   are fed to the real `saveSettings`/`loadSettings`; assertions read `Song::errors()` and the
   gain model. No clock, sleep, timer, thread or filesystem timing. The poll timers in the
   hosts pull from the same host snapshot the fallback writes, so they cannot change the
   asserted values.
3. **Is the fix at the cause and complete?** Yes. The cause is the dropped `bool` at the two
   `loadState` call sites — the only two product callers, both fixed identically. `loadState`
   itself is unchanged, so its other contract (mirror values on success, `ClapHostParams.cpp:358-360`)
   is intact. No header changed, so no dependent-target rebuild beyond the two plug-in modules
   and the tests (all rebuilt in `build-4/5/6.log`).
4. **Any collateral damage?** No. Absent `<state>` (old documents) and empty `<state>`
   (no bytes) are not reported and load as before — asserted in both tests. A rejected state
   still gets the stress-4 `<parameters>` fallback and the models are pulled from it, exactly
   as before; only the silence is gone. No limit was added. The 9/9 CLAP family passes.
5. **ALREADY-FIXED / FALSE-POSITIVE?** Not applicable — verdict FIXED. Before the change,
   `ClapEffectControls.cpp:99` discarded the result and no report existed on this path
   (the RED runs above prove it).

## Other findings

- `tests/CMakeLists.txt:6425`: `add_dependencies(ClapEffectIntegrationTest clapeffect
  clap-test-broken-no-symbol)` omits `clap-test-gain`, although the test's
  `CLAP_TEST_PLUGIN_PATH` is `$<TARGET_FILE:clap-test-gain>` (`:6421`). Building the test
  target alone therefore skips the whole suite in `initTestCase` (seen in `test-1.log`/
  `test-2.log`). Not fixed here (outside this finding's scope); the commands above build the
  fixture explicitly.
- VST3's equivalent failure is reported only to stderr (`qWarning`,
  `Vst3EffectControls.cpp:147`, `Vst3Instrument.cpp:504`), not through `Song::collectError`.
  Pre-existing and outside this CLAP finding; noted for a future lane.
