FIXED

### Cluster 5137 — MIDI controller settings race with incoming events

Verdict: FIXED (the finding is REAL; the earlier REAL-UNTESTED verdict is superseded by a
deterministic single-threaded regression test, see "Seam" below).

## The race, as it was (line numbers from `HEAD` = 8e48d6bd35)

`MidiController::processInEvent` runs on whatever thread delivered the event:
`MidiPort::processInEvent` (`src/core/midi/MidiPort.cpp:167,189`) forwards to it from
`MidiAlsaSeq::run` (`src/core/midi/MidiAlsaSeq.cpp:1064` for a control-change),
`MidiClientRaw::processParsedEvent` (`src/core/midi/MidiClient.cpp:327`), the WinMM input thread
(`src/core/midi/MidiWinMM.cpp:200,204`) and the Apple input proc (`src/core/midi/MidiApple.cpp:555`).
On that thread it read and wrote plain members:

- `src/core/midi/MidiController.cpp:96` — `if (m_softTakeoverEnabled && !m_softTakeoverCaptured && !softTakeoverCapturedBy(incoming))`
- `src/core/midi/MidiController.cpp:132,138-140` — `m_softTakeoverTarget`, `m_haveRawSample`, `m_previousRawValue`
- `src/core/midi/MidiController.cpp:144-149` — writes `m_previousRawValue`, `m_haveRawSample`, `m_softTakeoverCaptured`
- `src/core/midi/MidiController.cpp:102` — `if (m_feedbackEnabled)`, read *after* `emit valueChanged()` (`:100`)

The writers are all control-thread: `setSoftTakeoverEnabled` (`:163`), `setSoftTakeoverTarget`
(`:167`), `resetSoftTakeover` (`:174`), `setFeedbackEnabled` (`:174+`), `loadSettings` (`:287`),
reached from `src/core/ControlCommandsController.cpp:380,384,396,452`,
`src/core/ControlCommandsControllerMap.cpp:91-94`, `src/core/ControllerSurface.cpp:190,194,199`, the
GUI menu (`src/gui/MidiControllerMenu.cpp`) and a project load. Every one of those fields was a plain
`bool`/`float` (`include/MidiController.h:167-190` at HEAD: `:170-172` the takeover settings and the
captured flag, `:184-185` the raw sample, `:186` the feedback flag) with no atomic and no lock, so
"a user toggles feedback or takeover while MIDI input arrives" is a C++ data race on both sides of the
gate - and, on top of the undefined behaviour, a torn read: the event could act on the old
`enabled` and the new `target`, or re-read `m_feedbackEnabled` after a toggle it had already passed.

Not shown here: ThreadSanitizer does not run on this box (stated in the brief; `tests/run-mixer-concurrency-tsan.sh`
exists for the hosted lane). The fix is reasoned from the design, as the brief asks, and proven by the
behavioural consequence below rather than by a TSan report.

## What changed

1. `include/MidiController.h:84-94` documents the contract. The settings are per-field lock-free atomics
   (`:216-217` takeover flag and target, `:235` feedback flag), read and written with acquire/release.
2. The crossing gate (`captured`, `haveRawSample`, `previousRawValue`) is ONE packed 64-bit atomic
   (`Gate`, `:162-179`, `m_gate`, `:219-231`): the MIDI thread's update is a compare-exchange
   (`src/core/midi/MidiController.cpp:140-176`) and a re-arm is a single store
   (`include/MidiController.h:186-189`), so a re-arm is never half-applied and a captured flag is never
   lost against it. This is the same lock-free idiom the class already used for the value pair
   (`m_values`).
3. `processInEvent` reads the settings ONCE, at entry (`src/core/midi/MidiController.cpp:101-108`), and
   the event acts on that snapshot - the gate check (`:110-115`) and the feedback branch (`:122-125`)
   both use it. A toggle that lands while an event is in flight therefore takes effect from the NEXT
   event, never half way through this one.
4. `static_assert(std::atomic<float>::is_always_lock_free && std::atomic<bool>::is_always_lock_free, ...)`
   beside the existing 64-bit assertion (`src/core/midi/MidiController.cpp:46-50`): no lock is ever taken
   on the event path.
5. `saveSettings`/`loadSettings` write and read exactly the same attributes as before
   (`softtakeover`, `softtakeovertarget`, `feedback`, `feedbackmodebefore`,
   `feedbackoutputchannelbefore`); the re-arm still clears the crossing history, and resetting
   `previousRawValue` with it is behaviourally identical because `haveRawSample` is false until the next
   sample is recorded.

No control command was added, no undo step was added, and nothing new runs on the audio thread:
`updateValueBuffer()` is untouched, and the event path gains only atomic loads/stores/CAS (no
allocation, no lock, no logging, no wait).

## Seam the regression test uses (deterministic, single-threaded)

`Controller::valueChanged()` is emitted from inside `processInEvent`
(`src/core/midi/MidiController.cpp:120`). A `Qt::DirectConnection` runs the slot in the emitting thread,
i.e. *inside* the event, at the point the event announces the new value - so the slot is the control
thread toggling feedback while this very event is in flight. No second thread, no sleep, no wall clock:
the interleaving is fixed by the connection type. The assertion is read from the port's own counters
(`MidiPort::outputEventsOffered/offeredWritten`), which are relaxed atomics taken at the client boundary
and documented in `include/MidiPort.h`.

## Test matrix

| path | what proves it | result |
| --- | --- | --- |
| normal path, takeover off | `ControllerSurfaceTest::SoftTakeoverOffMovesOnTheFirstCc` | PASS (test-8.log) |
| normal path, gate armed | `SoftTakeoverWaitsForTheHardwareToCrossTheStoredValue`, `SoftTakeoverNeedsAnObservedCrossingNotTheFirstSample` (at-target capture, observed crossing, first-sample refusal) | PASS |
| reconfiguration | `DisablingFeedbackGivesThePortBack`, `TheSoftTakeoverTargetSurvivesTheProjectRoundTrip`, `SurfaceFlagsSurviveTheProjectRoundTrip`, `ControllerTemplateMenuTest`, `MidiControllerMenuTest` | PASS |
| failure / interleaving (the bug) | `AnEventUsesTheFeedbackSettingItStartedWith`, `AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent` | RED without the fix (test-5.log, EXIT=2), GREEN with it (test-6.log, EXIT=0) |
| exhaustion | no bounded resource is involved (no queue, no limit, no scratch buffer) - nothing to exhaust, stated rather than skipped | n/a |
| audio-thread constraints | `updateValueBuffer()` unchanged; the changed functions add no allocation/lock/log/wait; lock-freedom of the two atomic widths is a compile-time assertion | `static_assert`, build-3/build-5 EXIT=0 |
| platform build | `std::atomic<bool>/<float>/<uint64_t>` + `std::bit_cast` (C++20, already used in this file); no Qt API added, `<atomic> <bit> <cstdint>` were already included | builds on this box; hosted Qt 5 / MSVC untouched by the change |

## Commands and exit codes (all from this session; logs in `~/.config/kads/zene/state/runs/5137.r1/logs/`)

RED, before any product change (test file only):

```
cmake --build build --target ControllerSurfaceTest -j4                  # build-1.log EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure # test-1.log EXIT=8
    FAIL! AnEventUsesTheFeedbackSettingItStartedWith
        Actual 1, Expected 2   [ControllerSurfaceTest.cpp(410)]
    FAIL! AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent
        Actual 2, Expected 1   [ControllerSurfaceTest.cpp(448)]
```

The pre-existing `TemplatesSaveListReadAndApply` failure (see Other findings) is not mine; it fails on the
pristine HEAD tree too:

```
git show HEAD:tests/src/core/ControllerSurfaceTest.cpp > tests/src/core/ControllerSurfaceTest.cpp
cmake --build build --target ControllerSurfaceTest -j4                  # build-2.log EXIT=0
cd build/tests && ./ControllerSurfaceTest TemplatesSaveListReadAndApply  # test-3.log EXIT=1
    FAIL! 'surface.saveTemplate(kTemplate)' returned FALSE
```

GREEN with the fix:

```
cmake --build build --target zene ControllerSurfaceTest PresetBindingsTest MidiLearnTest \
  MidiLearnThreadTest UndoHonestyTest UndoHonestyStateTest ClipJoinRippleTest \
  MidiControllerMenuTest ControllerTemplateMenuTest -j4                  # build-3.log EXIT=0
cd build/tests && ctest -R '^(ControllerSurfaceTest|MidiLearnTest|MidiLearnThreadTest|PresetBindingsTest|UndoHonestyTest|UndoHonestyStateTest|ClipJoinRippleTest|MidiControllerMenuTest|ControllerTemplateMenuTest)$' --output-on-failure  # test-4.log EXIT=8
    8/9 pass; ControllerSurfaceTest: 19 passed, 1 failed - the pre-existing Templates failure above
```

Step 4b, the proof the test catches the bug:

```
git diff -- include/MidiController.h src/core/midi/MidiController.cpp > logs/fix.patch   # DIFF_EXIT=0
git apply -R logs/fix.patch                                                             # REVERT_EXIT=0
cmake --build build --target zene ControllerSurfaceTest -j4                             # build-4.log BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest AnEventUsesTheFeedbackSettingItStartedWith \
  AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent                                        # test-5.log TEST_EXIT=2 (both FAIL)
git apply logs/fix.patch                                                                # RESTORE_EXIT=0
cmake --build build --target zene ControllerSurfaceTest -j4                             # build-5.log BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest AnEventUsesTheFeedbackSettingItStartedWith \
  AnEventDoesNotPickUpFeedbackSwitchedOnMidEvent                                        # test-6.log TEST_EXIT=0 (both PASS)
```

Wider family after the restore (the ten targets that include `MidiController.h` plus the controller
command surface):

```
cmake --build build --target ControlSurfaceReferenceTest -j4                            # build-6.log BUILD_EXIT=0
cd build/tests && ctest -R '^(ControllerSurfaceTest|ControlSurfaceReferenceTest|MidiLearnTest|MidiLearnThreadTest|PresetBindingsTest|UndoHonestyTest|UndoHonestyStateTest|ClipJoinRippleTest|MidiControllerMenuTest|ControllerTemplateMenuTest)$' --output-on-failure  # test-8.log CTEST_EXIT=8 (9/10 pass, only the pre-existing failure)
```

Gates:

```
FEATURE_CHECK_LOG_DIR=logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>  # gates-1.log EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity ("no new item in your files") / file-length
  RESULT: PASS
```

## Self-check

**ASK 1 — the regression test fails with the product change reverted and passes with it (exit codes).**
Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild `build-4.log` EXIT=0, run `test-5.log`
**TEST_EXIT=2** (both new tests FAIL with the expected values). Restored: `git apply logs/fix.patch`
EXIT=0, rebuild `build-5.log` EXIT=0, same run `test-6.log` **TEST_EXIT=0** (both PASS). The binary is
the one rebuilt in the same command as the patch state, so no stale binary is involved.

**ASK 2 — the test is deterministic (no wall-clock timing, sleeps or races; name the seam).**
The seam is the `Qt::DirectConnection` on `Controller::valueChanged` (emitted inside `processInEvent`,
`src/core/midi/MidiController.cpp:120`): the toggle runs synchronously inside the event on the calling
thread, so the interleaving is fixed by construction. Nothing waits, sleeps or measures time; the
assertions are port counter deltas (`outputEventsOffered`) read after the call returns, in one thread.
A second thread is never started, so the test itself contains no race.

**ASK 3 — the fix is at the cause and complete; every caller and sibling checked.**
The cause is six unsynchronised shared members; all six are now covered (three per-field atomics, three
in the one packed gate word). The callers were walked and all go through the public API, whose
signatures are unchanged: `src/core/ControlCommandsController.cpp:380,384,396` (soft_takeover) and
`:452` (feedback), `src/core/ControlCommandsControllerMap.cpp:91-94` (mapping apply, which sets the
flag then the target - still the correct order, the target store still re-arms),
`src/core/ControllerSurface.cpp:190,194,199` (template apply), `src/gui/MidiControllerMenu.cpp`
(GUI toggles), `Controller::loadSettings`. `softTakeoverCaptured()` (used by
`ControlCommandsController.cpp:224` and the tests) now reads the packed word; the other getters read
their atomic. `saveSettings`/`loadSettings` were checked line by line against the old attributes and
are unchanged in what they write and accept. `MidiControllerMenuTest` (save/load of both flags),
`ControllerTemplateMenuTest`, `PresetBindingsTest`, `UndoHonestyTest`/`UndoHonestyStateTest` (the
`controller.soft_takeover` command and its undo) all pass (`test-8.log`).

**ASK 4 — no collateral damage: old projects and saved data load as before.**
The saved attributes are the same five, with the same names, types and defaults
(`softtakeover`, `softtakeovertarget`, `feedback`, `feedbackmodebefore`,
`feedbackoutputchannelbefore`); a project saved before `softtakeovertarget` existed still loads with a
target of 0.0 (the `attribute(..., "0")` default is untouched). The re-arm still clears the crossing
history; it now also zeroes the stored raw value, which is unobservable because `haveRawSample` is false
until the next sample is written. Proof: `TheSoftTakeoverTargetSurvivesTheProjectRoundTrip` and
`SurfaceFlagsSurviveTheProjectRoundTrip` (project round trip), `MidiControllerMenuTest`
(save/load), `DisablingFeedbackGivesThePortBack` (the port is still given back) - all PASS in
`test-8.log`. No limit or check was added anywhere.

**ASK 5 (ALREADY-FIXED / FALSE-POSITIVE evidence).** Not applicable: the verdict is FIXED.

**Sibling commands in command files I changed.** None: no `ControlCommands*` file is in the diff
(`git diff --stat`: `include/MidiController.h`, `src/core/midi/MidiController.cpp`,
`tests/src/core/ControllerSurfaceTest.cpp`, `tests/upstream-modifications.txt`), so the command
surface, its snapshot and the reversibility table are untouched.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails on this box for an environment reason,
  not a product one: `~/.local/share` is a read-only filesystem here
  (`mkdir -p ~/.local/share/zene/presets/controller-templates/` → `Read-only file system`, exit 1), so
  `ConfigManager`'s working dir cannot be created and `ControllerSurface::saveTemplate`
  (`src/core/ControllerSurface.cpp:115-137`) cannot open its `QSaveFile`. It fails identically on the
  pristine HEAD tree (`test-3.log`, EXIT=1) and with only that test selected, and redirecting
  `XDG_DATA_HOME` does not help (`test-7.log`, EXIT=1) because the path comes from
  `ConfigManager::workingDir()`, not `QStandardPaths`. Not fixed here: out of scope for cluster 5137.
- `MidiController::processInEvent` also reads the port's own models (`inputController()`,
  `inputChannel()`, `include/MidiPort.h`), which the control thread writes from the MIDI setup dialog.
  That is a different field family in a different class and is not part of this finding; it is listed
  here rather than changed.
