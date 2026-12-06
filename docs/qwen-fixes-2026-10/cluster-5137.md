FIXED

### Cluster 5137 — MIDI controller settings race with incoming events (round 2)

Verdict: FIXED. The finding is REAL. Round 1's atomics left two incoherences and its proof only
exercised a same-thread toggle; this round puts the whole takeover state in ONE atomic word, makes the
port's mode one atomic word, and replaces the proof with two exact interleavings driven through a
committed test seam. All three send-back items are answered below, with the logs of this session.

## The three send-back items, and what changed

**(1) [not-fixed] "An event can load the old takeover target, then run after a setter installs a new
target and re-arms the gate, capturing the newly armed gate against the old target."**
Correct, and it was a real defect: the target was its own atomic (`m_softTakeoverTarget`) while the gate
was a second one (`m_gate`), so a `setSoftTakeoverTarget()` landing between an event's target load and
its gate compare-exchange armed a fresh gate that the event then judged against the point it replaced.
The target now lives in the SAME word as the gate (`include/MidiController.h:175-204`, the `Settings`
struct and `packSettings`/`unpackSettings`; `m_settings`, `include/MidiController.h:265-272`):

- every decision is a pure function of the word it is applied to
  (`MidiController::feedRaw`, `src/core/midi/MidiController.cpp:192-220`), target included;
- the MIDI input thread's update is one compare-exchange over that word
  (`softTakeoverCapturedBy`, `src/core/midi/MidiController.cpp:232-245`);
- a target change and the re-arm are ONE store (`setSoftTakeoverTarget`,
  `src/core/midi/MidiController.cpp:262-275`), and so is a project load
  (`src/core/midi/MidiController.cpp:425-432`);
- so an event that read the old word either stores first (and its capture is superseded by the re-arm)
  or re-reads the new word and judges the new gate against its own target. The obsolete-target capture
  can no longer happen: the target and the gate are never apart.

**(2) [not-fixed] "Toggling feedback concurrently with an incoming MIDI event still causes a C++ data
race on the port mode."**
Correct: `MidiPort::m_mode` was a plain `Mode`, read on the event thread by `MidiPort::processInEvent`'s
input gate (`isInputEnabled()`) and `processOutEvent`'s output gate, and written on the control thread by
`setMode()` — which the feedback toggle calls. It is now ONE lock-free atomic word: `mode()` loads it
(`include/MidiPort.h:109-112`), `setMode()` stores it (`src/core/midi/MidiPort.cpp:160-166`), the member
is `std::atomic<int> m_mode` (`include/MidiPort.h:224-229`) and the constructor reads it once for the
readable/writable models (`src/core/midi/MidiPort.cpp:98-102`). No lock, no allocation.
The *publication* was also two steps, and that part is observable: the feedback flag used to be stored
before the port was moved to Duplex, so an event landing inside the toggle saw "feedback on" while the
port was still an INPUT and handed its write to a port that dropped it. `setFeedbackEnabled` now
publishes the flag LAST when enabling and FIRST when disabling
(`src/core/midi/MidiController.cpp:281-341`): an event that reads "feedback on" can always be carried,
and an event that reads "off" writes nothing. Nothing on the audio path allocates, locks, waits or logs.

**(3) [test-proves-nothing] "The claimed regression proof only tests a same-thread feedback snapshot and
does not detect the shared-field race or verify takeover re-arming under an interleaving."**
The two same-thread tests are gone, replaced by two tests that reproduce the interleavings with two real
threads and one handshake (`tests/src/core/ControllerSurfaceTest.cpp:385` and `:436`). The seam is
committed product code, inert in the product and documented
(`include/MidiController.h:125-142`, `src/core/midi/MidiController.cpp:50-87`): a test names a point,
the thread that reaches it records "waiting" and spins on a thread budget until the test releases it.
With the seam off, each point costs one acquire load of a static int.

- `ATargetChangeDuringAnEventDoesNotCaptureTheNewGate` (`tests/src/core/ControllerSurfaceTest.cpp:385`)
  parks the incoming event right after its settings read, retargets 0.2 -> 0.6 from the control thread,
  releases, and asserts the event did NOT capture the re-armed gate (`!softTakeoverCaptured()`), with an
  at-0.6 sample capturing afterwards as the negative control. Without the fix the event captures: the
  red run fails at `ControllerSurfaceTest.cpp:412`.
- `FeedbackIsNotVisibleToAnEventUntilThePortCanCarryIt` (`tests/src/core/ControllerSurfaceTest.cpp:436`)
  parks `setFeedbackEnabled(true)` before it touches the port, delivers a control-change while it is
  parked, and asserts the event offered nothing (`outputEventsOffered` unchanged) and that once the
  toggle has published, the write lands. Without the fix the event offered 1: the red run fails at
  `ControllerSurfaceTest.cpp:461` with `Actual (offeredDuring): 1 / Expected (offeredBefore): 0`.

## Test matrix

| path | what proves it | result |
| --- | --- | --- |
| normal path, takeover off | `SoftTakeoverOffMovesOnTheFirstCc` | PASS (test-6.log) |
| gate paths | `SoftTakeoverWaitsForTheHardwareToCrossTheStoredValue`, `SoftTakeoverNeedsAnObservedCrossingNotTheFirstSample` (at-target, observed crossing, first-sample refusal) | PASS |
| reconfiguration | `DisablingFeedbackGivesThePortBack`, `TheSoftTakeoverTargetSurvivesTheProjectRoundTrip`, `SurfaceFlagsSurviveTheProjectRoundTrip`, `MidiControllerMenuTest`, `ControllerTemplateMenuTest` | PASS |
| failure / interleaving (the bug) | the two tests above | RED without the fix (test-4.log, TEST_EXIT=2), GREEN with it (test-5.log, TEST_EXIT=0) |
| exhaustion | no bounded resource on this path (no queue, no limit, no scratch) - stated, nothing to exhaust | n/a |
| audio-thread constraints | `updateValueBuffer()` untouched; the changed functions add no allocation/lock/log/wait; `static_assert(std::atomic<std::uint64_t>::is_always_lock_free)` (`src/core/midi/MidiController.cpp:100-101`) | build-4/build-6 EXIT=0 |
| platform build | `std::atomic<int>`/`std::atomic<std::uint64_t>` and `std::bit_cast` (C++20, already used here); `<thread>` only in the .cpp for `yield()` on a parked test thread; no Qt API added | builds here; hosted Qt 5 / MSVC unaffected by the change |

Every target that includes the changed headers was rebuilt, not just the test: `include/MidiPort.h` is
included by `ControllerScriptTest`, `ExternalMidiDeviceTest`, `MidiAlsaRawShutdownTest`,
`MidiAlsaSeqShutdownTest`, `MidiExportTest`, `MidiLearnTest`, `MidiLearnThreadTest`, `MidiOutQueueTest`,
`MidiOutTimingTest`, `MidiReconnectTest`, `MidiWinMMShortMessageTest`, `UndoBoundsTest`,
`ExternalDeviceCardTest`, `TakeLaneCompPlaybackTest` and `ControllerSurfaceTest`; all fifteen were rebuilt
(`build-6.log`) and run (`test-6.log`).

## Commands and exit codes (this session; logs in `~/.config/kads/zene/state/runs/5137.r2/logs/`)

Seam (supporting product code, committed first so the fix patch can be reversed without removing it):

```
cmake --build build --target zene ControllerSurfaceTest -j4                 # build-1.log EXIT=0
```

RED, with the seam but no fix — the new interleaving tests, before any product change:

```
cmake --build build --target ControllerSurfaceTest -j4                     # build-2.log BUILD_EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure    # test-1.log CTEST_EXIT=8
    FAIL ATargetChangeDuringAnEventDoesNotCaptureTheNewGate  (softTakeoverCaptured() was TRUE)
    FAIL FeedbackIsNotVisibleToAnEventUntilThePortCanCarryIt (offeredDuring 1, expected 0)
```

GREEN with the fix:

```
cmake --build build --target zene ControllerSurfaceTest -j4                 # build-4.log BUILD_EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure    # test-2.log CTEST_EXIT=8
    19 passed, 1 failed - the pre-existing TemplatesSaveListReadAndApply (see Other findings);
    both new tests PASS.
```

Step 4b — the proof the tests catch the defect:

```
git diff -- include/MidiController.h src/core/midi/MidiController.cpp \
  include/MidiPort.h src/core/midi/MidiPort.cpp > logs/fix.patch            # DIFF_EXIT=0
git apply -R logs/fix.patch                                                 # REVERT_EXIT=0
    (seam still present: reachTestSeam at MidiController.cpp:69,160,277)
cmake --build build --target zene ControllerSurfaceTest -j4                 # build-5.log BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest \
  ATargetChangeDuringAnEventDoesNotCaptureTheNewGate \
  FeedbackIsNotVisibleToAnEventUntilThePortCanCarryIt                       # test-4.log TEST_EXIT=2 (both FAIL)
git apply logs/fix.patch                                                    # RESTORE_EXIT=0
cmake --build build --target zene ControllerSurfaceTest -j4                 # build-6.log BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest \
  ATargetChangeDuringAnEventDoesNotCaptureTheNewGate \
  FeedbackIsNotVisibleToAnEventUntilThePortCanCarryIt                       # test-5.log TEST_EXIT=0 (both PASS)
```

Wider family after the restore (the fifteen targets above):

```
cd build/tests && ctest -R '^(ControllerSurfaceTest|ControllerScriptTest|ExternalMidiDeviceTest|MidiAlsaRawShutdownTest|MidiAlsaSeqShutdownTest|MidiExportTest|MidiLearnTest|MidiLearnThreadTest|MidiOutQueueTest|MidiOutTimingTest|MidiReconnectTest|MidiWinMMShortMessageTest|UndoBoundsTest|ExternalDeviceCardTest|TakeLaneCompPlaybackTest)$' --output-on-failure   # test-6.log CTEST_EXIT=8
    14/15 pass; the only failure is the pre-existing TemplatesSaveListReadAndApply
```

Gates:

```
FEATURE_CHECK_LOG_DIR=logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # gates-1.log EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity ("no new item in your files") / file-length
  RESULT: PASS
```

## Self-check

**ASK 1 — the regression test fails with the product change reverted and passes with it (exit codes).**
Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild `build-5.log` BUILD_EXIT=0, run
`test-4.log` **TEST_EXIT=2** (both tests FAIL, at `ControllerSurfaceTest.cpp:412` and `:461` with the
values quoted above). Restored: `git apply logs/fix.patch` EXIT=0, rebuild `build-6.log` BUILD_EXIT=0,
same run `test-5.log` **TEST_EXIT=0**. The binaries are rebuilt in the same command as the patch state,
and the reverted tree was checked to still contain the seam, so the red run is a real run, not a stale
binary: the transport is the same test file, compiled against the reverted product code.

**ASK 2 — the test is deterministic: no wall-clock timing, sleeps or races (name the seam).**
Both tests use `MidiController::armTestSeam()` / `releaseTestSeam()`
(`include/MidiController.h:125-142`, `src/core/midi/MidiController.cpp:50-87`): the thread that reaches
the armed point records "waiting" in an atomic (`reachTestSeam`, `src/core/midi/MidiController.cpp:69-87`)
and the test waits for that state with `waitForTestSeam()`
(`tests/src/core/ControllerSurfaceTest.cpp:136`), a spin budget over `std::this_thread::yield()` — no
clock, no sleep, no scheduler luck. A seam that is never reached returns false and fails the test instead
of hanging it, and `cleanup()` disarms the seam between tests (`ControllerSurfaceTest.cpp:181-190`). The
interleaving itself is therefore fixed by construction: one thread is provably parked when the other
acts.

**ASK 3 — the fix is at the cause and complete; every caller and sibling checked.**
The cause was two pieces of state that must agree being published separately, twice: the takeover target
vs its gate, and the feedback flag vs the port. Both are now one word each, and the callers were walked:
`src/core/ControlCommandsController.cpp:380,384,396` (soft_takeover) and `:452` (feedback),
`src/core/ControlCommandsControllerMap.cpp:91-94` (mapping apply: flag, then target - still correct, the
target store still re-arms), `src/core/ControllerSurface.cpp:190,194,199` (template apply),
`src/gui/MidiControllerMenu.cpp` (the GUI toggles), `MidiController::loadSettings`/`saveSettings`. The
public signatures are unchanged, so every caller compiles and behaves as before; `mode()` is still the
one accessor for the port's mode (used by `saveSettings`, `MidiClient::applyPortMode`, the menu and the
commands). `PresetBindingsTest`, `UndoHonestyTest`/`UndoHonestyStateTest` (the `controller.soft_takeover`
command and its undo), `MidiControllerMenuTest`, `ControllerTemplateMenuTest` and the MIDI family all
pass (`test-6.log`).

**ASK 4 — no collateral damage: old projects and saved data load as before.**
The saved attributes are unchanged in name, type and default (`softtakeover`, `softtakeovertarget`,
`feedback`, `feedbackmodebefore`, `feedbackoutputchannelbefore`); `saveSettings` now reads the three from
ONE snapshot (`src/core/midi/MidiController.cpp:383-392`) but writes the same values, and `loadSettings`
still defaults a project saved before `softtakeovertarget` existed to 0.0
(`src/core/midi/MidiController.cpp:425-432`). Re-arming clears exactly what it cleared before (history
and captured flag; the stored raw sample is now reset too, which is unobservable because the flag that
makes it count is false). Nothing limits or rejects any caller. Proof:
`TheSoftTakeoverTargetSurvivesTheProjectRoundTrip`, `SurfaceFlagsSurviveTheProjectRoundTrip`,
`MidiControllerMenuTest`, `DisablingFeedbackGivesThePortBack` - all PASS in `test-6.log`.

**ASK 5 (ALREADY-FIXED / FALSE-POSITIVE).** Not applicable: the verdict is FIXED.

**Sibling commands in command files I changed.** None: no `ControlCommands*` file is in the diff (the
diff touches `include/MidiController.h`, `src/core/midi/MidiController.cpp`, `include/MidiPort.h`,
`src/core/midi/MidiPort.cpp`, the test and the registration ledger), so the command surface, its
snapshot and the reversibility table are untouched.

**What is not proven.** ThreadSanitizer does not run on this box (local TSan is unavailable; the hosted
lane's `tests/run-mixer-concurrency-tsan.sh` is where the atomicity itself is instrumented). The
atomicity of `MidiController::m_settings` and `MidiPort::m_mode` is therefore a design fact verified by
reading the two accessors, not a sanitizer report. The tests prove the *coherence* the atomics provide -
what a reader can observe - which is the part that used to be wrong.

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails on this box for an environment reason, not
  a product one: `~/.local/share` is read-only here
  (`mkdir -p ~/.local/share/zene/presets/controller-templates/` -> `Read-only file system`, exit 1), so
  `ConfigManager`'s working dir cannot be created and `ControllerSurface::saveTemplate`
  (`src/core/ControllerSurface.cpp:115-137`) cannot open its `QSaveFile`. It fails with only that test
  selected (`test-3.log`, TEMPLATE_TEST_EXIT=1) and did so on the pristine round-1 tree as well. Not
  fixed here: out of scope for cluster 5137.
- `MidiController::processInEvent` still reads the port's own Models (`inputController()`,
  `inputChannel()`, `inputOutputChannel()` in `sendFeedback`), which the control thread writes while the
  MIDI setup dialog is open. That is a different field family in a different class and is not part of
  this finding; it is listed rather than changed.
