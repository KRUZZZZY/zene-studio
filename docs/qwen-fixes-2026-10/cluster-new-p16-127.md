FIXED

# Cluster new-p16-127: MIDI learn accepts out-of-range channel and controller numbers

## Verdict: REAL, fixed at the one entry point both delivery paths share

A MIDI control-change carries a zero-based channel 0..15. `MidiLearn::handleMidiEvent()` added one
to it without checking the wire range, so a malformed event shifted into a different MidiPort
channel. Both consequences the finding names were reproduced and measured in this session
(`test-1-red-midilearntest.log`, EXIT=8):

```
FAIL!  : MidiLearnTest::negativeMidiChannelDoesNotBind() '!bound && controller == nullptr'
        returned FALSE. (channel -1 bound MidiPort channel 0)
FAIL!  : MidiLearnTest::midiChannelAboveFifteenDoesNotBind() '!bound && controller == nullptr'
        returned FALSE. (channel 16 bound MidiPort channel 16)
```

- Channel -1 became MidiPort channel 0, which `MidiPort::processInEvent()` treats as "any channel"
  (`src/core/midi/MidiPort.cpp:169-171`: `inputChannel() == 0 || inputChannel()-1 == event.channel()`).
  The learned control then followed every MIDI channel, not the one the controller transmitted on.
- Channel 16 became 17 and was clamped back onto 16 by the port's own `IntModel` (range 0..16 at
  `src/core/midi/MidiPort.cpp:63`; `AutomatableModel::setValue()` stores `fittedValue(value)`,
  `src/core/AutomatableModel.cpp:495-533`). Port channel 16 is zero-based channel 15, so the
  binding was installed on a channel the message did not carry.

The cause was in `MidiLearn.cpp` alone: the conversion at `src/core/MidiLearn.cpp:232-235` (before
this change) had no range check, and the guard in `requestBinding()` used the payload field widths
`0xFF`/`0xFFFF` (`src/core/MidiLearn.cpp:71-72` before this change), so nothing could reject the
converted value either.

The controller-number half of the finding ("up to 65535") is not reachable through an event:
`MidiEvent::controllerNumber()` returns `param(0) & 0x7F` (`include/MidiEvent.h:153-156`), so a
`MidiEvent` can only carry 0..127. The 16-bit guard was a latent inconsistency, not a live defect.
It is now stated in MIDI ranges as well, and deliberately has no test: a test of that half would
pass without any fix, which is the wrong test. The finding as a whole is REAL because the channel
half is real and reproduced; it is fixed at the cause.

## The fix (`src/core/MidiLearn.cpp`)

1. `handleMidiEvent()` validates the event's zero-based channel before converting it
   (`src/core/MidiLearn.cpp:244-250`) and returns false for anything outside 0..15. That is the
   single entry point both delivery paths feed - the GUI-thread immediate bind and the
   MIDI-input-thread queued bind - so one check covers both. The learn stays armed and keeps its
   focus target, so the next control-change a wire can carry still binds.
2. The payload guard in `requestBinding()` now states MIDI ranges instead of bit widths
   (`src/core/MidiLearn.cpp:76-78` and `:205`): channel 1..16 in MidiPort's 1-based numbering
   (0 is "any channel" and must never be produced by a learn), controller 0..127.
3. `#include "Midi.h"` for `MidiChannelCount` / `MidiControllerCount` (`include/Midi.h:127-128`).

No header changed, so no other target needed recompiling for an interface change. On the MIDI
input thread the new work is two integer comparisons before the existing claim; `requestBinding()`
is still one compare-and-swap, with no allocation, no lock, no logging. No command was added and no
undo step exists in this path (`doc-figures` and the ControlCommandsSnapshot canary are untouched:
`tests/control-commands-snapshot.py` is not in any changed file).

## Regression tests

The new tests live in the two existing test files for the area (both already registered in
`tests/fork-sources.txt`) and share the `makeCc()` helper that feeds exactly what the MIDI clients
feed.

| File | Test | What it pins |
| --- | --- | --- |
| `tests/src/core/MidiLearnTest.cpp` | `negativeMidiChannelDoesNotBind` | channel -1 binds nothing, keeps the learn armed and focused, and channel 0 (the first legal one) still binds as port channel 1 |
| `tests/src/core/MidiLearnTest.cpp` | `midiChannelAboveFifteenDoesNotBind` | channels 16, 17 and 127 bind nothing and never reach the port's clamp; learn stays armed and focused |
| `tests/src/core/MidiLearnTest.cpp` | `highestMidiChannelAndControllerStillBind` | the no-over-rejection guard: channel 15 / controller 127 still bind, as port channel 16 / controller 127 |
| `tests/src/core/MidiLearnThreadTest.cpp` | `outOfRangeChannelIsNotQueuedForTheGuiThread` | the deferred path: the same channels delivered from a `std::thread` leave `hasPendingBinding()` false, do not disarm, and the next legal CC is queued and applied as port channel 16 |

Test matrix covered: normal path (existing `SyntheticCcBindsFocusedControl`, plus the boundary case
above), failure path (both new invalid-range tests, immediate and deferred), exhaustion /
reconfiguration (an invalid event leaves the learn armed and focused and a later valid event binds;
`setArmed(false)` + re-arm is part of the deferred test), audio-thread constraints (the check is two
integer comparisons on the input path; the existing `AudioPeriodDoesNotLearn` still passes), and
platform (no platform API, no new Qt API - `MidiChannelCount`/`MidiControllerCount` are plain
constants in `include/Midi.h`, so the Qt 5 / MSVC hosted builds see the same C++).

Determinism: no wall-clock timing, no sleeps. The immediate tests call `handleMidiEvent()` directly.
The deferred test joins its own `std::thread` before asserting (`deliverFromMidiInputThread()`,
`tests/src/core/MidiLearnThreadTest.cpp:75-84`) and stops the GUI bind timer first with
`MidiLearnGui::instance()->setArmed(false)`, so nothing drains the pending slot behind the
assertions. The seam it asserts on is `MidiLearn::hasPendingBinding()`.

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-127.r1/logs`)

| Step | Command | Log | Exit |
| --- | --- | --- | ---: |
| RED build (tests only, product untouched) | `cmake --build build --target MidiLearnTest MidiLearnThreadTest -j4` | `build-1-red.log` | 0 |
| RED | `cd build/tests && ctest -R '^MidiLearnTest$' --output-on-failure` | `test-1-red-midilearntest.log` | 8 |
| RED | `cd build/tests && ctest -R '^MidiLearnThreadTest$' --output-on-failure` | `test-2-red-midilearnthreadtest.log` | 8 |
| GREEN build | `cmake --build build --target zene MidiLearnTest MidiLearnThreadTest MidiLearnGuiTest -j4` | `build-2-green.log` | 0 |
| GREEN | `cd build/tests && ctest -R '^MidiLearnTest$' --output-on-failure` | `test-3-green-midilearntest.log` | 0 |
| GREEN | `cd build/tests && ctest -R '^MidiLearnThreadTest$' --output-on-failure` | `test-4-green-midilearnthreadtest.log` | 0 |
| Family | `cd build/tests && ctest -R '^(MidiLearnTest|MidiLearnThreadTest|MidiLearnGuiTest)$' --output-on-failure` | `test-5-green-family.log` | 0 (3/3) |
| Neighbours build | `cmake --build build --target ControlSuccessPathsTest PresetBindingsTest PresetBindingsGuiTest ControllerSurfaceTest MidiControllerMenuTest -j4` | `build-3-neighbours.log` | 0 |
| Neighbours | `cd build/tests && ctest -R '^(ControlSuccessPathsTest|PresetBindingsTest|PresetBindingsGuiTest|ControllerSurfaceTest|MidiControllerMenuTest)$' --output-on-failure` | `test-6-green-neighbours.log` | 8 (see "Other findings": 2 environmental failures, unrelated) |
| 4b: save the fix | `git diff -- src/core/MidiLearn.cpp > LOGS/fix.patch` | `fix.patch` (58 lines) | 0 |
| 4b: revert the fix | `git apply -R LOGS/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene MidiLearnTest MidiLearnThreadTest ControlSuccessPathsTest ControllerSurfaceTest -j4` | `build-4-reverted.log` | 0 |
| 4b: test must FAIL | `cd build/tests && ctest -R '^(MidiLearnTest|MidiLearnThreadTest)$' --output-on-failure` | `test-7-red-reverted.log` | 8 |
| 4b: neighbours pre-fix | `cd build/tests && ctest -R '^(ControlSuccessPathsTest|ControllerSurfaceTest)$' --output-on-failure` | `test-8-neighbours-reverted.log` | 8 (the same four environmental failures) |
| 4b: restore the fix | `git apply LOGS/fix.patch` | - | 0 |
| 4b rebuild | `cmake --build build --target zene MidiLearnTest MidiLearnThreadTest MidiLearnGuiTest -j4` | `build-5-restored.log` | 0 |
| 4b: test must PASS | `cd build/tests && ctest -R '^(MidiLearnTest|MidiLearnThreadTest|MidiLearnGuiTest)$' --output-on-failure` | `test-9-green-restored.log` | 0 (3/3) |
| Detail counts | `cd build/tests && ./MidiLearnTest` | `test-10-detail-midilearntest.log` | 0 (19 passed, 0 skipped) |
| Detail counts | `cd build/tests && ./MidiLearnThreadTest` | `test-11-detail-midilearnthreadtest.log` | 0 (9 passed, 0 skipped) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 (`RESULT: PASS`, 8/8 gates) |
| Commit | `git commit -m "fix(midi-learn): bind only channels a MIDI message can carry (cluster new-p16-127)"` | `commit-1.log` | 0 (`878a42abc`) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-127` | `submit-2.log` | 0 (`RESULT: PASS`, 5/5 checks PASS) |

The reverted run failed with exactly the two reported messages plus
`MidiLearnThreadTest::outOfRangeChannelIsNotQueuedForTheGuiThread() '!MidiLearn::instance()->hasPendingBinding()'
returned FALSE. (channel -1 was queued for the GUI thread)` (`test-7-red-reverted.log`), so the tests
catch the bug rather than a coincidence, and the restored run passed all three executable targets.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes, and measured in this session. Reverted: `ctest -R '^(MidiLearnTest|MidiLearnThreadTest)$'` →
  **EXIT=8**, `test-7-red-reverted.log` shows all three new assertions failing with the defect's own
  values (`channel -1 bound MidiPort channel 0`, `channel 16 bound MidiPort channel 16`, `channel -1
  was queued for the GUI thread`). Restored: same family → **EXIT=0**, 3/3 passed
  (`test-9-green-restored.log`). The first RED run happened before any product change at all
  (`test-1`, `test-2`, EXIT=8). The restore is byte-identical: `git apply` and `git apply -R` both
  exited 0, and `fix.patch` holds only `src/core/MidiLearn.cpp` (no test file).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** No sleep, no timer, no polling. Inputs are injected directly: `makeCc(channel,
  controller, value)` builds the `MidiEvent` the MIDI clients build, and `handleMidiEvent()` is
  called on the test thread (immediate path). The deferred case runs one `std::thread` and joins it
  before the first assertion, so the delivery has completed when the state is read; the GUI bind
  timer is stopped first via the product's own `MidiLearnGui::setArmed(false)`. The asserted seam is
  `MidiLearn::hasPendingBinding()` / `bindingCount()` / `MidiPort::inputChannel()`, all read after
  the join on the same thread that wrote them.
- **The fix is at the cause and complete: every caller and sibling checked and consistent.**
  - The immediate (GUI thread) and deferred (MIDI input thread) paths both branch out of the one
    validated site, `src/core/MidiLearn.cpp:244-250`; there is no second conversion of an event
    channel anywhere in the file.
  - `applyPendingBinding()` (`src/core/MidiLearn.cpp:287-289`) only reads the payload the validated
    `requestBinding()` wrote; `MidiLearnGui` never builds a channel, it only calls
    `applyPendingBinding()` on its timer (`src/gui/MidiLearnGui.cpp:74`).
  - `bindMidiController()` is the shared helper of three callers, and its documented contract stays
    "channel 1..16" (`include/MidiLearn.h:43-47`), so they are unchanged and not narrowed:
    `controller.map` (schema channel 1..16, controller 0..127 -
    `tools/mcp-zene-control/zene_control/commands_snapshot.json:8469-8478`),
    `ControllerSurface::applyBinding` (`src/core/ControllerSurface.cpp:182`, values read back from a
    port whose model range is 0..16) and the learn path itself.
  - `MidiEvent::controllerNumber()` masks with `0x7F`, so the controller half cannot arrive
    out of range; the packing guard now says so in MIDI terms instead of field widths.
- **No collateral damage: old projects and saved data still load as before, and the added check does
  not hit other callers that legitimately exceed it.** No serialisation code, format, model range or
  schema changed: `MidiPort::saveSettings`/`loadSettings` (`src/core/midi/MidiPort.cpp:230-236` and
  `:298-306`) are untouched and the port model still spans 0..16, so every saved binding (1..16,
  written by earlier builds) loads and behaves as before. The check only rejects values MIDI cannot
  carry, and the boundary is pinned from both sides: channel 15 / controller 127 still bind (port
  channel 16), channel 0 still binds (port channel 1). The neighbour suites that drive the same
  objects pass: `MidiLearnGuiTest`, `PresetBindingsTest`, `PresetBindingsGuiTest`,
  `MidiControllerMenuTest` (EXIT=0). `ControlSuccessPathsTest` and `ControllerSurfaceTest` fail four
  cases both with and without the fix for an environment reason (below), which is why they are not
  cited as collateral evidence.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line).** Not applicable; the
  verdict is FIXED and the pre-fix behaviour was reproduced twice in this session (the first RED run
  and the reverted 4b run).

## Other findings

- `ControlSuccessPathsTest` (3 cases) and `ControllerSurfaceTest` (`TemplatesSaveListReadAndApply`)
  fail in this environment because `/home/kruzzzzy/Documents` is mounted read-only (`touch
  /home/kruzzzzy/Documents/.write-probe` → `Read-only file system`, EXIT=1), so their
  `QDir().mkpath()` and controller-template writes under `/home/kruzzzzy/Documents/Zene Studio/`
  cannot succeed. The same four failures appear with the fix reverted
  (`test-8-neighbours-reverted.log`, EXIT=8) and with it applied (`test-6-green-neighbours.log`,
  EXIT=8): they are environmental, not collateral damage. Not fixed here (out of scope).
