FIXED

QA follow-up: the assigned output channel is now persisted while borrowed, so
changing the input channel before save/reload cannot change which output value
is considered feedback's. Older projects fall back to the loaded input channel.
The original report below describes the initial submission before this follow-up.

Cluster new-p16-117: "Disabling feedback can discard later port-setting edits".

## Verdict evidence

REAL. In `MidiController::setFeedbackEnabled(false)` the borrowed port settings were
restored unconditionally from the enable-time snapshot (`src/core/midi/MidiController.cpp`
before this fix, lines 183-192: `if (m_tookOverPortMode) { m_midiPort.setMode(m_modeBeforeFeedback); ... }`
and the equivalent output-channel block), with no comparison against the value feedback had
assigned and no way to learn about a later user edit: the snapshot was taken only at enable
time (:206-214), the constructor's only port wiring is `modeChanged -> updateName` (:47-48),
`MidiPort::setMode` emits no `modeChanged` (`src/core/midi/MidiPort.cpp:158-162`), and the
output channel is a plain journalled `IntModel` with no hook into `MidiController`. So: enable
feedback (mode -> Duplex, output channel -> input channel), user edits the output channel or
the mode, disable feedback -> the stale snapshot silently overwrites the user's edit.

## The fix

`src/core/midi/MidiController.cpp`, `include/MidiController.h` (snapshot block :198-201):

- Enable now also records the values feedback assigns: `m_modeAssignedByFeedback = Duplex`
  and `m_outputChannelAssignedByFeedback = inputChannel()`, beside the existing borrowed-value
  snapshots.
- Disable restores a borrowed setting only while the port still holds the assigned value
  (`m_midiPort.mode() == m_modeAssignedByFeedback`, `outputChannel() == m_outputChannelAssignedByFeedback`).
  A setting the user moved while feedback was on is left untouched; only its took-over flag is
  cleared, so no stale snapshot is saved or resurrected later. Compare-on-disable covers both
  edit paths (GUI readable/writable models via `updateMidiPortMode`, and direct
  `setMode()`/`setOutputChannel()`), which a signal-driven fix could not, since `setMode()`
  emits nothing.
- The assigned values are deliberately not persisted. `loadSettings` derives them
  (`Duplex`, and `inputChannel()` read from the just-loaded port) when it re-arms the took-over
  flags from `feedbackmodebefore`/`feedbackoutputchannelbefore`, so a project saved before
  this state existed loads and restores exactly as before (`MidiControllerMenuTest::feedbackTakeoverRestoresPortSettingsAfterReload` passes unchanged in behaviour).
- The enable side is untouched: a port already Duplex / already on the input channel is still
  left alone (`DisablingFeedbackGivesThePortBack`'s negative control still passes).

Realtime/undo/commands: the change is three plain comparisons and flag clears on the
GUI/control thread inside `setFeedbackEnabled`; nothing was added to
`processInEvent`/`processOutEvent` or the audio path, no allocation/lock/log. No control
command was added. When the user moved the setting, disable now writes nothing for it, so it
cannot create an extra journal step; the `controller.feedback` MCP inverse
(`ControlCommandsController.cpp:452`, re-calling `setFeedbackEnabled`) goes through the same
function and inherits the corrected behaviour.

## Regression tests

Added to the already-registered `tests/src/core/ControllerSurfaceTest.cpp`, next to
`DisablingFeedbackGivesThePortBack`:

- `DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn` — bind via MIDI learn
  (input channel 10), enable feedback (assert Duplex + output == input), user retargets the
  output channel to a third value, disable, assert the user's channel survives and the
  untouched mode is still returned to Input.
- `DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn` — same shape for the mode: user sets
  the mode to Output while feedback is on, disable, assert Output survives and the untouched
  output channel is still restored.

Deterministic: no sleeps, threads or timing.

## Commands and exits (LOGS = /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-117.r1/logs)

RED, test written before the fix was applied (build LOGS/build-1.log EXIT=0):

```
cd build/tests && QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn > LOGS/test-red-1.log 2>&1; echo EXIT=$?
EXIT=2   # channel: Actual 1 (enable-time snapshot) vs Expected 3 (userChannel); mode: Output check FALSE
```

Reverse-patch proof (step 4b):

```
git diff -- src/core/midi/MidiController.cpp include/MidiController.h > LOGS/fix.patch   # DIFF_EXIT=0
git apply -R LOGS/fix.patch                                                              # REVERSE_APPLY_EXIT=0
cmake --build build --target ControllerSurfaceTest MidiControllerMenuTest -j4 > LOGS/build-3-reverted.log 2>&1; echo EXIT=$?   # EXIT=0
QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn > LOGS/test-5-red-reverted.log 2>&1; echo EXIT=$?   # EXIT=2, both new tests FAIL
git apply LOGS/fix.patch                                                                  # FORWARD_APPLY_EXIT=0
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4 > LOGS/build-4-restored.log 2>&1; echo EXIT=$?   # EXIT=0
QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn DisablingFeedbackGivesThePortBack > LOGS/test-7-green-restored.log 2>&1; echo EXIT=$?   # EXIT=0, all PASS
```

Family runs with the fix (from build/tests):

- `ctest -R '^(ControllerSurfaceTest|MidiControllerMenuTest)$' --output-on-failure` > LOGS/test-8-family.log — EXIT=8; the only failure is `TemplatesSaveListReadAndApply` (see "Known unrelated failure" below). `MidiControllerMenuTest` passed.
- `QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackGivesThePortBack DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn FeedbackIsAMeasuredWriteToTheOutputClient SurfaceFlagsSurviveTheProjectRoundTrip` > LOGS/test-3-green-slots.log — EXIT=0, 7 passed.
- `ctest -R '^MidiControllerMenuTest$' --output-on-failure` > LOGS/test-4-menu.log — EXIT=0.
- `ctest -R '^(MidiLearnTest|MidiLearnThreadTest|PresetBindingsTest)$' --output-on-failure` > LOGS/test-9-family2.log — EXIT=0 (collateral: targets whose sources include `MidiController.h`).

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1; echo EXIT=$?
EXIT=0   # fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS
```

## Known unrelated failure (pre-existing, environmental)

`ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails in this sandbox with and without
the fix (`surface.saveTemplate(kTemplate)` returned FALSE, `src/core/ControllerSurface.cpp:115`):
it writes under `~/Documents/Zene Studio/presets/controller-templates/`, and `~/Documents` is a
read-only filesystem here (`mkdir -p "$HOME/Documents/Zene Studio"` -> MKDIR_EXIT=1,
`Read-only file system`). Proven identical without the fix in LOGS/test-6-reverted-full.log
(EXIT=8; the only failures are the two new regression tests and this one). The same failure is
recorded for other lanes in docs/qwen-fixes-2026-10/cluster-new-p12-56.md and cluster-new-p14-73.md.

## Registration

No new product file. `src/core/midi/MidiController.cpp` and `include/MidiController.h` are
inherited files already listed in `tests/upstream-modifications.txt`; both existing entries
(:682 header, :999 cpp) were extended with the new-p16-117 reason in this commit, file still
ends with a newline. `feature_check.py` reports `no-upstream-regression PASS`,
`fork-sources PASS`, `all-sources-reproduce PASS`.

## Self-check

Answers to the `?` items from `submit_check.py` (LOGS/submit-1.log: `RESULT: PASS - submit`,
EXIT=0; the five items below are answered with the evidence named):

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Yes. Reverted (`git apply -R LOGS/fix.patch`, REVERSE_APPLY_EXIT=0; rebuilt, EXIT=0):
   `QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn`
   -> LOGS/test-5-red-reverted.log, EXIT=2, both new tests FAIL (output channel Actual 1 vs
   Expected 3; mode reset to Input instead of the user's Output). Restored (`git apply`,
   FORWARD_APPLY_EXIT=0; rebuilt including `zene`, EXIT=0): same command plus
   `DisablingFeedbackGivesThePortBack` -> LOGS/test-7-green-restored.log, EXIT=0, all PASS.
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   Yes. Both new slots drive the bound controller synchronously in-process
   (`bindThroughMidiLearn`, `setFeedbackEnabled`, direct `setMode`/`setOutputChannel` calls,
   boolean/equality assertions). No sleeps, timers, threads, or injected timestamps are used;
   the only seam is the existing MIDI-learn binding helper and the public `MidiPort` setters.
3. **The fix is at the cause and complete: every caller and sibling checked.**
   The cause is the unconditional snapshot restore in `setFeedbackEnabled(false)`; the fix sits
   there and nowhere else. Siblings checked: enable side (unchanged — a port already Duplex /
   already on the input channel records no takeover, negative control in
   `DisablingFeedbackGivesThePortBack` passes); `saveSettings` (took-over flags already written
   correctly — a user-moved setting now simply clears its flag on disable, so the stale
   snapshot attributes are removed by the existing `:270-279` logic); `loadSettings` (derives
   the assigned values, see 4); the `controller.feedback` MCP handler
   (`ControlCommandsController.cpp:452`) and its inverse, which re-call `setFeedbackEnabled`
   and inherit the corrected behaviour; template/preset application paths
   (`ControllerSurface.cpp:199`, `ControlCommandsControllerMap.cpp:94`) call the enable side,
   untouched. `MidiLearnTest`, `MidiLearnThreadTest`, `PresetBindingsTest` (targets whose
   sources include `MidiController.h`) pass with the header change (LOGS/test-9-family2.log,
   EXIT=0). No control command added.
4. **No collateral damage: old projects load as before; no new limit hits other callers.**
   No limit or check was added. `loadSettings` derives the assigned mode (`Duplex`) and
   assigned channel (`inputChannel()` from the just-loaded port) from the same element that
   re-arms the took-over flags, so a project saved before this state existed — which carries
   only `feedbackmodebefore`/`feedbackoutputchannelbefore` — restores exactly as before;
   `MidiControllerMenuTest::feedbackTakeoverRestoresPortSettingsAfterReload` passes
   (LOGS/test-4-menu.log, EXIT=0). The only behavioural change is that a setting the user
   moved while feedback was on is no longer overwritten on disable.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED (REAL
   bug), established by the RED runs above on the unmodified code.

## Other findings

None observed in scope. (The pre-existing environmental `TemplatesSaveListReadAndApply`
failure above is listed for the record, not fixed here.)
