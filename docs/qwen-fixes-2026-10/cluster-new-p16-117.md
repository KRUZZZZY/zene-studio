FIXED

Cluster new-p16-117: "Disabling feedback can discard later port-setting edits".
Round 2 (QA follow-up, commit 9f0bfea014, verified this session): the feedback-assigned
output channel is persisted while borrowed, so changing the input channel before
save/reload cannot change which output value counts as feedback's. Round-1 evidence is
kept below; the round-2 evidence is further down ("Round-2 QA follow-up evidence").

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

`src/core/midi/MidiController.cpp`, `include/MidiController.h`:

- Enable records the values feedback assigns: `m_modeAssignedByFeedback = Duplex` and
  `m_outputChannelAssignedByFeedback = inputChannel()`, beside the borrowed-value snapshots.
- Disable restores a borrowed setting only while the port still holds the assigned value
  (`m_midiPort.mode() == m_modeAssignedByFeedback`, `outputChannel() == m_outputChannelAssignedByFeedback`).
  A setting the user moved while feedback was on is left untouched; only its took-over flag is
  cleared, so no stale snapshot is saved or resurrected later. Compare-on-disable covers both
  edit paths (GUI readable/writable models via `updateMidiPortMode`, and direct
  `setMode()`/`setOutputChannel()`), which a signal-driven fix could not, since `setMode()`
  emits nothing.
- Round 2: the assigned output channel is persisted while borrowed
  (`feedbackoutputchannelassigned`, `saveSettings` at `MidiController.cpp:293`, removed with
  the other snapshot attribute when not borrowed at `:298`) and restored on load with range
  validation (`:341-347`). The input channel can change while feedback is on, so deriving the
  assigned channel from the loaded input channel on reload (the round-1 approach) misjudges
  which output value is feedback's after such an edit. Older projects have no such attribute
  and fall back to the loaded input channel (`:341`), the best available reconstruction. The
  assigned mode needs no attribute: feedback always assigns `Duplex` (`:327`).
- The enable side is untouched: a port already Duplex / already on the input channel is still
  left alone (`DisablingFeedbackGivesThePortBack`'s negative control still passes).

Realtime/undo/commands: the change is plain comparisons and flag clears on the GUI/control
thread inside `setFeedbackEnabled`, plus one integer attribute write/read in
`saveSettings`/`loadSettings`. Nothing was added to `processInEvent`/`processOutEvent` or the
audio path, no allocation/lock/log there. No control command was added. When the user moved
the setting, disable now writes nothing for it, so it cannot create an extra journal step;
the `controller.feedback` MCP inverse (`ControlCommandsController.cpp:452`, re-calling
`setFeedbackEnabled`) goes through the same function and inherits the corrected behaviour.

## Regression tests

- `tests/src/core/ControllerSurfaceTest.cpp` (round 1), next to `DisablingFeedbackGivesThePortBack`:
  - `DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn` — enable feedback, user
    retargets the output channel, disable, assert the user's channel survives and the
    untouched mode is still returned to Input.
  - `DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn` — user sets Output mode while
    feedback is on; disable keeps it and restores the untouched output channel.
- `tests/src/gui/MidiControllerMenuTest.cpp` (round 2, QA):
  - `feedbackReloadRemembersAssignedChannelAfterInputEdit` — input channel edited while
    feedback is on, save/reload, disable restores the untouched output channel; then a later
    output edit matching the NEW input channel survives disable after reload.
  - `feedbackTakeoverRestoresPortSettingsAfterReload` extended with the legacy block: the
    same saved element with `feedbackoutputchannelassigned` removed still restores via the
    fallback.

Deterministic: no sleeps, threads or timing; all driving is synchronous in-process setters
and `saveSettings`/`loadSettings` round-trips.

## Commands and exits — round 1 (LOGS = /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-117.r1/logs)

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

Gates (round 1): `python3 .../feature_check.py <worktree>` > LOGS/gates-1.log — EXIT=0, all eight PASS; re-run at the final commit (LOGS/gates-2.log) — EXIT=0.

## Round-2 QA follow-up evidence (LOGS2 = /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-117.r2/logs)

QA's commit `9f0bfea014` ("retain feedback assigned channel across reload") persists
`feedbackoutputchannelassigned` and adds `feedbackReloadRemembersAssignedChannelAfterInputEdit`.
Verified this session by swapping only the two product files (`git show 23324f4e17:...`,
the round-1 versions; QA's tests kept):

```
# tip (QA fix) — GREEN
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4 > LOGS2/build-1.log 2>&1; echo EXIT=$?   # EXIT=0
QT_QPA_PLATFORM=offscreen ./MidiControllerMenuTest feedbackTakeoverRestoresPortSettingsAfterReload feedbackReloadRemembersAssignedChannelAfterInputEdit > LOGS2/test-1-green-menu-slots.log 2>&1; echo EXIT=$?   # EXIT=0, both PASS

# round-1 product files restored over QA's tests — RED (the QA-reported failure)
git show 23324f4e17:src/core/midi/MidiController.cpp > LOGS2/tmp/MidiController.r1.cpp   # r2/tmp scratch, removed after use
git show 23324f4e17:include/MidiController.h > LOGS2/tmp/MidiController.r1.h
cp LOGS2/tmp/MidiController.r1.cpp src/core/midi/MidiController.cpp; cp LOGS2/tmp/MidiController.r1.h include/MidiController.h   # CP_EXIT=0
cmake --build build --target MidiControllerMenuTest -j4 > LOGS2/build-2-reverted.log 2>&1; echo EXIT=$?   # EXIT=0
QT_QPA_PLATFORM=offscreen ./MidiControllerMenuTest feedbackReloadRemembersAssignedChannelAfterInputEdit feedbackTakeoverRestoresPortSettingsAfterReload > LOGS2/test-2-red-menu-slots.log 2>&1; echo EXIT=$?
EXIT=1   # feedbackReloadRemembersAssignedChannelAfterInputEdit FAIL: Actual (reloaded.midiPort().outputChannel()) 7 vs Expected 3 at MidiControllerMenuTest.cpp:209 (the :203 compare on QA's submitted line numbering). The plain reload slot still passes.

# QA files restored (git checkout HEAD -- <both>, CHECKOUT_EXIT=0; md5 back to c6b0bacf...) — GREEN
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4 > LOGS2/build-3-restored.log 2>&1; echo EXIT=$?   # EXIT=0
QT_QPA_PLATFORM=offscreen ./MidiControllerMenuTest feedbackReloadRemembersAssignedChannelAfterInputEdit > LOGS2/test-3-green-menu-slot.log 2>&1; echo EXIT=$?   # EXIT=0, PASS
ctest -R '^(MidiControllerMenuTest|MidiLearnTest|MidiLearnThreadTest|PresetBindingsTest)$' --output-on-failure > LOGS2/test-4-family.log 2>&1; echo EXIT=$?   # EXIT=0, 4/4 passed
QT_QPA_PLATFORM=offscreen ./ControllerSurfaceTest DisablingFeedbackKeepsTheOutputChannelEditMadeWhileItWasOn DisablingFeedbackKeepsTheModeEditMadeWhileItWasOn DisablingFeedbackGivesThePortBack > LOGS2/test-6-surface-slots.log 2>&1; echo EXIT=$?   # EXIT=0, all PASS
ctest -R '^ControllerSurfaceTest$' --output-on-failure > LOGS2/test-5-surface.log 2>&1; echo EXIT=$?   # EXIT=8, sole failure TemplatesSaveListReadAndApply (environmental, below)
```

Gates (round 2): `python3 .../feature_check.py <worktree>` > LOGS2/gates-1.log — EXIT=0, all eight PASS.

## Known unrelated failure (pre-existing, environmental)

`ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails in this sandbox with and without
the fix (`surface.saveTemplate(kTemplate)` returned FALSE, `src/core/ControllerSurface.cpp:115`):
it writes under `~/Documents/Zene Studio/presets/controller-templates/`, and `~/Documents` is a
read-only filesystem here (`mkdir -p "$HOME/Documents/Zene Studio"` -> MKDIR_EXIT=1,
`Read-only file system`, round 1). Proven identical without the fix in round-1
LOGS/test-6-reverted-full.log (EXIT=8; the only failures are the then-new regression tests and
this one) and again in LOGS2/test-5-surface.log (EXIT=8, 20 passed / 1 failed, this slot only).
The same failure is recorded for other lanes in docs/qwen-fixes-2026-10/cluster-new-p12-56.md
and cluster-new-p14-73.md.

## Registration

No new product file. `src/core/midi/MidiController.cpp` and `include/MidiController.h` are
inherited files already listed in `tests/upstream-modifications.txt`; both entries (:682
header, :999 cpp) carry the new-p16-117 reason (round 1) and the cpp entry was extended with
the round-2 persisted-assigned-channel reason in this commit; file still ends with a newline.
`feature_check.py` reports `no-upstream-regression PASS`, `fork-sources PASS`,
`all-sources-reproduce PASS`.

## Self-check

Answers to the `?` items from `submit_check.py` (round-1 LOGS/submit-1.log and
LOGS/submit-2.log, both `RESULT: PASS - submit`, EXIT=0; the five items below are answered
with the evidence named — item 4 updated for round 2):

1. **The regression tests FAIL with the product change reverted and PASS with it.**
   Yes, in both rounds. Round 1: reverted product files -> LOGS/test-5-red-reverted.log
   EXIT=2 (both `DisablingFeedbackKeeps*` FAIL); restored -> LOGS/test-7-green-restored.log
   EXIT=0. Round 2: round-1 product files over QA's tests -> LOGS2/test-2-red-menu-slots.log
   EXIT=1 (`feedbackReloadRemembersAssignedChannelAfterInputEdit` FAIL, Actual 7 vs
   Expected 3); tip files restored -> LOGS2/test-3-green-menu-slot.log EXIT=0.
2. **Deterministic: no wall-clock timing, sleeps or races.**
   Yes. All slots drive the controller synchronously in-process (MIDI-learn bind helper,
   direct `MidiPort` setters, `setFeedbackEnabled`, `saveSettings`/`loadSettings`
   round-trips). No sleeps, timers, threads or injected timestamps are used.
3. **The fix is at the cause, complete: callers and siblings checked.**
   Siblings: enable side (unchanged; a port already Duplex / already on the input channel
   records no takeover — negative control in `DisablingFeedbackGivesThePortBack` passes);
   `saveSettings` (assigned channel written only while borrowed, removed otherwise,
   `MidiController.cpp:293`/`:298`); `loadSettings` (validated restore + fallback, `:332-350`);
   `controller.feedback` MCP handler and inverse (`ControlCommandsController.cpp:452`,
   re-calling `setFeedbackEnabled`) inherit the fix; template/preset paths
   (`ControllerSurface.cpp:199`, `ControlCommandsControllerMap.cpp:94`) use the untouched
   enable side. `MidiLearnTest`, `MidiLearnThreadTest`, `PresetBindingsTest` pass
   (LOGS2/test-4-family.log, EXIT=0). No control command added.
4. **No collateral damage: old projects load as before; no new limit hits other callers.**
   No limit or check was added. Round 2 persists `feedbackoutputchannelassigned` only while
   the channel is borrowed, and validates it on load (`1..MidiChannelCount`, else ignored).
   Projects saved before the attribute existed fall back to the loaded input channel
   (`MidiController.cpp:341`) — covered by the legacy block in
   `feedbackTakeoverRestoresPortSettingsAfterReload` (the saved element with the attribute
   removed still restores output channel 3; LOGS2/test-1-green-menu-slots.log EXIT=0). The
   only behavioural change is that a setting the user moved while feedback was on is no
   longer overwritten on disable.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict FIXED (REAL bug),
   established by the RED runs above on the unmodified code in both rounds.

## Other findings

None observed in scope. (The pre-existing environmental `TemplatesSaveListReadAndApply`
failure above is listed for the record, not fixed here.)
