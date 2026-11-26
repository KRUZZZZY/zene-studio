FIXED

# Cluster new-p12-345: a plug-in's parameter output event could publish a NaN

`HostedPlugin::Impl::outEventsTryPush` stored a `CLAP_EVENT_PARAM_VALUE` the plug-in pushed through
`clap_process.out_events` into the parameter slot verbatim. It now goes through `sanitizedValue()` against
that parameter's descriptor, like the other ways into a slot. A NaN or an out-of-range report can no longer
sit in the slot the GUI, the gesture record and `<parameters>` saving read.

The finding's "the next process call can send it back to the plug-in" does not hold on this base:
`outEventsTryPush` deliberately does not bump the slot's revision, and `setParamPlain` is the only writer that
does (`ClapHostParams.cpp:245`), so `process()` (`ClapHost.cpp:379-390`) skips an unchanged revision. The
store itself is the defect and the loop below shows it: after one process block the slot held `nan`.

## File evidence (before the fix)

- `plugins/ClapEffect/ClapHostInternals.h:78-88`: `sanitizedValue()` is documented as the gate for "a value on
  its way into a parameter slot, from either boundary (the caller and the plug-in's own reported value)",
  because `std::clamp` does not sanitize NaN.
- `plugins/ClapEffect/ClapHostInternals.h:542-545` (historical line 496): `outEventsTryPush` called
  `self->paramSlots[index].value.store(value->value, ...)` - the plug-in's reported double, unsanitized.
  The other three writers all sanitize: `scanParams` (`ClapHostParams.cpp:143`), `setParamPlain`
  (`ClapHostParams.cpp:241`), `mirrorParamValues` (`ClapHostInternals.h:469-471`).
- Consumers of that slot: `paramPlain` (`ClapHostParams.cpp:197-202`, read by the GUI and written into
  `<parameters>` by `ClapParamModelList::saveValues`, `plugins/ClapEffect/ClapParameter.cpp:182`),
  `paramNormalized` (`ClapHostParams.cpp:215-220`, `normalize()` of a NaN is a NaN float) and the gesture
  record (`markGesture`, `ClapHostInternals.h:514-524`).

## The fix

`plugins/ClapEffect/ClapHostInternals.h:545-551`: the output-event branch stores
`sanitizedValue(self->params[index], value->value)`. In-range finite values are unchanged; a non-finite value
falls back to the descriptor's default, an out-of-range one is clamped - the same rule the read-back already
applied. `sanitizedValue` is `std::isfinite` + `std::clamp` on the value: no allocation, no lock, no logging,
so the audio thread (the same callback runs from `process()`) stays real-time safe. `params` and `paramSlots`
are rebuilt only on the main thread while deactivated, which the callback's existing `indexOfParam` walk
already relied on.

Siblings checked: all four writes into `paramSlots[].value` (`value.store` at `ClapHostInternals.h:470,549`
and `ClapHostParams.cpp:145,244`); the other path into the same callback is the host's own flush
(`ClapHostParams.cpp:377`), which uses this same `outEventsTryPush`. No command, snapshot or undo path is
touched; the fix is one atomic store, as before.

## Regression test

`tests/src/plugins/ClapHostTest.cpp:1355-1402`, case `testAParamValueThePluginReportsIsSanitized`. It loads the
in-tree `clap-test-gain` fixture, prepares it, and drives `process()` with the fixture's existing
`CLAP_TEST_GESTURE` script (`tests/data/clap-test-plugin/clap-test-gesture.h:60-86`), which pushes a
`CLAP_EVENT_PARAM_VALUE` for the token named: `1 0.25` (normal path, stored exactly), `2 nan` (non-finite,
must fall back to the descriptor default), `3 5` and `4 -1e6` (out of range, clamped to max and min). The value
is read immediately after `process()` - a `serviceMainThread()` in between would re-read the plug-in's values
through `mirrorParamValues` and mask the defect. No timing, sleeps, threads or injected wall clock: the fixture
is scripted by an environment variable and the test is synchronous. `cleanup()` also clears the switch now.

### Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | finite, in-range report stored verbatim | new case, first assertion |
| failure | NaN report -> default; `5` -> max; `-1e6` -> min | new case |
| exhaustion | the callback has no queue and no capacity: one slot write per event, always returns true; the fixture pushes one event per block | code inspection, no new branch |
| reconfiguration | `prepare()` re-sizes the slots and `paramEvents`; rescans and read-back | existing `testParameterRescansRereadTheList`, `testARescanKeepsAHostValueNotYetDelivered` (both pass) |
| audio thread | sanitizer is scalar comparison + clamp, no alloc/lock/log; callback already ran on the audio thread | inspection + the gate table |
| platforms | standard C++20 in the header (no Qt, no platform API); the test uses QtTest and `qputenv`, already used in this file | gate table |

## Commands and exit codes

All commands ran in this worktree on 2026-11-26. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-345.r1/logs/`. Build and gate commands ran from the
worktree root, tests from `build/tests`.

| Step | Exact command | EXIT |
| --- | --- | --- |
| build, test added, no fix yet | `cmake --build build --target ClapHostTest -j4 > LOGS/build-1.log 2>&1` | 0 |
| RED, original code | `ctest -R '^ClapHostTest$' --output-on-failure > LOGS/test-1-red.log 2>&1` | 8 |
| build, with the fix (every target that includes the header) | `cmake --build build --target zene clapeffect clapinstrument ClapHostTest ClapEffectIntegrationTest ClapNoteQueueTest ClapInstrumentViewTest ClapLoaderErrorTest ClapBusMapTest PluginGestureUndoTest PluginParamGestureTest -j4 > LOGS/build-2.log 2>&1` | 0 |
| GREEN, family | `ctest -R 'ClapHostTest\|ClapEffectIntegrationTest\|ClapNoteQueueTest\|ClapInstrumentViewTest\|ClapLoaderErrorTest\|ClapBusMapTest\|PluginGestureUndoTest\|PluginParamGestureTest' --output-on-failure > LOGS/test-2-green.log 2>&1` | 0 (8/8 passed) |
| GREEN, the case alone | `./ClapHostTest testAParamValueThePluginReportsIsSanitized > LOGS/test-3-green-single.log 2>&1` | 0 (3 passed) |
| 4b: capture and remove the product hunk | `git diff -- plugins/ClapEffect/ClapHostInternals.h > LOGS/fix.patch` | 0 |
| 4b: remove | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild without the fix | `cmake --build build --target ClapHostTest -j4 > LOGS/build-3-reverted.log 2>&1` | 0 |
| 4b: RED again | `./ClapHostTest testAParamValueThePluginReportsIsSanitized > LOGS/test-4-red-reverted.log 2>&1` | 1 |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild with the fix | `cmake --build build --target zene clapeffect clapinstrument ClapHostTest ClapEffectIntegrationTest ClapNoteQueueTest ClapInstrumentViewTest ClapLoaderErrorTest ClapBusMapTest PluginGestureUndoTest PluginParamGestureTest -j4 > LOGS/build-4-restored.log 2>&1` | 0 |
| 4b: GREEN again | `./ClapHostTest testAParamValueThePluginReportsIsSanitized > LOGS/test-5-green-restored.log 2>&1` | 0 |
| 4b: family again | `ctest -R 'ClapHostTest\|ClapEffectIntegrationTest\|ClapNoteQueueTest\|ClapInstrumentViewTest\|ClapLoaderErrorTest\|ClapBusMapTest\|PluginGestureUndoTest\|PluginParamGestureTest' --output-on-failure > LOGS/test-6-green-family.log 2>&1` | 0 |
| gates | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/feature-check.log 2>&1` | 0 |

`git diff`, `git apply -R`, `git apply` and both 4b builds appended their codes to `LOGS/4b.log` (lines 1-15),
which is the unpiped record: `git diff EXIT=0`, `git apply -R EXIT=0`, `cmake --build --target ClapHostTest
EXIT=0`, reverted test `EXIT=1`, `git apply EXIT=0`, restored build `EXIT=0`, restored test `EXIT=0`, family
`EXIT=0`.

The RED output (both runs, identical):

```
FAIL!  : lmms::clap::ClapHostTest::testAParamValueThePluginReportsIsSanitized() 'std::isfinite(afterNaN)' returned FALSE. (a NaN the plug-in reported through an output event was stored: nan)
   Loc: [../../tests/src/plugins/ClapHostTest.cpp(1383)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 1ms
```

The gate table (`LOGS/feature-check.log`, unpiped `EXIT=0`):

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
```

Registration: `plugins/ClapEffect/ClapHostInternals.h` is already a fork product file
(`tests/fork-sources.txt:1523`) with an inherited-change entry (`tests/upstream-modifications.txt:2595`), and
`tests/src/plugins/ClapHostTest.cpp` is already registered (`tests/upstream-modifications.txt:1119-1122`). No
new file, so no list change was needed; both gates confirm it.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes. Product hunk only in
  `plugins/ClapEffect/ClapHostInternals.h`; `git apply -R` (EXIT 0) + rebuild (EXIT 0) -> test EXIT 1 with the
  NaN stored; `git apply` (EXIT 0) + rebuild (EXIT 0) -> test EXIT 0, family ctest EXIT 0.
- **Deterministic.** No timing, sleeps, threads or wall clock. The fixture is scripted by
  `CLAP_TEST_GESTURE` (`clap-test-gesture.h`), and the measurement is the slot read straight after one
  synchronous `process()` call. The suite ran in 0 ms.
- **Fix at the cause and complete.** The cause is the one unsanitized store in `outEventsTryPush`
  (`ClapHostInternals.h:542-545` before). All four writes into `paramSlots[].value` were grepped and are now
  sanitized; the second caller of the same callback (the flush in `ClapHostParams.cpp:377`) inherits the fix.
- **No collateral damage.** No format or save-schema change. A finite value inside the descriptor's range is
  stored exactly (the test's `0.25` assertion); only a value the CLAP parameter contract says a plug-in cannot
  report is altered, and the read-back path already altered exactly those. `<parameters>` can no longer contain
  `nan`. Nothing outside this branch changed.
- **Verdict evidence.** Not an ALREADY-FIXED or FALSE-POSITIVE claim: the pre-fix store is cited above and the
  RED runs show the stored `nan`.

## Other findings

- `tests/src/plugins/ClapHostTest.cpp` includes `<limits>` four times (lines 30-35). Harmless, left alone.
- The fixture's `gain_params_flush` ignores its output list, so the host-flush path into `outEventsTryPush`
  (`ClapHostParams.cpp:377`) is covered by the same fix but not driven with a value event by any test.
