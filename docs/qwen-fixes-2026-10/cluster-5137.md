FIXED

### Cluster 5137 — MIDI controller settings race with incoming events (round 3)

Verdict: FIXED. The finding is REAL: `MidiController`'s soft-takeover/feedback fields and
`MidiPort`'s mode were plain members read on the MIDI input thread (`MidiPort::processInEvent` ->
`MidiController::processInEvent`) and written on the control thread (the setters, a project load, and the
feedback toggle that rewrote the port's mode). Round 2 was sent back because the feedback toggle still
wrote the port's mode/channel/client state under the event path, and the proof did not establish it. This
round keeps the single-word takeover design and the atomic `m_mode`, and removes the cause: **feedback no
longer touches the port's mode, channel, or subscriptions at all.**

## What changed (round 3, on top of rounds 1-2)

- `MidiPort` has its own feedback write path that does not depend on `mode()` or the output channel:
  `setFeedbackWriteEnabled()`, `feedbackWriteEnabled()`, `writeFeedback()`, `isOutputCapable()`,
  `capabilityMode()` (`include/MidiPort.h`, `src/core/midi/MidiPort.cpp`). The write is gated on its own
  `std::atomic<bool> m_feedbackWrite`; counters (offered/written) are the same relaxed atomics as before.
- The output capability is requested **once per port**, not per toggle: the first
  `setFeedbackWriteEnabled(true)` does `m_feedbackOutputRequested.exchange(true)` and, only on the
  false->true edge, `m_midiClient->applyPortMode(this)`. The ALSA backend sizes the port's capabilities
  from `capabilityMode()` (mode widened by that request), WinMM/Apple keep the output side on
  `isOutputCapable()` (`src/core/midi/MidiAlsaSeq.cpp`, `MidiWinMM.cpp`, `MidiApple.cpp`). `mode()` itself
  is never written by feedback. A later toggle is one atomic store.
- `isInputEnabled()` / `isOutputEnabled()` take ONE load of the mode (`include/MidiPort.h`).
- `MidiController::setFeedbackEnabled` drives only the settings word and the port's gate (no `setMode`,
  no `setOutputChannel`) (`src/core/midi/MidiController.cpp`). `sendFeedback()` picks the control's own
  channel (input channel - 1; omni input falls back to the port's output channel) and carries it in the
  event, so the output channel is not rewritten for it.
- The borrow/restore fields (`m_modeBeforeFeedback`, `m_outputChannelBeforeFeedback`, `m_tookOverPortMode`,
  `m_tookOverPortChannel`) are deleted. `saveSettings` no longer writes `feedbackmodebefore` /
  `feedbackoutputchannelbefore`. `loadSettings` still reads the legacy `feedbackoutputchannelbefore`
  (`MidiController::releaseLegacyFeedbackBorrow`): the borrowed channel was saved as the port's own
  `outputchannel`, so it is given back once when the port still holds exactly the borrowed value (a channel
  edited since is left alone). The legacy `feedbackmodebefore` was never a restorable value (the borrowed
  mode was never persisted: `MidiPort::saveSettings` writes the readable/writable models, which the borrow
  did not touch), so it is accepted and ignored. `loadSettings` opens the port's gate to match the loaded
  `feedback` flag, so a loaded feedback control writes (before, a loaded Input port silently dropped it).
- `tests/upstream-modifications.txt`: the four round-2 entries were rewritten to describe the real change
  (settings word, feedback write path, removed borrow fields, the tests that hold them) and entries added
  for the three backend files.

## The three round-2 send-back items

**[not-fixed] old takeover target vs newly armed gate** — answered in round 2 and kept: target and gate are
ONE word (`Settings`/`m_settings`, `include/MidiController.h`), every decision is a pure function of the word
it is compare-exchanged against (`feedRaw`, `softTakeoverCapturedBy`), and a retarget plus re-arm is one
store (`setSoftTakeoverTarget`). Held by `ATargetChangeDuringAnEventDoesNotCaptureTheNewGate` (two real
threads, parked on the test seam right after the event's settings read).

**[not-fixed] feedback toggle vs port-mode read** — the toggle no longer writes the mode (or channel, or
anything the client holds) at all, and `m_mode` is `std::atomic<int>`. So there is no longer a shared field
the toggle and the event contend on. Held by `FeedbackToggledOffDuringAnEventLeavesThePortAlone`.

**[test-proves-nothing]** — restored the two deleted same-thread snapshot tests
(`AnEventUsesTheFeedbackSettingItStartedWith`, `AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent`), kept the
two interleaving tests, and added `FeedbackToggledOffDuringAnEventLeavesThePortAlone` plus
`FeedbackNeverChangesThePortModeOrChannel`.

## Existing tests whose contract this change necessarily replaces (flagged, not weakened)

Three pre-existing tests asserted the borrow itself (feedback on => `mode() == Duplex`, output channel
pointed at the input channel; feedback off => both restored). The diagnostic checkpoint for this round
directs removing the borrow, which makes those assertions impossible, so they were changed to assert the new
contract (mode and channel are *never* changed) with every other assertion kept:
`ControllerSurfaceTest::DisablingFeedbackGivesThePortBack` (now `FeedbackNeverChangesThePortModeOrChannel`),
`ControllerSurfaceTest::FeedbackIsAMeasuredWriteToTheOutputClient` (the Duplex/channel lines),
`ControllerSurfaceTest::TemplatesSaveListReadAndApply` (the Duplex line),
`MidiControllerMenuTest::feedbackTakeoverRestoresPortSettingsAfterReload` (now asserts the user's settings
survive the round trip) and a new `legacyFeedbackBorrowIsGivenBackOnLoad` covering the legacy attribute.
A reviewer who disagrees with dropping the borrow should reject this round on that point; it is the one
design decision here that came from the checkpoint rather than from the finding.

## Test matrix

| path | what proves it | result |
| --- | --- | --- |
| normal path | `FeedbackIsAMeasuredWriteToTheOutputClient` (write reaches the client on an Input port), `FeedbackNeverChangesThePortModeOrChannel` | PASS (green-test-2.log) |
| interleaving: retarget during event | `ATargetChangeDuringAnEventDoesNotCaptureTheNewGate` | PASS |
| interleaving: enable during event | `FeedbackIsNotVisibleToAnEventUntilItIsPublished`, `AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent` | PASS |
| interleaving: disable during event | `FeedbackToggledOffDuringAnEventLeavesThePortAlone` (mode, subscriptions, input delivery unchanged; late write meets a closed gate) | PASS |
| same-thread snapshot | `AnEventUsesTheFeedbackSettingItStartedWith`, `AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent` | PASS |
| reconfiguration / old projects | `MidiControllerMenuTest` (round trip, `legacyFeedbackBorrowIsGivenBackOnLoad`), `TheSoftTakeoverTargetSurvivesTheProjectRoundTrip`, `TemplatesSaveListReadAndApply` | PASS |
| exhaustion | no bounded resource on this path | n/a |
| audio-thread constraints | the event path adds only atomic loads/stores and `fetch_add`; `applyPortMode` (takes the ALSA mutex) runs on the CONTROL thread, once per port; `static_assert(is_always_lock_free)` in `MidiController.cpp` | build EXIT=0 |
| platform build | `std::atomic`, `std::bit_cast` (C++20, already used). **WinMM and Apple edits (`isOutputCapable()` in place of `isOutputEnabled()`) are one-token changes that cannot be compiled on this Linux box - unverified.** | n/a |

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/5137.r3/logs/`)

Environment: the template-save case needs a writable HOME, so ctest ran with `HOME`, `XDG_CONFIG_HOME` and
`XDG_DATA_HOME` pointing at a scratch dir under `$TMPDIR`.

```
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4        # green-build-1.log EXIT=0
cd build/tests && ctest -R '^(ControllerSurfaceTest|MidiControllerMenuTest)$'              # green-test-1.log EXIT=8 (default HOME: the stale-Duplex test,
                                                                                           #   fixed afterwards, + the known read-only-HOME template-save failure)
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest ControllerScriptTest ExternalMidiDeviceTest MidiAlsaRawShutdownTest MidiAlsaSeqShutdownTest MidiExportTest MidiLearnTest MidiLearnThreadTest MidiOutQueueTest MidiOutTimingTest MidiReconnectTest MidiWinMMShortMessageTest UndoBoundsTest ExternalDeviceCardTest TakeLaneCompPlaybackTest PresetBindingsTest ControlSuccessPathsTest ControllerTemplateMenuTest -j4   # green-build-2.log EXIT=0
cd build/tests && HOME=... ctest -R '^(<the same 19 tests>)$' --output-on-failure           # green-test-2.log EXIT=0 (100% tests passed out of 19)
```

Step 4b — the tests catch the defect (the product change reversed is the round-2 product code, which has the
seam and the test-facing API, so the test file builds unchanged):

```
git diff -- include/MidiController.h include/MidiPort.h src/core/midi/MidiController.cpp src/core/midi/MidiPort.cpp \
  src/core/midi/MidiAlsaSeq.cpp src/core/midi/MidiWinMM.cpp src/core/midi/MidiApple.cpp > logs/fix.patch   # DIFF_EXIT=0
git apply -R logs/fix.patch                                                                 # REVERT_EXIT=0
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4          # red-build-1.log EXIT=0
cd build/tests && HOME=... ctest -R '^(ControllerSurfaceTest|MidiControllerMenuTest)$' --output-on-failure   # red-test-1.log EXIT=8
    ControllerSurfaceTest: FeedbackNeverChangesThePortModeOrChannel (:357), FeedbackIsNotVisibleToAnEventUntilItIsPublished (:459),
      FeedbackToggledOffDuringAnEventLeavesThePortAlone (:488), AnEventUsesTheFeedbackSettingItStartedWith (:546),
      FeedbackIsAMeasuredWriteToTheOutputClient (:703), TemplatesSaveListReadAndApply (:784) - mode() was Duplex, not Input
    MidiControllerMenuTest: feedbackTakeoverRestoresPortSettingsAfterReload (:172, mode 3 != 1),
      legacyFeedbackBorrowIsGivenBackOnLoad (:213, outputChannel 7 != 3)
git apply logs/fix.patch                                                                    # RESTORE_EXIT=0
cmake --build build --target zene ControllerSurfaceTest MidiControllerMenuTest -j4          # green-build-4.log EXIT=0
cd build/tests && HOME=... ctest -R '^(ControllerSurfaceTest|MidiControllerMenuTest)$' --output-on-failure   # green-test-4.log EXIT=0 (100% passed out of 2)
```

Gates: `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 .../feature_check.py <worktree>` -> `gates-1.log`
GATES_EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity, file-length).

## Self-check

**ASK 1 — the regression test fails with the product change reversed and passes with it.** Reverted:
`red-test-1.log` EXIT=8 (eight test functions fail, listed above, with the build `red-build-1.log` EXIT=0 so
it is a behaviour failure, not a compile failure: the tests use only API present on the reversed tree -
`mode()`, `readablePorts()`, `isInputEnabled()`, `outputEvents*()` and the round-2 seam). Restored:
`green-test-4.log` EXIT=0.

**ASK 2 — deterministic.** No sleep or clock. The interleavings use `MidiController::armTestSeam()` /
`releaseTestSeam()` (`include/MidiController.h`, `src/core/midi/MidiController.cpp`): the thread reaching the
armed point records "waiting" and the test waits for that state with `waitForTestSeam()`, a spin budget over
`std::this_thread::yield()`. A never-reached seam fails the test rather than hanging it.

**ASK 3 — fix at the cause, siblings checked.** The cause was that feedback reached into shared state the
event path reads (the port's mode and channel). Callers of `setFeedbackEnabled`:
`ControlCommandsController.cpp:452`, `ControllerSurface.cpp` (template apply), `MidiControllerMenu.cpp`,
`ControlCommandsControllerMap.cpp`, `PresetBindings.cpp`, `MidiController::loadSettings` - all go through the
same function, so all use the new path. Readers of the port's mode: `MidiPort`'s gates, `saveSettings`,
`MidiClock.cpp:253`, `ControlCommandsExternalDevice.cpp`, and the three client `applyPortMode`s.

**ASK 4 — collateral damage.** Saved attributes `softtakeover`, `softtakeovertarget`, `feedback` are
unchanged. Behaviour that does change, and why it is the point: the port is no longer moved to Duplex by
feedback (the `controller.feedback` result's `mode` field now reports the real port mode; and `saveSettings`
no longer writes the two `feedback*before` attributes). A legacy project loads with its output channel given
back as described above. Nothing limits or rejects any caller.

**ASK 5 (ALREADY-FIXED / FALSE-POSITIVE).** Not applicable: the verdict is FIXED.

**What is not proven.** ThreadSanitizer does not run on this box. The absence of a data race is argued from
the design (no shared non-atomic field remains between the feedback toggle and the event path) and is held by
the observable proxy (`mode()`, the subscriptions and input delivery are unchanged by a toggle that lands
inside an in-flight event); it is not a sanitizer report. The WinMM and Apple edits are not compiled here.

## Other findings

- `src/core/ControlCommandsController.cpp:415-426`: the `controller.feedback` command description still says
  enabling feedback "moves the control's MIDI port to Duplex mode". That is now untrue. It is also part of
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`, so correcting it means regenerating that
  snapshot; I did not touch the command surface in a bug-fix unit. A follow-up should update the text and the
  snapshot together.
- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails with the default HOME on this box (read-only
  `~/.local/share`); it passes with a writable isolated HOME, as in the logs above. Unrelated to this change.
- `MidiController::processInEvent` still reads the port's own Models (`inputController()`, `inputChannel()`)
  on the event thread while the MIDI setup dialog can write them. Same pattern, different fields and class;
  not part of this finding. A narrow follow-up would mirror them into one atomic word like `m_mode`.

Delegation: Haiku ran every build and ctest run (green-build-1/2/4, green-test-1/2/4, red-build-1,
red-test-1) and summarised the logs; I checked the exit codes and the summary lines against the logs
myself. The design, the code, the tests, the patch apply/revert and this report are mine.
