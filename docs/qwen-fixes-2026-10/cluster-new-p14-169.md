FIXED

# Cluster new-p14-169 - MIDI feedback reports success when the port cannot send

Branch `bugs/qwen-new-p14-169`, base `005dcb2171`. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-169.r1/logs/`.

## Verdict: REAL

`MidiController::sendFeedback()` ended in an unconditional `return true` (pre-fix
`src/core/midi/MidiController.cpp:236-238`), after handing the event to
`MidiController::processOutEvent()` -> `MidiPort::processOutEvent()`. That port function has a gate:

```cpp
// src/core/midi/MidiPort.cpp:206
if( isOutputEnabled() && ( outputChannel() == 0 || realOutputChannel() == event.channel() ) )
```

`m_outputEventsOffered` is incremented *before* the gate (`MidiPort.cpp:202`);
`m_outputEventsWritten` is incremented *inside* it (`MidiPort.cpp:222-223`). So with a port whose
mode is `Input` - the mode a freshly created controller has (`MidiController.cpp:42`,
`MidiPort::Mode::Input`; `MidiPort::Mode` in `include/MidiPort.h`) - the event was counted as
*offered* and then dropped: no MIDI client call, no write. `sendFeedback()` still answered `true`.

The returned value is the only answer a caller gets ("did my feedback write go?"), and it was
computed before the port could refuse it. `setFeedbackEnabled(true)` (`MidiController.cpp:196-209`)
moves the port to `Duplex` precisely because "a port that is not output-enabled cannot carry the
write", so the case the finding names - the public method called without enabling feedback - is the
one case the code never guarded. `MidiPort`'s own counters name the two claims separately
(`include/MidiPort.h:126-137`): offered vs written.

The two product callers of `sendFeedback()` ignore the result
(`src/core/midi/MidiController.cpp:110` in `processInEvent`, `:216` in `setFeedbackEnabled`), and
`controller.feedback` measures the port's own counter pair itself
(`src/core/ControlCommandsController.cpp:434-445`), so the fix corrects the reported answer without
moving any other behaviour. The house convention for the same question is
`sent && midi->isOutputEnabled()` (`src/core/ControlCommandsExternalDevice.cpp:243`).

## The fix (2 product files, 1 test file)

- `src/core/midi/MidiController.cpp:229-234`: `sendFeedback()` returns `false` when the port is not
  output-enabled, before it builds or offers the event. The gate's other half - the output channel -
  cannot drop a feedback write: the event is built on `realOutputChannel()` (`:239-241`), the same byte
  `MidiPort::processOutEvent()` compares against. So `true` now means "the port handed it to the MIDI
  client", which is exactly what `outputEventsWritten()` counts.
- `include/MidiController.h:97-109`: the declaration's contract says the same, so the documented
  answer and the code agree (it still does not claim "the bytes left the machine").
- `tests/src/core/ControllerSurfaceTest.cpp:477-519`: the regression test
  `FeedbackWriteReportsFailureWhenThePortCannotSend`.

Nothing else changes: no new function, no new command, no GUI file, no changed signature, no new
state. The check is a mode comparison on the calling thread - no allocation, no lock, no I/O - so the
MIDI thread (`processInEvent`) and the GUI thread (`setFeedbackEnabled`) stay as they were.

## Test matrix (paths the test drives)

| path | expectation | asserted |
| --- | --- | --- |
| normal: feedback on, port `Duplex` | write handed to the client, `true` | `outputEventsWritten()` +1 |
| failure: fresh control, port `Input` | nothing sent, `false` | written stays 0 |
| failure: port `Disabled` | nothing sent, `false` | written unchanged |
| reconfiguration: feedback on then off | port back to `Input`, `false` again | written unchanged |
| no controller bound (`inputController() == -1`) | `false` (pre-existing branch, unchanged) | - |
| exhaustion | not applicable: no queue or bound in this path | - |
| audio thread | no allocation, free, lock, wait or log on the feedback path | the fix adds one `mode()` read |
| platforms | plain C++/Qt, no platform API, Qt 5-safe | builds with the same sources |

## RED and GREEN (step 4 and 4b), commands and EXIT codes

Pre-fix run of the new test, from `build/tests`:

```
cmake --build build --target ControllerSurfaceTest -j4          -> EXIT=0   (build-1.log)
ctest -R ControllerSurfaceTest --output-on-failure               -> EXIT=8   (test-1-red.log)
  FAIL!  : ControllerSurfaceTest::FeedbackWriteReportsFailureWhenThePortCannotSend()
            '!controller->sendFeedback()' returned FALSE. ()
     Loc: [../../tests/src/core/ControllerSurfaceTest.cpp(495)]
```

The proof the test catches the bug (product patch reverted, rebuilt, run, re-applied, rebuilt, run):

```
git diff -- src/core/midi/MidiController.cpp include/MidiController.h > LOGS/fix.patch  -> DIFF_EXIT=0
git apply -R LOGS/fix.patch                                                              -> EXIT=0
cmake --build build --target zene ControllerSurfaceTest -j4                               -> EXIT=0  (build-3-reverted.log)
ctest -R ControllerSurfaceTest --output-on-failure                                        -> EXIT=8  (test-4-red-reverted.log)
  FAIL!  : FeedbackWriteReportsFailureWhenThePortCannotSend() ... Loc: [...ControllerSurfaceTest.cpp(495)]
./ControllerSurfaceTest FeedbackWriteReportsFailureWhenThePortCannotSend                  -> EXIT=1  (test-5-red-single.log)
git apply LOGS/fix.patch                                                                  -> EXIT=0
cmake --build build --target zene ControllerSurfaceTest -j4                               -> EXIT=0  (build-4-restored.log)
./ControllerSurfaceTest FeedbackWriteReportsFailureWhenThePortCannotSend                  -> EXIT=0  (test-6-green-single.log)
  PASS   : ControllerSurfaceTest::FeedbackWriteReportsFailureWhenThePortCannotSend()
```

The header changed, so every target that includes `include/MidiController.h` was rebuilt
(`src/core/midi/MidiController.cpp`, `ControlCommandsController*.cpp`, `Controller.cpp`,
`ControllerSurface.cpp`, `MidiLearn.cpp`, `PresetBindings.cpp`, `MidiPort.cpp`,
`src/gui/MidiControllerMenu.cpp`, `src/gui/modals/ControllerConnectionDialog.cpp`): `zene`,
`ControllerSurfaceTest`, `ClipJoinRippleTest`, `MidiLearnTest`, `MidiLearnThreadTest`,
`PresetBindingsTest`, `UndoHonestyStateTest`, `UndoHonestyTest`, `ControllerTemplateMenuTest`,
`MidiControllerMenuTest` - `EXIT=0` (`build-2.log`).

Family, same rebuild: `ctest -R "ControllerSurfaceTest|MidiControllerMenuTest|MidiLearnTest|MidiLearnThreadTest|PresetBindingsTest|ControllerTemplateMenuTest|ClipJoinRippleTest|UndoHonestyTest|UndoHonestyStateTest"`
-> `EXIT=8` (`test-3-green-family.log`): eight of nine binaries pass, `ControllerSurfaceTest` fails
only at the pre-existing `TemplatesSaveListReadAndApply` (see Other findings); the new test and the
other sixteen in that binary pass. A second family run with the output-path tests
(`ControlSurfaceReferenceTest`, `MidiClockTest`, `MidiOutQueueTest`, `MidiExportTest`,
`MidiLearnGuiTest`) -> `EXIT=8` (`test-8-midi-family-built.log`): all five pass, `ControllerSurfaceTest`
still fails only at that same pre-existing test.

## Gates (step 5)

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   -> EXIT=0  (gate-1-feature-check.log)
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

`src/core/midi/MidiController.cpp` and `include/MidiController.h` are inherited files already listed
in `tests/upstream-modifications.txt` (lines 683 and 1001), so the registration gate needed no new
row; the test file is registered in `tests/CMakeLists.txt:351`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `ctest -R ControllerSurfaceTest` -> `EXIT=8`, `./ControllerSurfaceTest
  FeedbackWriteReportsFailureWhenThePortCannotSend` -> `EXIT=1`, both at
  `ControllerSurfaceTest.cpp(495)` (`test-4-red-reverted.log`, `test-5-red-single.log`). Restored:
  the same single-function run -> `EXIT=0`, `PASS` (`test-6-green-single.log`). The `fix.patch`
  reverse-apply and re-apply both returned 0.
- **Deterministic.** The test injects its own events: it binds through `bindThroughMidiLearn()` with
  the synthetic control-change `makeCc(6, 40, 127)` (the same seam every other test in the file
  uses) and calls the public method directly. No timers, no sleeps, no threads, no wall clock: every
  assertion reads the port's own `std::atomic` counters, which are written synchronously by the call
  under test.
- **Fix at the cause and complete.** The cause is the unconditional `true` after the call; the port's
  gate is now consulted first. Callers checked: `processInEvent` (`MidiController.cpp:110`) and
  `setFeedbackEnabled` (`:216`) ignore the result and behave identically (the event was dropped
  before and is not built now - the same silence); `ControlCommandsController.cpp:429-445` measures
  `outputEventsWritten()` itself, so `controller.feedback`'s `written` field is unchanged; the test
  at `ControllerSurfaceTest.cpp:466` asserts `true` on a `Duplex` port and still passes. Sibling
  `MidiPort::setOutputPatch()` was left alone: its callers already combine its result with the port's
  mode (`ControlCommandsExternalDevice.cpp:243` and `:310`), so they stay correct.
- **No collateral damage.** No save/load attribute, model, port setting or event order changed; the
  only difference is a suppressed write that is no longer offered to the port, so
  `outputEventsOffered()` no longer counts a write the port would drop (`outputEventsWritten()` was
  already 0). No limit or check was added that could reject another caller. `MidiExportTest`,
  `MidiOutQueueTest`, `MidiClockTest` and `ControllerSurfaceReferenceTest` pass
  (`test-8-midi-family-built.log`), including the export path the finding's title names.
- **Undo and realtime.** No transaction, journal entry or command was added or changed
  (`sendFeedback()` mutates no project state), so undo is untouched; nothing new runs on the audio
  thread - the feedback write never did (it runs on the MIDI or GUI thread that calls it), and the
  added statement is a port-mode comparison, no allocation, free, lock, wait, log or signal.
- **Not ALREADY-FIXED and not FALSE-POSITIVE.** ALREADY-FIXED does not apply: at the base commit the
  unconditional `return true` was still there and the test above fails on it (`test-5-red-single.log`,
  `EXIT=1`). FALSE-POSITIVE does not apply either: the declaration's contract said "handed to the
  port's output path" (pre-fix `include/MidiController.h:97-107`), and the port's own code shows that
  is exactly what does not happen when it is not output-enabled - `MidiPort::processOutEvent()`
  increments only `outputEventsOffered` there and drops the event (`src/core/midi/MidiPort.cpp:202-206`,
  with `outputEventsWritten` incremented only inside the gate at `:222-223`). The finding is real and is
  now fixed.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails on this box at the branch tip, before
  and after this change: `./ControllerSurfaceTest TemplatesSaveListReadAndApply` -> `EXIT=1`
  (`test-2-single-template.log`), `saveTemplate()` returning FALSE. It is environmental: the store
  is `ConfigManager::userPresetsDir()` under `~/Documents/Zene Studio`, which does not exist in this
  sandbox (`ls: cannot access '/home/kruzzzzy/Documents/Zene Studio': No such file or directory`).
  The same failure is recorded in `docs/qwen-fixes-2026-10/cluster-new-p12-56.md:149-154`. Not fixed
  here: it is outside this cluster and fails for the same reason on the base.
- The `controller.feedback` command description (`src/core/ControlCommandsController.cpp:408-412`)
  says `written` reports whether the write "was handed to the port's output path", while the handler
  computes it from the `outputEventsWritten()` delta. Documentation drift, pre-existing, left alone
  because changing that string moves the `ControlCommandsSnapshot` canary.
