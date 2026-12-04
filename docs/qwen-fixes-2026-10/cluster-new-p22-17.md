FIXED

# cluster new-p22-17 — `controller.soft_takeover` / `controller.feedback` recorded a transaction and marked the project modified even when nothing changed

Finding: *"unlike cueSend/playAllTakes, they always call setModified and append a transaction even when
enabled/target or feedback are unchanged"* — `src/core/ControlCommandsController.cpp` (line 354 as filed).

## Round 2 — the reviewer's send-back: feedback channel alignment

The send-back: *"Re-enabling feedback after the input channel changes leaves feedback on the previous
output channel because the submitted guard treats the call as a no-op — observed output channel 5
instead of 6."* It was **founded**, and it is a defect of round 1's guard, not of the finding:

- `MidiController::setFeedbackEnabled(true)` (`src/core/midi/MidiController.cpp:175-217`) performs up to
  **three** writes: the flag, the port's output mode (a port that is not output-enabled is moved to
  `Duplex`, `:202-208`), and the port's **output channel**, pointed at the channel the control receives on
  (`:210-215`) — without that, `MidiPort::processOutEvent` filters the write out as "not the channel the
  user selected".
- Round 1's guard (`wanted != wasEnabled || (wanted && !port.isOutputEnabled())`) only looked at the flag
  and the mode, so after the control was re-learned from channel 5 to 6 the port still sent the LED write
  on 5 while the guard reported `changed: false`. Reproduced here: `logs/test-1-red.log` —
  `Actual (controller->midiPort().outputChannel()): 5`, `Expected (6): 6`.

Two changes in this round, both in `src/core/ControlCommandsController.cpp`:

1. the decision now includes the channel alignment, as one helper,
   `feedbackWouldChange()` (`:464-471`): flag differs → change; disabling → no other write; otherwise
   `!port.isOutputEnabled() || (port.inputChannel() > 0 && port.outputChannel() != port.inputChannel())`,
   exactly the three conditions the setter itself tests;
2. the decision was moved out of the handler lambda (`:521`), because inlining the third condition had
   raised `registerControllerFeedback`'s CCN to **11** — over the gate's target of 10 — while the helper
   is 5 and the handler is 7. `tests/fork-sources.txt` / `tests/all-sources.txt` are unchanged (no new
   product file); only the two product functions moved.

The regression case `feedbackRealignsAnOutputChannelAfterInputChannelChanges` was added by the QA pass
that found this (`tests/src/core/ControlControllerNoOpTest.cpp:250-271`) and is kept **unchanged** here:
bind a control on channel 5, enable feedback (output channel 5), move the input channel to 6, re-enable —
the output channel must follow to 6, `changed` and `written` must be true, exactly one record, project
modified. It fails on the pre-alignment guard and passes with it (`logs/test-1-red.log` / `logs/test-2-green.log`).

## Verdict: REAL

The finding pointed at line 354, which by this branch had moved. At the branch head this work started
from (`8e48d6bd35`) the two handlers were:

- `src/core/ControlCommandsController.cpp:399` — `if (Engine::getSong() != nullptr) { Engine::getSong()->setModified(); }`
  in `registerControllerSoftTakeover`'s handler, reached on **every** successful call.
- `src/core/ControlCommandsController.cpp:402` — the unconditional
  `result.insert(QStringLiteral("__transaction"), softTakeoverTransaction(...))`.
- `src/core/ControlCommandsController.cpp:454` / `:463` — the same two lines in `registerControllerFeedback`.

The rule the two verbs were missing is the one their named siblings already state:

- `src/core/ControlCommandsCueMix.cpp:103` — `if (after == before) { return ControlResult::success(result); }`
  (and `:194` for `mixer.cue_master`);
- `src/core/ControlCommandsCompGroup.cpp:412` / `:420` — `if (previous != enabled)` guards the
  `setModified()` and the transaction of `comp.play_all_takes`.

The registry already has the seam for the consequence: a **snapshot-class** command that replies
`changed: false` and carries no `__transaction` records nothing
(`ControlRegistry::changedNothing`, `src/core/ControlRegistry.cpp:322`, and
`recordsItsOwnStep`, `:379`). `device.mpe_set` documents exactly this
(`src/core/ControlCommandsDevice.cpp:149`: "A value the flag already had changes nothing, so it takes NO
undo step: a step here would be the history's top entry, and the next control.undo would unwind the
no-op"). Both `controller.*` rows are `RC::Snapshot`
(`src/core/ControlReversibilityTableController.cpp:80` and `:91`), so the seam applies.

Two costs, both measured by the new test:

1. A call that changed nothing marked the project dirty, so a save rewrote an identical `<connection>`
   element and quitting asked about an unsaved change that did not exist.
2. The no-op became the newest transaction, so the next `control.undo` replayed it (its inverse carried
   the values the control already held) and the real change underneath stayed applied while the reply
   named a command as undone. `controller.feedback` additionally re-sent a feedback control-change on
   every repeated enable.

## The fix (at the cause, one honest step)

`src/core/ControlCommandsController.cpp` (only product file changed):

- new `SoftTakeoverRequest` / `readSoftTakeoverRequest()` (`:346-383`) — reads what the call asks for
  (flag, whether it writes the point at all, and the point it would leave, clamped the way
  `MidiController::setSoftTakeoverTarget()` clamps) **before** anything is written;
- `registerControllerSoftTakeover` (`:430-446`) — `changed = enabled differs || (retarget && target
  differs)`; the setters, `setModified()` and the transaction moved inside `if (changed)`;
- `registerControllerFeedback` (`:521`) — the decision is `feedbackWouldChange(*bound.controller, wanted)`
  (`:464-471`): the flag, the port mode (enabling borrows `MidiPort::Mode::Duplex`) **and** the port's
  output channel (enabling points it at the control's input channel, so a re-learned control is realigned).
  `setFeedbackEnabled()`, `setModified()` and the transaction moved inside `if (changed)`. `written` and
  `output_events_written` are the port's own counters, so a no-op answers `written: false` honestly;
- `controlStateSchema()` (`:258`) — declares the `changed` boolean both replies now carry, which is what
  `ControlRegistry::changedNothing()` reads.

Undo stays one step: a real change still records exactly one transaction (an `applies: command` inverse
for `soft_takeover`, the recorded command for `feedback`); a no-op records none. No control command was
added — no `registerCommand` call was added, removed or renamed, so the `ControlCommandsSnapshot` canary
(940 ids in the committed snapshot) is untouched. Nothing here runs
on the audio thread: both handlers are control-thread command handlers, and the only per-period code
they reach (`MidiPort::processOutEvent`) is not called at all on the no-op path.

## Test matrix

New regression file `tests/src/core/ControlControllerNoOpTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`), 6 slots, no sleeps, no clocks, no skips:

| case | path | proves |
|---|---|---|
| `aSoftTakeoverCallWithTheCurrentValuesRecordsNothing` | normal + no-op | flag+target already held → `changed:false`, no record, project clean; the first call in the same slot is the positive control (one record, modified, `changed:true`) |
| `aSoftTakeoverCallWithAnUnchangedDerivedTargetRecordsNothing` | no-op via the derived target | the `{enabled:true}`-only form (no `target`): the point is derived from the model, the second identical call derives the same point and records nothing |
| `aFeedbackCallWithTheCurrentValueRecordsNothing` | normal + no-op | re-enabling writes no feedback byte (`outputEventsWritten` unchanged, `written:false`), no record, clean |
| `feedbackRealignsAnOutputChannelAfterInputChannelChanges` | reconfiguration (round 2) | enable on channel 5, move the **input** channel to 6, re-enable: the port's output channel follows to 6, `changed` and `written` are true, exactly one record, project modified — the case a flag-and-mode-only guard turns into a false no-op |
| `aSoftTakeoverNoOpLeavesTheRealChangeAsTheNewestUndoStep` | undo/reconfiguration | `control.undo` after a no-op still takes back the REAL change (flag off, target back to its 0.0 default) |
| `aChangedFeedbackStillRecordsAStepAndGivesThePortModeBack` | positive control + reconfiguration | enable → +1 record, port Duplex; disable → +1 record, port back to Input |

Failure paths: the existing `ControllerSurfaceTest::DuplicateControlNamesAreRefusedNotResolvedToTheFirstBinding`
(refused, typed, nothing written) and `ControlSuccessPathsTest` still pass — see the family run.
Exhaustion: no new bound is introduced; the resolver, the clamp and the port bookkeeping are unchanged.
Platforms: the file uses Qt core + `QTEST_GUILESS_MAIN` only — no POSIX path, no Qt-6-only API
(`qFuzzyCompare`, `QJsonObject`, `QStringLiteral` are Qt 5.15-safe).

## Commands and exit codes — round 2 (from this session's logs)

```
LOG2=/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-17.r2/logs

git diff -- src/core/ControlCommandsController.cpp > $LOG2/fix.patch                EXIT=0
  (the final state: feedbackWouldChange + the move out of the handler lambda)
git diff -- src/core/ControlCommandsController.cpp > $LOG2/no-align.patch           EXIT=0
  (the same helper WITHOUT the output-channel clause = round 1's decision, the RED state)
cmake --build build --target zene ControlControllerNoOpTest -j4   logs/build-1-red.log    EXIT=0
cd build/tests && ctest -R '^ControlControllerNoOpTest$'          logs/test-1-red.log     EXIT=8   RED
    feedbackRealignsAnOutputChannelAfterInputChannelChanges: Actual outputChannel 5, Expected 6
    Totals: 7 passed, 1 failed  <-- only the channel case; the five round-1 cases pass
git apply -R $LOG2/no-align.patch                                                  EXIT=0
git apply $LOG2/fix.patch                                                          EXIT=0
cmake --build build --target zene ControlControllerNoOpTest -j4   logs/build-2-green.log  EXIT=0
cd build/tests && ctest -R '^ControlControllerNoOpTest$'          logs/test-2-green.log   EXIT=0   GREEN
    100% tests passed out of 1
cmake --build build --target <20 family tests> -j4                logs/build-3-family.log EXIT=0
cd build/tests && ctest -R '<the 21-test family>'                 logs/test-3-family.log  EXIT=8
    19/21 pass; the 2 failures are the same environmental ones as round 1 (read-only ~/.config)
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   logs/gates-1.log  EXIT=0
    PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
         no-tautology / doc-figures / complexity / file-length     RESULT: PASS
```

The reverse-apply pair in this round is `no-align.patch` (the side that matters): applying it back
reproduces the reviewer's exact failure, and re-applying `fix.patch` restores the alignment. Both
`git apply` commands returned 0, and the worktree was byte-identical to `fix.patch` afterwards
(`git diff` compared in-session).

## Commands and exit codes — round 1 (kept from that session's logs)

```
LOG=/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-17.r1/logs

cmake --build build --target cmake_check_build_system            logs/configure-2.log      EXIT=0
cmake --build build --target ControlControllerNoOpTest -j4       logs/build-1-red.log      EXIT=0
  (first attempt before the build system knew the target: "No rule to make target"
   EXIT=2 — logs/build-1-red.log, kept as the honest record of the failed try)
cd build/tests && ctest -R '^ControlControllerNoOpTest$'         logs/test-1-red.log       EXIT=8   RED
cd build/tests && ctest -R '^ControlControllerNoOpTest$'         logs/test-3-red.log       EXIT=8   RED (after the test's own compile fix)
cmake --build build --target zene ControlControllerNoOpTest -j4  logs/build-4-green.log    EXIT=0
cd build/tests && ctest -R '^ControlControllerNoOpTest$'         logs/test-4-green.log     EXIT=0   GREEN
cmake --build build --target <20 family tests> -j4               logs/build-6-family.log   EXIT=0
cd build/tests && ctest -R '<family>'                            logs/test-7-family.log    EXIT=8   (19/21 pass; 2 environmental, below)
```

Step 4b, the mechanical proof (`git diff` of the product file only, then reverse-apply):

```
cd <worktree>
git diff -- src/core/ControlCommandsController.cpp > $LOG/fix.patch     EXIT=0
git apply -R $LOG/fix.patch                                            EXIT=0
cmake --build build --target zene ControlControllerNoOpTest ControllerSurfaceTest ControlSuccessPathsTest -j4
                                                                       logs/build-8-reverted.log EXIT=0
cd build/tests && ctest -R '^(ControlControllerNoOpTest|ControllerSurfaceTest|ControlSuccessPathsTest)$'
                                                                       logs/test-8-reverted.log  EXIT=8
    ControlControllerNoOpTest  ***Failed  (4 of 5 cases)      <-- the test catches the bug
git apply $LOG/fix.patch                                               EXIT=0
cmake --build build --target zene ControlControllerNoOpTest -j4        logs/build-9-restored.log EXIT=0
cd build/tests && ctest -R '^(ControlControllerNoOpTest|ControllerSurfaceTest|ControlSuccessPathsTest)$'
                                                                       logs/test-9-restored.log  EXIT=8
    ControlControllerNoOpTest  Passed                          <-- and passes with it
```

The combined run's exit is 8 both times because of the two environmental failures below; the per-test
verdicts are what the two logs are for: `ControlControllerNoOpTest` **Failed** reverted, **Passed**
restored, and `ControllerSurfaceTest` / `ControlSuccessPathsTest` are byte-identical in both runs
(17/1 and 15/3, same assertions, same lines).

The same proof, with ONE command whose exit code is the verdict (run last, against the committed tree):

```
git apply -R $LOG/fix.patch                                                      EXIT=0
cmake --build build --target ControlControllerNoOpTest -j4      logs/build-10-red-single.log   EXIT=0
cd build/tests && ctest -R '^ControlControllerNoOpTest$' --output-on-failure
                                                                logs/test-10-red-single.log    EXIT=8   RED
git apply $LOG/fix.patch                                                         EXIT=0
cmake --build build --target zene ControlControllerNoOpTest -j4 logs/build-11-green-single.log EXIT=0
cd build/tests && ctest -R '^ControlControllerNoOpTest$' --output-on-failure
                                                                logs/test-11-green-single.log  EXIT=0   GREEN
```

Red: `***Failed`, `Totals: 3 passed, 4 failed` — the four no-op cases listed in the test matrix above.
Green: `Passed`, `100% tests passed out of 1`. `git status` is clean after the round trip.

Gates:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   logs/gates-2.log   EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length      RESULT: PASS
```

`logs/gates-1.log` (EXIT=1) is the first run, before the new test file was staged, when
`all-sources-reproduce` could not derive an untracked path — kept, not hidden.

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Round 1: `logs/test-8-reverted.log` EXIT=8 — `ControlControllerNoOpTest` Failed 4/5 (transaction count 3 vs
2; `control.undo replayed the no-op`; the missing `changed` field; the derived-target case), and
`logs/test-9-restored.log` / `logs/test-4-green.log` — Passed, EXIT=0. Round 2 (the channel alignment, the
side this send-back is about): `logs/test-1-red.log` EXIT=8 with the channel clause removed — the new case
reports `Actual (outputChannel): 5`, `Expected (6): 6` while the five round-1 cases still pass
(`Totals: 7 passed, 1 failed`) — and `logs/test-2-green.log` EXIT=0 with it restored
(`1/1 Test #713: ControlControllerNoOpTest ........ Passed`, `100% tests passed out of 1`).

**The test is deterministic: no wall-clock timing, sleeps or races.**
No `QTest::qWait`, no timer, no thread. The seams are: the retained record count and newest command from
`control.transactions`, `Song::isModified()` (reset with `noteProjectSaved()`), and `MidiPort`'s own
relaxed-atomic `outputEventsWritten()` counter. The takeover point is read from the bound model, not
hard-coded, and compared with `qFuzzyCompare`. The round-2 case sets the input channel through
`MidiPort::setInputChannel()` (the API MIDI learn uses) and then reads the output channel back — no
injected clock and no wait is involved: the handler is synchronous, so the state is settled when the call
returns.

**The fix is at the cause and complete: every caller and sibling was checked and stays consistent.**
Round 2 completed the cause: the feedback decision now mirrors all three writes
`MidiController::setFeedbackEnabled(true)` performs (flag, mode, output channel) in one helper,
`feedbackWouldChange()` (`:464-471`), instead of two of the three — the miss the reviewer caught. Both
directions of that channel rule are covered by tests: `feedbackRealignsAnOutputChannelAfterInputChannelChanges`
(realigns when the input moved) and `aFeedbackCallWithTheCurrentValueRecordsNothing` (still a no-op when
nothing moved, including the channel). The helper also keeps `registerControllerFeedback` at CCN 7 (it was
11 with the clause inlined; the gate's target is 10) and the file at 397 counted lines, so the complexity
and file-length gates report no new item (`logs/gates-1.log`).
Callers of the two commands: `src/gui/CommandLists.cpp:254-257` (Soft Takeover On/Off, Feedback On/Off —
always a real change), `src/gui/MidiControllerMenu.cpp:56-57` (a toggled action passes the flipped
value), `controller.map`'s inverse (`ControlCommandsControllerMap.cpp:180`, a different function). The
other path into the same setters — `Bindings`/`controller.map` (`ControlCommandsControllerMap.cpp:88-95`),
`controller.template_apply` (`ControllerSurface.cpp:182-200`), `MidiController::loadSettings` — call
`MidiController` directly and are untouched. Siblings in the same group keep their shape:
`controller.surface_state` (read-only), `controller.template_*` (file store), `controller.map/unmap`
(their own `setModified`, a separate question — see Other findings). `control.undo` needs no change: a
no-op simply leaves the previous real record on top, which is the pre-existing behaviour for every command
that records nothing.

**No collateral damage: old projects / saved data load as before; no new limit or check.**
Nothing on the load path changed — the `<connection>` attributes (`softtakeover`, `softtakeovertarget`,
`feedback`), `MidiController::loadSettings` and `MidiPort::saveSettings` are untouched, and
`controller.soft_takeover`/`feedback` still write the same fields through the same setters (the fix only
skips the write when it would be a no-op). No limit or range was added; the one comparison introduced
(`std::clamp` on an explicit `target`) copies the clamp `setSoftTakeoverTarget()` already applied, so no
caller that legitimately exceeded the range is rejected — the value is stored exactly as before.
The round-2 channel clause is a *widening* of the change decision, never a new refusal: a control whose
output channel deliberately differs from its input channel (a user pointing the LED at another channel)
is still realigned by `setFeedbackEnabled(true)` exactly as it was before round 1 — that call was always
made — and the only difference is that it is again recorded as the change it is. So the guard cannot turn
a state-changing call into a no-op; it can only stop recording calls that change nothing.
`ControllerSurfaceTest` (`SoftTakeoverChangesAreUndoneByControlUndo`,
`SurfaceFlagsSurviveTheProjectRoundTrip`, `FeedbackIsAMeasuredWriteToTheOutputClient`) and
`ControllerMappingEditorTest` (which drives the Soft Takeover On row and re-reads the row) pass unchanged.

**Sibling commands in the command files you changed — confirm each is consistent.**
`controller.surface_state` (read-only, unaffected), `controller.template_save/list/apply/delete`
(the template store is files outside the project and has its own `created > 0` / `existed` rules —
unaffected), `controller.map` / `controller.unmap` (they write a binding through `bindTo()`, never
through these handlers, and have their own single-step undo; their own unconditional `setModified` is a
different finding — see Other findings), `controller.script_start` / `controller.script_stop` /
`controller.script_state` (a different translation unit, `ControlCommandsControllerScripts.cpp`: device
state, not project state, `mutating = false`, no `setModified` and no transaction — they were not
touched and cannot be affected by a guard inside the two handlers' bodies). No other command in
`controller.*` reads `changed`.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code.**
Not applicable — the verdict is FIXED. The code that shows the defect is quoted at the top of this
report (`src/core/ControlCommandsController.cpp:399/402/454/463` at `8e48d6bd35`), and it was measured,
not inferred: `logs/test-8-reverted.log` fails on the unfixed product code and
`logs/test-9-restored.log` passes on the fixed one.

**Undo is one honest step and the reversibility class is unchanged.**
`controller.soft_takeover` stays `RC::Snapshot, reversible=true` with the paired-command inverse
(`ControlReversibilityTableController.cpp:80`); `controller.feedback` stays `RC::Snapshot,
reversible=false` (`:91`). A real change records exactly one transaction (asserted: `recordsBefore + 1`)
and `control.undo` unwinds the real change in one call (asserted). A no-op records zero.

**Nothing added runs on the audio thread.** The diff touches no `process*`/`play*`/`render*` function;
`readSoftTakeoverRequest` is a control-thread helper using `QJsonObject` and model accessors that already
ran in this handler. `ControlCommandsController.cpp` is not in any audio-path translation unit.

**Old projects still load and render as before.** No serialization code was touched; the family's
round-trip tests (`SurfaceFlagsSurviveTheProjectRoundTrip`, `TheSoftTakeoverTargetSurvivesTheProjectRoundTrip`,
`PresetBindingsTest`, `PresetBindingsGuiTest`, `MidiControllerMenuTest`) pass.

**Completeness: the edge cases tried.** (a) an explicit `target` equal to the current one; (b) no
`target`, the derived point equal to the current one; (c) a target *different* from the current one with
the same flag (a real change); (d) flag on but port not output-enabled (still a change, so the port is
repaired); (e) `enabled:false` twice; (f) the undo-after-a-no-op sequence. `enabled:false` twice and (c)
are covered by the same `changed` expression as (a)/(b); the family's
`ControllerSurfaceTest::DisablingFeedbackGivesThePortBack` covers the port-mode restoration on disable.

## Other findings

Not touched here, same class, different subject:

- `src/core/ControlCommandsControllerMap.cpp:174-193` — `mapControl()` calls
  `Engine::getSong()->setModified()` (`:190`) and appends a transaction (`:192`) unconditionally: it
  never compares the `MidiBinding` it is about to install with the one the model already has, so
  re-mapping an identical binding records a step that changed nothing.
- `controller.feedback`'s description still says "that port mode is serialized in the project, which is
  why this command records a transaction"; after this fix that is true only when it changes something.
  The description text is the agent-facing contract and is quoted by `docs/CAPABILITIES-0.3.0.md`, so it
  was left for a documentation pass rather than changed inside a bug fix.
- Two family tests fail on this box for a reason that predates this branch and is identical with the fix
  reverted: `ControllerSurfaceTest::TemplatesSaveListReadAndApply` and three cases of
  `ControlSuccessPathsTest` cannot write the user preset tree — `~/.config` is a read-only filesystem in
  this sandbox (`mkdir ~/.config/lmms` → `Read-only file system`). Three socket transcripts
  (`ControlSuccessPaths`, `ControlUndoStructuralTranscript`, `ControlReversibilityTranscript`) fail on
  plugins this build does not ship ("the LADSPA host plugin 'ladspaeffect' is not in this build",
  "plugin.load returned no instance id", "no import filter in this build").
