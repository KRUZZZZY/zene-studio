FIXED

# Cluster new-p12-345: a plug-in's parameter output event could publish a NaN

`HostedPlugin::Impl::outEventsTryPush` stored a `CLAP_EVENT_PARAM_VALUE` the plug-in pushed through
`clap_process.out_events` into the parameter slot verbatim. It now sanitizes it against that parameter's
descriptor, like every other way into a slot, and the fallback a non-finite report takes is read from an atomic
mirror inside the slot - never from the descriptor field an active info rescan writes on the main thread.

## Round 2: the review's race, and why it was right

Round 1 called `sanitizedValue(descriptor, value)` from the audio-thread callback. That reads
`descriptor.defaultValue` when the reported value is not finite, and `refreshParamInfo()` writes exactly that
field in place on the main thread (`plugins/ClapEffect/ClapHostParams.cpp:170-184`) while the effect may be
processing: `ClapEffectControls::poll()` services the plug-in's rescan requests with `serviceMainThread()`
(`plugins/ClapEffect/ClapEffectControls.cpp:63-64`). So a NaN report that arrived during an active
`CLAP_PARAM_RESCAN_INFO` raced with a plain `double` write - the reviewer's point.

The correction:

- `ParamSlot::defaultValue` (`plugins/ClapEffect/ClapHostInternals.h:138-145`) is a `std::atomic<double>`
  mirror of the descriptor's default.
- It is written by both places that write `params[i].defaultValue`: the scan that builds the slots
  (`ClapHostParams.cpp:146`) and the in-place info refresh (`ClapHostParams.cpp:183`). No other code writes
  that field of the live list: the other assignment is in `sanitizedRange` (`ClapHostParams.cpp:78-82`), which
  writes a fresh local descriptor inside `descriptorOf` before it enters the vector.
- `outEventsTryPush` passes the mirror as the fallback and reads no descriptor default
  (`ClapHostInternals.h:564-567`, the load at `:566`).
- `sanitizedValue` keeps one implementation: `sanitizedValue(descriptor, value, fallback)`
  (`ClapHostInternals.h:82-86`, used by the audio path with the mirror) and the main-thread overload
  `sanitizedValue(descriptor, value)` that passes `descriptor.defaultValue` (`:88-94`), where no one writes the
  descriptor while it runs. Sanitization semantics are unchanged: finite in-range values stored exactly,
  out-of-range clamped, non-finite becomes the descriptor's current default.
- What the audio path still reads plainly is the range (`minValue`, `maxValue`). A range change cannot be
  applied in place: `sameShape` (`ClapHostParams.cpp:110-113`) rejects it, and the full rescan re-reads the list
  only after `prepare()` deactivated the plug-in (`ClapHostLifecycle.cpp:62-65`, `rescanWhileInactive()` before
  `activate()`). Those two fields are therefore stable while the audio thread runs.
- Realtime: the mirror is an atomic load/store on a preallocated array. No allocation, lock, wait or logging is
  added; `refreshParamInfo()` already allocated its `fresh` vector on the main thread before this change.

TSan does not run on this box, so the race itself cannot be observed locally; the proof is which memory the
audio path touches, as cited above, plus the rescan-path test below.

## File evidence (the original defect)

- `plugins/ClapEffect/ClapHostInternals.h:82-94`: `sanitizedValue()` is the gate for "a value on its way into a
  parameter slot, from either boundary (the caller and the plug-in's own reported value)", because `std::clamp`
  does not sanitize NaN.
- Before round 1, `outEventsTryPush` at `:542-545` stored `value->value` with no sanitizer. The other three
  writers already sanitized: `scanParams` (`ClapHostParams.cpp:143-146`), `setParamPlain`
  (`ClapHostParams.cpp:246-249`), `mirrorParamValues` (`ClapHostInternals.h:483`).
- Consumers of the slot: `paramPlain` (`ClapHostParams.cpp:202-207`, read by the GUI and written into
  `<parameters>` by `ClapParamModelList::saveValues`, `plugins/ClapEffect/ClapParameter.cpp:182`),
  `paramNormalized` (`ClapHostParams.cpp:218-223`, `normalize()` of a NaN is a NaN float) and the gesture record
  (`markGesture`, `ClapHostInternals.h:529-539`).
- The finding's "the next process call can send it back to the plug-in" does not hold on this base:
  `outEventsTryPush` deliberately does not bump the revision, and `setParamPlain` is its only writer
  (`ClapHostParams.cpp:250`), so `process()` (`ClapHost.cpp:379-390`) skips an unchanged revision. The store
  itself is the defect, and the RED runs show a slot holding `nan`.

## Regression tests

`tests/src/plugins/ClapHostTest.cpp` (both cases in the existing CLAP host test):

1. `testAParamValueThePluginReportsIsSanitized` (`:1355-1402`) - the original defect. Drives `process()` with
   the fixture's `CLAP_TEST_GESTURE` script (`tests/data/clap-test-plugin/clap-test-gesture.h:60-86`) through
   `1 0.25` (normal path, stored exactly), `2 nan` (falls back to the descriptor default), `3 5`, `4 -1e6`
   (clamped to max and min), and reads the slot right after `process()` so a read-back cannot mask it.
2. `testTheNonFiniteFallbackFollowsAnInfoRescan` (`tests/src/plugins/ClapHostTest.cpp:1412-1446`) - the round-2
   rescan path. The fixture gains a switch (`tests/data/clap-test-plugin/clap-test-gain.c:178-185`,
   `CLAP_TEST_GAIN_DEFAULT_ON_RESCAN`): once the info rescan is under way it changes Gain's **default only**,
   keeping the range and flags, so the host takes the in-place `refreshParamInfo()` path rather than the
   deactivated full rescan. The case asserts the descriptor's default became 0.25, then reports a NaN through
   an output event and requires the stored value to be 0.25 - i.e. the fallback followed the rescan through
   the mirror.

Both are synchronous, with no timers, sleeps, threads or wall clock; the fixture is scripted by environment
variables. The negative control below shows case 2 is load-bearing for the rescan branch, and case 1 is
load-bearing for the store: with the whole product change reversed, both fail on the NaN assertion.

### Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | finite, in-range report stored verbatim | case 1, first assertion |
| failure | NaN report -> default; `5` -> max; `-1e6` -> min | case 1 |
| reconfiguration | default changed by an in-place info rescan; the fallback follows it | case 2 |
| exhaustion | the callback has no queue or capacity: one slot write per event, always returns true | code inspection |
| audio thread | atomic mirror + descriptor range only; no allocation, lock, wait or log added | code inspection + gate table |
| platforms | standard C++20 and the existing CLAP C fixture; no Qt API added to the host, no platform API | gate table |

## Commands and exit codes

All commands ran on 2026-11-26 in this worktree. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-345.r2/logs/`. Build and gate commands ran from the
worktree root, tests from `build/tests`.

| Step | Exact command | EXIT |
| --- | --- | --- |
| build, fix in place | `cmake --build build --target ClapHostTest -j4 > LOGS/build-1.log 2>&1` | 0 |
| GREEN, both cases | `./ClapHostTest testAParamValueThePluginReportsIsSanitized testTheNonFiniteFallbackFollowsAnInfoRescan > LOGS/test-1-green-both.log 2>&1` | 0 (4 passed) |
| negative control: drop the `refreshParamInfo` mirror store, rebuild | `cmake --build build --target ClapHostTest -j4 > LOGS/build-2-negative-control.log 2>&1` | 0 |
| negative control: run | same `./ClapHostTest ...` command, `> LOGS/test-2-negative-control.log` | 1 |
| 4b: patch against the branch base | `git diff 3436a808b6 -- plugins/ClapEffect/ClapHostInternals.h plugins/ClapEffect/ClapHostParams.cpp > LOGS/fix.patch` | 0 |
| 4b: remove the whole product change | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild without it | `cmake --build build --target ClapHostTest -j4 > LOGS/build-3-reverted.log 2>&1` | 0 |
| 4b: RED, both cases | `./ClapHostTest testAParamValueThePluginReportsIsSanitized testTheNonFiniteFallbackFollowsAnInfoRescan > LOGS/test-3-red-reverted.log 2>&1` | 2 (both failed) |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild every target that includes the header | `cmake --build build --target zene clapeffect clapinstrument ClapHostTest ClapEffectIntegrationTest ClapNoteQueueTest ClapInstrumentViewTest ClapLoaderErrorTest ClapBusMapTest PluginGestureUndoTest PluginParamGestureTest -j4 > LOGS/build-4-restored.log 2>&1` | 0 |
| 4b: GREEN, both cases | same two-case command, `> LOGS/test-4-green-restored.log` | 0 (4 passed) |
| GREEN, family | `ctest -R 'ClapHostTest\|ClapEffectIntegrationTest\|ClapNoteQueueTest\|ClapInstrumentViewTest\|ClapLoaderErrorTest\|ClapBusMapTest\|PluginGestureUndoTest\|PluginParamGestureTest' --output-on-failure > LOGS/test-5-green-family.log 2>&1` | 0 (8/8 passed) |
| gates | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/feature-check.log 2>&1` | 0 |

Unpiped codes are appended to `LOGS/4b.log` and `LOGS/negative-control.log`. Their record:
`git apply -R EXIT=0`, `build reverted EXIT=0`, `reverted cases EXIT=2`, `git apply EXIT=0`,
`build restored EXIT=0`, `restored cases EXIT=0`, `family ctest EXIT=0`; and for the negative control
`build EXIT=0`, `negative-control test EXIT=1`.

The RED output (product change fully reversed, both cases):

```
FAIL!  : lmms::clap::ClapHostTest::testAParamValueThePluginReportsIsSanitized() 'std::isfinite(afterNaN)' returned FALSE. (a NaN the plug-in reported through an output event was stored: nan)
   Loc: [../../tests/src/plugins/ClapHostTest.cpp(1386)]
FAIL!  : lmms::clap::ClapHostTest::testTheNonFiniteFallbackFollowsAnInfoRescan() 'std::isfinite(held)' returned FALSE. (a NaN the plug-in reported through an output event was stored: nan)
   Loc: [../../tests/src/plugins/ClapHostTest.cpp(1438)]
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 2ms
```

The negative control (mirror store in `refreshParamInfo` removed, round-1 store still sanitizing):

```
PASS   : lmms::clap::ClapHostTest::testAParamValueThePluginReportsIsSanitized()
FAIL!  : lmms::clap::ClapHostTest::testTheNonFiniteFallbackFollowsAnInfoRescan() 'std::abs(held - 0.25) < 1e-12' returned FALSE. (the fallback did not follow the info rescan: 1 (default 0.25))
   Loc: [../../tests/src/plugins/ClapHostTest.cpp(1440)]
Totals: 3 passed, 1 failed, 0 skipped, 0 blacklisted, 0ms
```

An earlier 4b attempt in `LOGS/4b.log` ("reverted cases EXIT=0") took the patch against HEAD, which already
holds the round-1 fix, so it only removed the round-2 delta and the round-1 sanitizer still ran. The recorded
4b run is the one above, with the patch taken against the branch base `3436a808b`, where no fix exists.

The gate table (`LOGS/feature-check.log`, unpiped `feature_check EXIT=0`):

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

Registration: `plugins/ClapEffect/ClapHostInternals.h` (`tests/fork-sources.txt:1523`,
`tests/upstream-modifications.txt:2595`), `plugins/ClapEffect/ClapHostParams.cpp`
(`tests/fork-sources.txt:1526`), `tests/data/clap-test-plugin/clap-test-gain.c`
(`tests/upstream-modifications.txt:2770`) and `tests/src/plugins/ClapHostTest.cpp`
(`tests/upstream-modifications.txt:1119`) are all already registered; the four gates above confirm it. No new
file was added.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes. Patch against the
  branch base `3436a808b` covering both product files: `git apply -R` (EXIT 0), rebuild (EXIT 0), two-case run
  EXIT 2 with both cases failing on the stored `nan`; `git apply` (EXIT 0), rebuild of every header target
  (EXIT 0), two-case run EXIT 0, family ctest EXIT 0.
- **Deterministic.** No timing, sleeps, threads or wall clock. The fixture is scripted by `CLAP_TEST_GAIN_RESCAN`,
  `CLAP_TEST_GAIN_DEFAULT_ON_RESCAN` and `CLAP_TEST_GESTURE`; every assertion is a synchronous read after one
  `process()` or one `serviceMainThread()` call. Both cases ran in 0-1 ms.
- **Fix at the cause and complete.** The cause is the unsanitized store in `outEventsTryPush`; round 2 removes
  the audio-thread read of the descriptor default that the review found. All four writes into
  `paramSlots[].value` and the one field this path needs are covered: the atomic mirror is written by both
  writers of `params[i].defaultValue` (`ClapHostParams.cpp:146`, `:183`), and the second caller of the same
  callback, the host flush (`ClapHostParams.cpp:382`), inherits the fix.
- **No collateral damage.** No format or save-schema change: `<parameters>` keeps the same ids and values, and
  `nan` can no longer be written. A finite in-range value is stored exactly (case 1 asserts `0.25`); only a
  value the CLAP parameter contract says a plug-in cannot report is altered. The fixture switch only applies
  after an info rescan is under way (`self->renamed`), so the load-time descriptors of every other test are
  unchanged - the whole family passes.
- **Verdict evidence.** Not ALREADY-FIXED or FALSE-POSITIVE: the pre-fix store is cited above and the RED runs
  show the stored `nan`.

Reviewer's points, answered:

- **The audio thread no longer reads `params[index].defaultValue`.** It reads the slot's atomic mirror
  (`ClapHostInternals.h:566`) and the descriptor's range, which an info rescan cannot change
  (`sameShape`, `ClapHostParams.cpp:110-113`); a range change is only applied after `prepare()` deactivated the
  plug-in (`ClapHostLifecycle.cpp:62-65`). No allocation, lock, wait or logging was added.
- **Sanitization semantics preserved.** Non-finite still becomes the descriptor's default - the current one,
  after an info rescan - and out-of-range values are still clamped; the 3-arg `sanitizedValue` and the
  main-thread overload share one implementation.
- **The rescan and output-event paths are verified.** Case 2 drives the in-place info rescan with a changed
  default and then a NaN output event; the negative control shows it fails when the rescan's mirror store is
  missing.
- **Focused green and product-reversed red repeated.** 8/8 family green (EXIT 0), both cases red with the
  product change fully reversed (EXIT 2), green restored (EXIT 0).

## Other findings

- `tests/src/plugins/ClapHostTest.cpp` includes `<limits>` four times (lines 30-35). Harmless, left alone.
- The fixture's `gain_params_flush` ignores its output list, so the host-flush path into `outEventsTryPush`
  (`ClapHostParams.cpp:382`) is covered by the same fix but not driven with a value event by any test.
