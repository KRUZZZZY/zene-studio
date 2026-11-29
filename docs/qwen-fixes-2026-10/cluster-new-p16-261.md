FIXED

# Cluster new-p16-261 — NaN note-expression values pass through `std::clamp`

Branch `bugs/qwen-new-p16-261`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-261`,
base `34b5e30a24`. Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-261.r1/logs`.

## The finding

Luna's patrol: "`std::clamp` does not sanitize NaN, so the resulting VST3 event can carry a NaN
expression value" at `plugins/Vst3Effect/Vst3MidiEvent.cpp:143`. The line number was still correct
on this branch: `:143` was `event->noteExpressionValue.value = std::clamp(midi.expressionValue, 0.0, 1.0);`
inside `midiToVst3Event`'s `kNoteExpressionMidiType` case.

## Verdict: REAL

`std::clamp(v, lo, hi)` is `v < lo ? lo : hi < v ? hi : v`. Both comparisons are false for a NaN,
so `std::clamp(NaN, 0.0, 1.0)` returns NaN unchanged. The host's own conversion contract says the
value it hands the plug-in is normalized, so a NaN breaks it at the last point the host controls:

| Evidence | What it says |
| --- | --- |
| `plugins/Vst3Effect/Vst3MidiEvent.cpp:149` (was `:143`) | `std::clamp(midi.expressionValue, 0.0, 1.0)` — no finiteness test; a NaN passes through. |
| `include/Instrument.h:214-216` | The producer contract: "@a normalized as 0..1 (a VST3 note expression's absolute value)". A NaN is not a value in 0..1. |
| `build/vst3sdk/pluginterfaces/vst/ivstnoteexpression.h:102-107` | The plug-in side: `NoteExpressionValueDescription` "default normalized value [0,1]", "minimum/maximum normalized value [0,1]". |
| `src/core/ModulationLayer.cpp:99-105` | The project's own statement of this exact hazard: "std::clamp keeps a NaN, which the audio thread would then write into a parameter", and the loader is fixed with `std::isfinite`. This file is the one place left where that reasoning was not applied. |
| `src/core/ModulationLayerPublisher.cpp:273-275` | The producer is `(value - minimum) / range`, then `modulateNote()`; `modulatedValue()` (`include/ModulationLayer.h:332-337`) clamps with the same NaN pass-through. Nothing between the modulation value and the clamp refuses a non-finite one. |

The converted event was also the *only* one of the four float-carrying VST3 fields in
`midiToVst3Event` that can be non-finite: velocity and pressure are `uint8 / 127.f` (`:95`, carried
at `:114`, `:125` and `:134`), which is always finite. The note-expression value is the only
`double` taken from upstream unvalidated.

### Reachability, stated honestly

Every expression value reaches a plug-in through this one line (`drainMidiIntoEventList` at
`plugins/Vst3Effect/Vst3MidiEvent.cpp:212` is its only caller). No caller today was *shown* to emit
NaN: the project loader refuses a non-finite depth (`ModulationLayer.cpp:104`) and
`modulator.depth_set` refuses one (`ControlCommandsModulatorRoutes.cpp:312-313`). What the defect is,
and what the regression test pins, is that the conversion carries a NaN **unchanged** whenever one
arrives — from a model value or route value that is not finite, through `Instrument::modulateNote`'s
public `normalized` parameter, which is documented as 0..1 and cannot be enforced by the host
after this line. That is the boundary the finding names, and it is where the check belongs.

## The fix

`midiToVst3Event` refuses a NaN expression value, exactly as it already refuses an expression with
no note id (`:140`). Refusing the event, rather than substituting 0 or 1, is this codebase's
convention for a value that names nothing: `Vst3ComponentHandler::performEdit`
(`plugins/Vst3Effect/Vst3ComponentHandler.h:87-90`, "A plug-in that edits a parameter to a value
with no meaning (NaN, an infinity, ...) is refused: the last good value stays") and the modulation
loader (`ModulationLayer.cpp:101-105`, falls back instead of clamping a NaN).

| File | Change |
| --- | --- |
| `plugins/Vst3Effect/Vst3MidiEvent.cpp:29` | `#include <cmath>` for `std::isnan`. |
| `plugins/Vst3Effect/Vst3MidiEvent.cpp:141-145` | Refuse a NaN expression value before the clamp, with the reason in place. |
| `plugins/Vst3Effect/Vst3MidiEvent.h:59-65` | The declaration's doc now lists the second refusal, so the header and the definition state the same contract. |
| `tests/src/plugins/Vst3HostTest.cpp:902-950` | New `testNonFiniteNoteExpressionIsNotCarried` (slot at `:242`). |

Only NaN is refused. An infinity is ordered by the clamp and saturates as it always did (`+inf` →
1.0, `-inf` → 0.0), and a finite out-of-range value still clamps; the test asserts all three, so
the change is exactly "NaN is not a value" and nothing else.

### Callers and siblings checked

- `midiToVst3Event` is called from one place, `drainMidiIntoEventList` (`:212`), which passes the
  event to the plug-in unchanged; it needs no second check. The other three float fields of the
  same function come from `uint8` (above).
- The producer `Vst3Instrument::modulateNote` (`plugins/Vst3Instrument/Vst3Instrument.cpp:259-271`)
  copies `normalized` straight into `MidiEventIn::expressionValue`; a check there would duplicate
  this one and would not protect the conversion from any other caller, so it is left as the
  documented 0..1 hand-off (`include/Instrument.h:214-216`).
- `MidiEventIn::expressionValue` is `double` and the VST3 field is `double` (`ParamValue`), so there
  is no narrowing conversion to guard — only the value.
- No command, undo step or save/load path touches this code; no new command is registered.

Realtime: the added code is one `std::isnan` on a `double` inside the drain loop — no allocation, no
free, no lock, no log. The test measures it with the allocation probe (below).

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| Normal | finite in-range expression (0.5) is carried unchanged | regression test, event 1 |
| Failure (the bug) | NaN expression is not carried; the note and the other expressions still are | regression test, events 0/1-4 + a direct `midiToVst3Event` call |
| Saturation (unchanged behaviour) | out-of-range 2.0 → 1.0; `+inf` → 1.0; `-inf` → 0.0 | regression test, events 2/3/4 |
| Exhaustion | the drain still returns the number of events it popped (6) while adding 5, so the queue's bookkeeping and drop counting are untouched | regression test, `QCOMPARE(drained, 6)` |
| Reconfiguration | not applicable: the conversion holds no state and never runs during `prepare()`; the queue and `NoteIds` are reset elsewhere and unchanged | code read, `Vst3MidiQueue.h:86-90` |
| Audio thread | 0 allocations and 0 frees while the drain runs | `lmms::test::tlAllocationCount` / `tlFreeCount` assertions |
| Platform | `std::isnan` from `<cmath>` (C++11, GCC/Clang/MSVC); no Qt API, no Qt-6-only type, nothing POSIX-only | code read; the same host sources are compiled by the MSVC job (`docs/MSVC-VST3-TEST-DLLIMPORT.md`) |

Prerequisites confirmed before editing: the target `Vst3HostTest` is defined at
`tests/CMakeLists.txt:6396` and registered with `add_test(NAME Vst3HostTest ...)` at `:6410`;
`midiToVst3Event`, `drainMidiIntoEventList` and `MidiQueue` are declared in
`plugins/Vst3Effect/Vst3MidiEvent.h` and `Vst3MidiQueue.h`; `tests/src/plugins/Vst3HostTest.cpp`
already includes `Vst3MidiEvent.h` and drives the same drain in `testRetriggerGetsANewNoteId`; the
test binary ran 26 QTest functions with **0 skipped** (the VST3 fixture bundle is built by the
`vst3-test-effect` dependency, `tests/CMakeLists.txt:6432`), so the regression is not skipped.

## RED / GREEN and the reverse-apply proof

All commands ran in this worktree; ctest ran from `build/tests`. `EXIT` is the command's own status,
copied from the log named.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target Vst3HostTest -j4` | `build-1-red.log` | 0 |
| **RED run** | `ctest -R '^Vst3HostTest$' --output-on-failure` | `test-1-red.log` | **8** |
| GREEN build | `cmake --build build --target Vst3HostTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest zene -j4` | `build-2-green.log` | 0 |
| **GREEN run** | `ctest -R '^Vst3HostTest$' --output-on-failure` | `test-2-green.log` | **0** |
| GREEN, one function | `./Vst3HostTest testNonFiniteNoteExpressionIsNotCarried` | `test-3-single-green.log` | 0 |
| Family build | `cmake --build build --target Vst3BusMapTest Vst3HostTest Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3InstrumentTest Vst3InstrumentIntegrationTest -j4` | `build-3-family.log` | 0 |
| Family run (first) | `ctest -R Vst3 --output-on-failure` | `test-4-family.log` | 8 |
| Family build 2 | `cmake --build build --target Vst3EditorTest Vst3InstrumentFixtureProbe -j4` | `build-4-family2.log` | 0 |
| **Family run** | `ctest -R Vst3 --output-on-failure` | `test-5-family-all.log` | **0** |

RED run (`test-1-red.log`), on the original product code:

```
FAIL!  : lmms::vst3::Vst3HostTest::testNonFiniteNoteExpressionIsNotCarried() '!midiToVst3Event(nanExpression, 0, 5, &converted)' returned FALSE. (a NaN note-expression value named no value, yet the host carried it to the plug-in)
   Loc: [../../tests/src/plugins/Vst3HostTest.cpp(909)]
Totals: 25 passed, 1 failed, 0 skipped, 0 blacklisted, 8ms
0% tests passed, 1 tests failed out of 1
```

The first family run failed only because two of the eight family binaries had never been built in
this tree: `Vst3EditorTest (Not Run)` and `Vst3InstrumentFixtureProbe (Not Run)`, "Unable to find
executable". After building them the same command is 8/8 passed:

```
1/8 Test #848: Vst3BusMapTest ...................   Passed
2/8 Test #849: Vst3HostTest .....................   Passed
3/8 Test #850: Vst3ChunkProbeTest ...............   Passed
4/8 Test #851: Vst3EffectIntegrationTest ........   Passed
5/8 Test #883: Vst3EditorTest ...................   Passed
6/8 Test #884: Vst3InstrumentFixtureProbe .......   Passed
7/8 Test #885: Vst3InstrumentTest ...............   Passed
8/8 Test #886: Vst3InstrumentIntegrationTest ....   Passed
100% tests passed out of 8
```

### Proof the test catches the bug (product files only)

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Save the product diff | `git diff -- plugins/Vst3Effect/Vst3MidiEvent.cpp plugins/Vst3Effect/Vst3MidiEvent.h > .../logs/fix.patch` | `fix.patch` (39 lines) | 0 |
| Revert it | `git apply -R .../logs/fix.patch` | — | 0 |
| Build on the reverted code | `cmake --build build --target Vst3HostTest -j4` | `build-5-red-revert.log` | 0 |
| **Run on the reverted code** | `ctest -R '^Vst3HostTest$' --output-on-failure` | `test-6-red-revert.log` | **8** |
| Restore it | `git apply .../logs/fix.patch` | `apply-forward.log` | 0 |
| Build restored | `cmake --build build --target Vst3HostTest zene -j4` | `build-6-green-reapply.log` | 0 |
| **Run restored** | `ctest -R '^Vst3HostTest$' --output-on-failure` | `test-7-green-reapply.log` | **0** |

The reverted run failed at the same assertion (`Vst3HostTest.cpp(909)`, "a NaN note-expression
value named no value, yet the host carried it to the plug-in"), 25 passed / 1 failed / 0 skipped.

Every target that compiles `Vst3MidiEvent.cpp` was rebuilt after the edit, because the header
changed as well: `vst3effect`, `vst3instrument` (both shown in `build-2-green.log`, e.g.
`plugins/Vst3Effect/CMakeFiles/vst3effect.dir/Vst3MidiEvent.cpp.o`), `zene`, and the four test
targets `Vst3HostTest`, `Vst3ChunkProbeTest`, `Vst3EffectIntegrationTest`,
`Vst3InstrumentIntegrationTest`; `Vst3EditorTest` and `Vst3InstrumentTest` were built afterwards in
`build-3-family.log` / `build-4-family2.log`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`gate-1-feature-check.log`), unpiped exit **0**:

```
feature-check kads-new-p16-261 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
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

No gate limit or baseline was touched. Registration: both product files already exist in
`tests/fork-sources.txt` (`Vst3MidiEvent.cpp:1655`, `Vst3MidiEvent.h:1656`) and the test file is
registered in `tests/all-sources.txt:3756`; no new file was added, so no registration line changed,
and the `fork-sources` gate confirms it.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R fix.patch` (EXIT 0) → build (EXIT 0) → `ctest -R '^Vst3HostTest$'` **EXIT 8**,
   `FAIL! testNonFiniteNoteExpressionIsNotCarried ... Vst3HostTest.cpp(909)` (`test-6-red-revert.log`).
   Restored: `git apply fix.patch` (EXIT 0) → build (EXIT 0) → same ctest **EXIT 0**
   (`test-7-green-reapply.log`). The first RED run before any fix is also EXIT 8 (`test-1-red.log`).
2. **Deterministic.** No clock, sleep, thread or race is involved: the test injects the values
   (`std::numeric_limits<double>::quiet_NaN()`, `±infinity`, `2.0`, `0.5`), fixed frame offsets
   (0/10/20/30/40/50) and the block length 1024 into the queue, then drains once. The only timing
   assertion is on the allocation probe's thread-local counters, which are deterministic. It needs
   no plug-in audio, no engine and no wall-clock: `drainMidiIntoEventList` is called directly.
3. **At the cause and complete.** The refusal is in `midiToVst3Event`, the single conversion every
   expression value passes through, next to the identical refusal for "no note id"; the header doc
   was updated with it. The other float fields of the function are `uint8`-derived and cannot be
   non-finite; the one producer (`Vst3Instrument::modulateNote`) is documented as 0..1 upstream
   (`include/Instrument.h:214-216`) and is not duplicated here. See "Callers and siblings checked".
4. **No collateral damage.** No save format, model, command or undo path changed; nothing added can
   reject a legitimate caller — a finite value (including an out-of-range one) and both infinities
   keep exactly the clamp behaviour they had, and the test asserts 2.0 → 1.0, `+inf` → 1.0,
   `-inf` → 0.0 and 0.5 → 0.5. The drain's return value and the queue's drop accounting are
   unchanged (6 popped, 5 carried). Old projects load as before: the project loader path
   (`ModulationLayer.cpp:101-105`) was not touched.
5. **ALREADY-FIXED / FALSE-POSITIVE prompt.** Not claimed: the verdict is FIXED, and the REAL
   evidence is the table above (`Vst3MidiEvent.cpp:149`, `Instrument.h:214-216`,
   `ivstnoteexpression.h:102-107`, `ModulationLayer.cpp:99-105`).

Realtime answer (the fifth brief item, and the audio-thread rule): the changed line runs inside
`drainMidiIntoEventList`, called from `HostedPlugin::Impl::runChunk` on the audio thread. The added
`std::isnan` is a comparison on a `double`: no allocation, no free, no lock, no wait, no log, no
signal. The test proves the allocation and free counts stay at zero across the drain
(`tlAllocationCount == 0`, `tlFreeCount == 0`, `testNonFiniteNoteExpressionIsNotCarried`).

## Commit

One commit on `bugs/qwen-new-p16-261`, "fix(vst3): Refuse a NaN note-expression value instead of
passing it through std::clamp (cluster new-p16-261)", with explicit paths:
`plugins/Vst3Effect/Vst3MidiEvent.cpp`, `plugins/Vst3Effect/Vst3MidiEvent.h`,
`tests/src/plugins/Vst3HostTest.cpp`, `docs/qwen-fixes-2026-10/cluster-new-p16-261.md`. No file is
new to the product tree, so no registration list entry was added. The proof manifest is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-261.r1/logs/proof.json`.

## Other findings

- `plugins/Vst3Effect/Vst3MidiEvent.cpp:223` — the reverse direction, `vst3EventToMidi`, has the
  same clamp-keeps-NaN hazard on a float a *plug-in* writes (`event.noteOn.velocity`), and the
  result is then converted to `std::uint8_t`: a NaN reaching that conversion is undefined
  behaviour. A hostile or broken plug-in can supply it. Not fixed here: it is a different finding
  (plug-in output, not note expression), so it needs its own cluster.
- `src/core/ModulationLayer.cpp:520-527` — `ModulationLayer::setDepth` clamps without a finiteness
  test, unlike `boundedValue` a few lines up. Both of its callers today validate the value
  (`ControlCommandsModulatorRoutes.cpp:312`, project loader `ModulationLayer.cpp:192`), so it is a
  latent hazard rather than a live defect; left for the owning cluster.
