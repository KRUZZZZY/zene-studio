FIXED

# Cluster new-p17-43: Controller reads can use uninitialized state

Finding: "`m_sampleExact` and `m_currentValue` have no initializer. The base `Controller`
constructor calls `updateValueBuffer()`, which does not initialize either.
`currentValue(offset > 0)` reads `m_sampleExact` and may return the indeterminate
`m_currentValue`." (`include/Controller.h:171`, historical)

Verdict: **FIXED** (REAL). Both members are now given defined in-class defaults in the header.

## Evidence (current code, verified this session)

- `include/Controller.h:174-175` (pre-fix) - `float m_currentValue;` and `bool m_sampleExact;`
  declared with no in-class initializer.
- `src/core/Controller.cpp:120-127` - constructor initializer list covers `m_valueBuffer(...)`,
  `m_bufferLastUpdated(-1)`, `m_connectionCount(0)`, `m_type` only; neither field is initialized
  there, and the body calls `updateValueBuffer()` at `159`.
- `src/core/Controller.cpp:240-244` - base `updateValueBuffer()` only does
  `m_valueBuffer.fill(0.5f); m_bufferLastUpdated = s_periods;` - it publishes neither the scalar
  nor the flag.
- `src/core/Controller.cpp:183-189` - `currentValue()` takes the buffer path only
  `if( _offset == 0 || isSampleExact() )`, otherwise `return m_currentValue;`
  `src/core/Controller.cpp:199-202` - `value()` returns the same `m_currentValue` on the
  realtime non-render-thread unprepared path.
- `src/core/Controller.cpp:227-237` - `prepareValueBufferForRender()` is the first serial-pass
  write (`m_currentValue = fittedValue(...)` at `235`); until it or `currentValue(0)` runs, a
  Dummy/base/subclass controller reads indeterminate state.
- `src/core/Controller.cpp:335-340` - `Controller::create(Dummy)` `new`s a base `Controller` and
  never calls `setSampleExact()`; only LFO (`src/core/LfoController.cpp:89`), Peak
  (`src/core/PeakController.cpp:65`) and MIDI (`src/core/midi/MidiController.cpp:46`) do, masking
  the defect for those three. This matches cluster new-p17-44's "Other findings" #1/#2, which
  flagged exactly this pair but was a different finding (null buffer).

## Fix

`include/Controller.h` (now lines 174-181): `float m_currentValue = 0.5f;` /
`bool m_sampleExact = false;` with a comment naming the readers. Header site chosen per the
brief so Dummy, base and every subclass (including test probes that never call
`setSampleExact()`, e.g. `tests/src/core/ControllerSurfaceTest.cpp`'s
`BufferResetProbeController`) are covered regardless of construction path.

Sibling/consistency checks:

- Default `false`, not `true`: a `true` default would push an unprepared Dummy into the
  sample-exact buffer path (`src/core/AutomatableModel.cpp:978` and `:1015-1016`, both gated on
  `isSampleExact()`). `false` matches Dummy's "unbound" treatment elsewhere.
- Default `0.5f` matches the base fill (`src/core/Controller.cpp:242`), i.e. the value
  `updateValueBuffer()` just wrote into the buffer at construction.
- Real subclasses unaffected: LFO/Peak/MIDI call `setSampleExact(true)` in their constructors,
  after the member defaults run; their behaviour is unchanged (family tests below pass).
- The `if (!RealtimeScope::isActive()) { m_currentValue = current; }` guard
  (`src/core/Controller.cpp:186`) is untouched; initialization happens once on the constructing
  (control) thread - no realtime allocation/lock/log added.
- No saved-project impact: `saveSettings` (`src/core/Controller.cpp:401-405`) serializes only
  type/name. No control command added.

## Regression test

`tests/src/core/ControllerSurfaceTest.cpp` (already registered at `tests/CMakeLists.txt:360`-family;
no new file, no list change beyond the `include/Controller.h` row appended to
`tests/upstream-modifications.txt:1153`):

- `newControllerHasDefinedCurrentValueAndSampleExactFlag` and
  `dummyControllerHasDefinedCurrentValueAndSampleExactFlag`: heap storage is poisoned with
  `0xFF` bytes, a `Controller(Dummy, Engine::getSong(), ...)` is placement-new'd over it, and -
  BEFORE any `currentValue(0)`/`prepareValueBufferForRender()` - the test asserts
  `!isSampleExact()` and `currentValue(17) == 0.5f`. Heap (not stack) storage because the
  controller is parented to the Song; a stack frame dies at scope exit and the teardown children
  walk segfaults in `__dynamic_cast` (observed in the first RED attempt, then fixed).
  Deterministic: no clock, sleep, race or sanitizer. Pre-fix the 0xFF float pattern is NaN, so
  the `QCOMPARE` on `currentValue(17)` fails every run (the flag byte happened to read false in
  the clean runs - uninitialized-oracle luck, honestly noted; the value assertion is the
  deterministic catcher).

Test matrix: normal path (fresh controller, offset 0 and offset 17 both 0.5f, flag false);
failure path (poisoned storage reads the same defined defaults); subclasses that set the flag
still sample-exact (LfoControllerUserWaveTest, PeakControllerNullEffectTest pass); no exhaustion
path (two scalar members, fixed size); audio-thread constraints (defaults set at construction on
the control thread only); platforms (plain C++ in-class initializers, no POSIX/Qt-only API).

## Commands and EXIT codes (logs in new-p17-43.r1/logs)

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| 1 | `cmake --build build --target ControllerSurfaceTest -j4` (first test draft; `ControllerType` unqualified) | 2 | `build-1.log` |
| 2 | same, qualified `Controller::ControllerType::Dummy` | 0 | `build-2.log` |
| 3 | `ctest -R '^ControllerSurfaceTest$'` (RED, stack storage) | 8 (SEGFAULT in teardown) | `test-red.log` |
| 4 | `./ControllerSurfaceTest newControllerHasDefined...` single, pre-fix (heap storage) | 1 | `test-red-single1.log` |
| 5 | `./ControllerSurfaceTest dummyControllerHasDefined...` single, pre-fix | 1 | `test-red-single2.log` |
| 6 | `./ControllerSurfaceTest TemplatesSaveListReadAndApply` single, pre-fix | 1 | `test-templates-single.log` |
| 7 | `cmake --build build --target ControllerSurfaceTest zene -j4` with fix | 0 | `build-green.log` |
| 8 | both new cases single, with fix | 0 / 0 | `test-green-single1.log`, `test-green-single2.log` |
| 9 | `cmake --build build --target AutomatableModelTest ControllerScriptTest PeakControllerNullEffectTest LfoControllerUserWaveTest PhaseDSidechainTest AutomationPrepassProofTest MidiClipControllersLoadTest ControllerConversionTest MidiControllerMenuTest ControllerTemplateMenuTest ControllerMappingEditorTest ControllerFrameNotificationTest PeakControllerEffectZeroFrameTest -j4` | 0 | `build-family.log` |
| 10 | `ctest -R 'Controller\|AutomatableModel\|PhaseDSidechain\|AutomationPrepass'` (14 tests) | 8 | `test-family-green.log` - 13 passed, only ControllerSurfaceTest failed (pre-existing `TemplatesSaveListReadAndApply`, see Other findings) |
| 11 | `git diff -- include/Controller.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 / 0 | - |
| 12 | rebuild ControllerSurfaceTest without fix; both new cases single | build 0; RED_EXIT=1, RED2_EXIT=1 | `build-4b-red.log`, `test-4b-red.log`, `test-4b-red2.log` |
| 13 | `git apply logs/fix.patch`; rebuild ControllerSurfaceTest+zene; both new cases single | apply 0; build 0; GREEN_EXIT=0, GREEN2_EXIT=0 | `build-4b-green.log`, `test-4b-green.log`, `test-4b-green2.log` |
| 14 | `ctest -R '^ControllerSurfaceTest$'` with fix | 8 | `test-final-green.log` - 22 passed, 1 failed (the same pre-existing `TemplatesSaveListReadAndApply`) |
| 15 | `python3 feature_check.py <worktree>` | 0 | `gate-feature-check.log` (8/8 PASS) |

Step 4b record: RED without fix = `./ControllerSurfaceTest newControllerHasDefinedCurrentValueAndSampleExactFlag` EXIT 1 (`FAIL! ... Compared floats are not the same ... Loc: ControllerSurfaceTest.cpp(287)`); GREEN with fix = same command EXIT 0. Same pair for the dummy case (lines 310 / PASS).

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Yes, proven in step 4b above: `git apply -R fix.patch` + rebuild -> both new cases EXIT 1;
  `git apply fix.patch` + rebuild -> both EXIT 0. Recorded in `logs/test-4b-red*.log` /
  `logs/test-4b-green*.log`.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Poisoned-memory
  placement-new; no clock, no sleep, no thread. The 0xFF float is NaN pre-fix, so
  `currentValue(17) == 0.5f` fails deterministically; post-fix the in-class initializers
  overwrite both members.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was
  checked."** Readers of both members: `isSampleExact()` (`include/Controller.h:82`),
  `currentValue()` (`src/core/Controller.cpp:183-189`), `value()` fallback (`:202`),
  `prepareValueBufferForRender()` publication (`:235`), and the two `AutomatableModel` gates
  (`src/core/AutomatableModel.cpp:978`, `:1015-1016`). Writers: the new defaults, the three
  subclass `setSampleExact(true)` calls, `currentValue()`'s guarded publish, and the serial
  prepass. The `value()` sibling read is covered by the same initialized scalar.
- **"No collateral damage."** Only defaults added; no project format change (`saveSettings`
  untouched), no limit added, no other behaviour changed. Rebuilt `zene` plus 13 sibling test
  targets; family run: 13/14 pass, the one failure pre-existing (below).
- **"Realtime, undo and commands."** Nothing added on any audio path; no control command added;
  no undo surface exists here (no command, no journal entry).
- **Registration/gates.** `include/Controller.h` already had a row in
  `tests/upstream-modifications.txt:1153`; appended this cluster's reason to that row (same
  commit). `feature_check.py` EXIT 0, 8/8 PASS (`logs/gate-feature-check.log`); the test file is
  already-registered upstream-era test source, gate agrees.

## Other findings

1. **Pre-existing failure, not caused by this fix (fails identically before it):**
   `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails at
   `tests/src/core/ControllerSurfaceTest.cpp:613` (`surface.saveTemplate(kTemplate)` returned
   FALSE) in the full-suite run AND when run singly (`logs/test-templates-single.log`, EXIT 1)
   on the pre-fix binary. It is the sole reason the full `ControllerSurfaceTest` ctest exits 8
   both RED and GREEN. Not touched here (out of scope); a separate cluster should look at why
   `saveTemplate` refuses in this environment (working-dir store).
