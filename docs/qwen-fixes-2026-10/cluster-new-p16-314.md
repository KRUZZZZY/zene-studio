FIXED

# cluster new-p16-314: Carla parameter cleanup could loop forever for large plug-ins

## Verdict: REAL

`CarlaParamsView::clearKnobs()` (plugins/CarlaBase/Carla.cpp, was ~1091-1111 before the fix) walked
`m_knobs` (a `std::vector<Knob*>`) with a `uint16_t` index and the two `QGridLayout`s with an `int16_t` index:

- `for (uint16_t i = 0; i < m_knobs.size(); ++i)`: for a vector of 65,536 or more knobs `i` wraps to 0 before it can
  reach `size()`, so the loop never ends (UI thread hang). `filterKnobs()` (Carla.cpp:914) calls `clearKnobs()` on every
  filter change and resize.
- `for (int16_t i = layout->count() - 1; i > 0; i--)`: for `count() > 32,768` the narrowing makes `i` negative, so the
  spacer-removal loop silently does nothing.

The siblings were checked: `filterKnobs()` and `refreshKnobs()` already use `uint32_t`; `addKnob(uint32_t)` and the
position members (`m_curColumn` etc.) are `uint32_t`; `m_maxKnobWidthPerGroup` holds widths (not counts).

## Fix

The two loops moved into the header-only helpers in `plugins/CarlaBase/CarlaKnobCleanup.h`
(`closeAllKnobs`, `removeLayoutSpacers`) that `clearKnobs()` now calls; the index types are `std::size_t` and `int`.
Behaviour is otherwise unchanged (item 0 of each layout is still left alone; widget items are still not deleted).
No audio-thread code, no commands, no saved-data change.

## Regression test

`tests/src/plugins/CarlaKnobCleanupTest.cpp` (ctest `CarlaKnobCleanupTest`, registered in tests/CMakeLists.txt). It drives the
same helpers `clearKnobs()` uses over stand-in knob and layout types (no widgets, no timing): a fake `close()` throws
if called more often than the vector has knobs, so a wrapped index fails instead of hanging.
Cases: 300 knobs, 65,536 knobs, 65,553 knobs, a 9-item layout and a 40,001-item layout.

Step 4 RED was run against the helper with the original `uint16_t`/`int16_t` types, committed as the WIP baseline
(commit 227af9e727); step 4b reverses the type change.

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target CarlaKnobCleanupTest -j4 > logs/build-4.log 2>&1` | 0 |
| RED run (original types) | `cd build/tests && ctest -R CarlaKnobCleanupTest --output-on-failure > logs/test-2.log 2>&1` | 8 (3 failed: the 65,536 and 65,553 knob cases, the 40,001-item layout case) |
| GREEN build | `cmake --build build --target CarlaKnobCleanupTest carlabase -j4 > logs/build-5.log 2>&1` | 0 |
| GREEN run | `ctest -R CarlaKnobCleanupTest --output-on-failure > logs/test-3.log 2>&1` | 0 |
| 4b: `git diff -- plugins/CarlaBase/CarlaKnobCleanup.h > logs/fix.patch && git apply -R logs/fix.patch` | | 0 |
| 4b rebuild (fix reversed) | `cmake --build build --target CarlaKnobCleanupTest -j4 > logs/build-6.log 2>&1` | 0 |
| 4b run (fix reversed) | `ctest -R CarlaKnobCleanupTest --output-on-failure > logs/test-4.log 2>&1` | 8 (fails) |
| 4b `git apply logs/fix.patch` | | 0 |
| 4b rebuild (fix reapplied) | `cmake --build build --target CarlaKnobCleanupTest -j4 > logs/build-7.log 2>&1` | 0 |
| 4b run (fix reapplied) | `ctest -R CarlaKnobCleanupTest --output-on-failure > logs/test-5.log 2>&1` | 0 |
| Family build | `cmake --build build --target zene carlabase CarlaKnobCleanupTest CarlaParamFloatModelTest CarlaPlayImplTest CarlaMidiHandoffTest CarlaRenderBuffersTest CarlaVst2LegacyStateTest -j4 > logs/build-8.log 2>&1` | 0 |
| Family build (VST2 hosting) | `cmake --build build --target CarlaVst2HostingTest CarlaVst2EffectHostingTest CarlaVst2EffectExportTest -j4 > logs/build-9.log 2>&1` | 0 |
| Family run | `ctest -R Carla --output-on-failure > logs/test-7.log 2>&1` | 0 (9/9 passed) |

(`logs/` = /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-314.r1/logs.) An earlier family run (test-6.log) had three
VST2 tests "Not Run" because I had not built those targets; test-7.log is the run after building them.
After the 4b reapply I only reworded two comments in the header; build-8/9 and test-7 ran on that final text.

## Gates (step 5)

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-2.log 2>&1` -> EXIT=0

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

(The first run, feature-check.log, EXIT=1: I had listed the report and the new files out of order in fork-sources.txt /
all-sources.txt; fixed by placing the two source files where the recipe derives them and dropping the .md.)

## Limits (unverified)

The real `CarlaParamsView` needs a main window and a Carla instrument view, so `clearKnobs()` itself is not
driven by a test; the test covers the helpers it calls, and Carla.cpp compiles against them (carlabase built, EXIT 0).
A 65,536-parameter Carla plug-in was not run end to end. No TSan on this box; the change touches only GUI-thread code.

## Other findings

- `removeLayoutSpacers` drops widget items taken from the layout without deleting them (`QWidgetItem` leak on every
  `clearKnobs()`); this is the original behaviour and was left alone.

Delegation: none. Haiku was unavailable this session, and the DeepSeek worker was not used (builds and test runs were small
enough to run directly).

## Self-check

- **Fails with the change reverted, passes with it:** reverted type change (`git apply -R fix.patch`): `ctest -R CarlaKnobCleanupTest`
  EXIT=8 (test-4.log; the original-type baseline in test-2.log also EXIT=8, 3 failures); fix reapplied: EXIT=0 (test-5.log).
- **Deterministic:** no clock, sleep, thread or widget. Stand-in knob/layout types are passed to the helpers; a fake `close()` throws once
  it is called more often than the vector has elements, so a wrapped index fails at once instead of hanging. Fixed sizes: 300, 65,536,
  65,553 knobs; 9 and 40,001 layout items.
- **Cause and siblings:** the cause is the index types in `clearKnobs()` (Carla.cpp). Both loops (knobs, and the input and output layouts) go through the
  one helper header and are fixed together. `filterKnobs()`/`refreshKnobs()` already index with `uint32_t`, `addKnob` takes `uint32_t`,
  and the row/column counters are `uint32_t`; none wraps at these sizes. `CarlaKnobCleanup.h` is included only by Carla.cpp and the test.
- **No collateral damage:** GUI-thread-only code; no saved data, project format, command, or audio-thread path touched. The loops keep their bounds
  (item 0 skipped, widget items not deleted), so behaviour for plug-ins under the old limits is identical (the 300-knob and 9-item cases pass on both old and new types).
  No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; verdict is FIXED.
