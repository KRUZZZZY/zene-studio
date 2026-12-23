FIXED

# Cluster new-p17-74-port: repeated MIDI note-ons release a Gate cell too early

The finding is REAL on this branch. A second note-on for the same channel/key while the first
press is still held overwrote the one stored launcher entry, so the first note-off released the
Gate cell even though another press was still held. The port keeps this branch's newer
new-p16-96 stale-marker clearing while counting repeated presses in all three held-note
marker paths.

## Evidence (cause and fix)

Before the fix, on this branch at `b3003349e6`:

- `include/LaunchBindings.h:137` stored one binding per key in `QHash<int, QJsonObject> m_held`
  (no press count), and the learned/command markers were `QSet<int>` (`:138`, `:140`).
- `src/core/LaunchBindings.cpp` (pre-fix `applyNote`) did `m_held.insert(held, binding)` on every
  note-on and `m_held.take(held)` on the first note-off, so two note-ons followed by one note-off
  called `release(binding)` and stopped the Gate cell while the second press was still held.
- The sibling markers had the same shape: `m_learnedNotesAwaitingRelease.remove(held)` and
  `m_commandNotesHeld.remove(latch)` consumed the first release and let the second release fall
  through to the launcher binding, which released an already playing Gate cell.

The fix, at the cause:

- `include/LaunchBindings.h:144-152` stores `HeldBinding{binding, presses}` per key and uses
  `QHash<int, int>` press counts for `m_learnedNotesAwaitingRelease` and `m_commandNotesHeld`.
- `src/core/LaunchBindings.cpp:164-174` (`consumePress`) decrements a press count and reports
  whether nothing was held / the final press / a press remains.
- `src/core/LaunchBindings.cpp:343-348` (`applyTrigger`) consumes one command press per release.
- `src/core/LaunchBindings.cpp:352-363` (`dispatchNoteCommand`) increments the command press count
  on each note-on.
- `src/core/LaunchBindings.cpp:365-374` (`releaseHeldNote`) decrements the launcher press count and
  only calls `release(binding)` when the final matching release arrives.
- `src/core/LaunchBindings.cpp:376-403` (`applyNote`) counts learn-consumed presses, clears stale
  learned/command markers on a normal fresh press (preserving new-p16-96), and delegates note-on
  press recording to `pressNote()` at `:405-419`, which increments the existing key's count.
- `src/core/LaunchBindings.cpp:299-323` (`decode`) is untouched: all counting is UI-thread work in
  `applyTrigger`/`applyNote`, never on the MIDI or audio thread.

The change ports the accepted fix `b2ba6a43de` from `bugs/qwen-new-p17-74` onto this branch,
where new-p16-96 is already present. The fresh-press clearing is kept after the learn branch so a
learn-consumed repeated press is counted rather than dropping its earlier marker, while a later
normal launcher press still clears a stale lost-release marker.

## Test matrix

| Path | Check | Where |
| --- | --- | --- |
| normal | one note-on starts a Gate cell and its note-off stops it; a fresh press after release launches again | `RecordingPassGateReleaseTest::repeatedNoteOnsDoNotReleaseAGateCellEarly` (second half) and existing Gate tests |
| failure (reported bug) | note-on, note-on, note-off leaves the Gate cell `Playing`; the final note-off makes it `Idle` | `repeatedNoteOnsDoNotReleaseAGateCellEarly` |
| sibling: command             | two command-bound note-ons dispatch the command twice; neither release releases the playing Gate cell | `repeatedCommandNoteOnsDoNotReleaseAPlayingGateCell` |
| sibling: learned              | two learn-consumed note-ons leave the playing Gate cell untouched through both matching releases | `repeatedLearnedNoteOnsDoNotReleaseAPlayingGateCell` |
| exhaustion / bounds | only 16 channels x 128 keys exist; counts are per-key ints, no quota or allocation path is added on the audio thread | design review of `LaunchBindings.h:141-152` |
| reconfiguration | fresh press after the final release re-arms the binding (tested); stale lost-release markers are still cleared by a normal fresh press | `repeatedNoteOnsDoNotReleaseAGateCellEarly` + existing `aLost*` tests |
| audio thread | `decode()` remains allocation-free; counting is in UI-thread `applyTrigger`/`applyNote` only | diff + `LaunchBindings.cpp:299-323` |
| supported platforms | C++20/Qt core `QHash`/`QJsonObject` only, no Qt-6-only API added | Linux build and tests below |

Determinism: the tests stop the audio device and drive `SessionScheduler::processAudio()` with a
fixed `SessionClockContext` (4 frames/tick, 16-frame periods, transport running), and call
`LaunchBindings::applyNote/applyTrigger` synchronously. No sleeps, timers, wall clock or threads.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-74-port.r2/logs/`.
All ctest commands were run from `build/tests`; builds from the worktree root.

| Step | Exact command | EXIT | Log |
| --- | --- | ---: | --- |
| RED build (tests added, product unmodified) | `cmake --build build --target RecordingPassGateReleaseTest -j4` | 0 | `build-1.log` |
| RED test | `ctest -R '^RecordingPassGateReleaseTest$' --output-on-failure` | **8** | `test-1-red.log` — 4 passed, 3 failed: each new test got `0` (Idle) vs `2` (Playing) at lines 233, 277, 316 |
| GREEN build | `cmake --build build --target zene RecordingPassGateReleaseTest -j4` | 0 | `build-2.log` |
| GREEN test | `ctest -R '^RecordingPassGateReleaseTest$' --output-on-failure` | **0** | `test-2-green.log` — 1/1 passed |
| Family build attempt (missing script test target) | `cmake --build build --target ... ControlCommandsSnapshot ReversibilityContractTest -j4` | 2 | `build-3-family.log` — only failure: `No rule to make target 'ControlCommandsSnapshot'` (it is a ctest, not a target) |
| Remaining family target | `cmake --build build --target ReversibilityContractTest -j4` | 0 | `build-4-reversibility.log` |
| Family test | `ctest -R '^(RecordingPassGateReleaseTest\|RecordingPassTest\|MidiCommandBindingsTest\|MidiCommandBindingsGuiTest\|MidiBindingUndoTest\|MidiWorkflowBindingsTest\|MidiWorkflowBindingsGuiTest\|PerformViewTest\|SessionPerformTest\|SessionSchedulerTest\|SessionSchedulerRenderTest\|ControlCommandsSnapshot\|ReversibilityContractTest)$' --output-on-failure` | **0** | `test-3-family.log` — 13/13 passed |
| Gates first run | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gates-1.log` — complexity FAIL: `applyNote` CCN 11 |
| Complexity fix build | `cmake --build build --target zene RecordingPassGateReleaseTest -j4` | 0 | `build-7-complexity-fix.log` |
| Complexity fix test | `ctest -R '^RecordingPassGateReleaseTest$' --output-on-failure` | 0 | `test-7-green-after-refactor.log` |
| Gates final | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-74-port` | **0** | `gates-2.log` — all 8 rows PASS (`RESULT: PASS`) |
| 4b save product patch | `git diff -- include/LaunchBindings.h src/core/LaunchBindings.cpp > logs/fix.patch` | 0 | `fix.patch` (159 lines); `proof-1-save-reverse.log` |
| 4b reverse product patch | `git apply -R logs/fix.patch` | 0 | `proof-1-save-reverse.log` |
| 4b reverted build | `cmake --build build --target zene RecordingPassGateReleaseTest -j4` | 0 | `build-8-reverted-final.log` |
| 4b reverted test | `ctest -R '^RecordingPassGateReleaseTest$' --output-on-failure` | **8** | `test-8-red-final.log` — same 3 failures at lines 233, 277, 316 |
| 4b restore patch | `git apply logs/fix.patch` | 0 | `proof-2-restore.log` |
| 4b restored build | `cmake --build build --target zene RecordingPassGateReleaseTest RecordingPassTest MidiCommandBindingsTest MidiCommandBindingsGuiTest MidiBindingUndoTest MidiWorkflowBindingsTest MidiWorkflowBindingsGuiTest PerformViewTest SessionPerformTest SessionSchedulerTest SessionSchedulerRenderTest ReversibilityContractTest -j4` | 0 | `build-9-family-final.log` |
| 4b restored test | `ctest -R '^RecordingPassGateReleaseTest$' --output-on-failure` | **0** | `test-9-green-final.log` |
| Final family test | same 13-test ctest regex as above | **0** | `test-10-family-final.log` — 13/13 passed |
| Direct binary | `./RecordingPassGateReleaseTest` | **0** | `test-11-direct-final.log` — `Totals: 7 passed, 0 failed, 0 skipped, 0 blacklisted` |

## Self-check

- **Regression test fails with the product change reverted and passes with it.** Verified twice;
  final proof is the 4b rows above: `git apply -R logs/fix.patch` (EXIT=0) -> rebuild
  `build-8-reverted-final.log` (EXIT=0) -> ctest `test-8-red-final.log` (EXIT=8, three new tests fail
  with Idle 0 vs Playing 2). `git apply logs/fix.patch` (EXIT=0) -> rebuild
  `build-9-family-final.log` (EXIT=0) -> ctest `test-9-green-final.log` (EXIT=0) and direct binary
  `test-11-direct-final.log` (EXIT=0, 7 passed, 0 failed, 0 skipped).
- **The tests are deterministic.** No `qWait`, sleep, timer or thread: audio device stopped,
  `SessionScheduler::processAudio` driven with an injected `SessionClockContext`, and
  `LaunchBindings::applyNote`/`applyTrigger` called synchronously.
- **Fix at the cause and complete.** The launcher press map, learn-consumed marker, and
  command-consumed marker are all counted (`LaunchBindings.h:141-152`,
  `LaunchBindings.cpp:164-174, 343-419`). Every caller of those markers was inspected:
  `applyTrigger`, `dispatchNoteCommand`, `applyNote`, `releaseHeldNote`, `pressNote`. The
  CC sweep latch `m_controlsHigh` is intentionally unchanged (one activation per 1..127 sweep,
  rearmed at 0).
- **No collateral damage.** No project/save format, schema, command or undo path changed. A
  single press/release behaves as before; a repeated press still dispatches/launches as before
  and only its release timing is counted. The new-p16-96 lost-release tests still pass
  (`aLostLearnedReleaseDoesNotStickTheNextGatePress`,
  `aLostCommandReleaseDoesNotStickTheNextGatePress`, and the existing learning test) alongside the
  three new regressions in the same 7-slot binary.
- **Realtime, undo and commands.** All counting is on the UI thread in `applyTrigger`/`applyNote`;
  `decode()` on the MIDI thread is untouched and allocates/locks nothing. No control command was
  added and the `ControlCommandsSnapshot` ctest passes in the 13-test family. Local TSan does not
  run on this box; the marker state is UI-thread-only by design.
- **Registration and gates.** No new product or test file was added; the three changed files were
  already in `tests/fork-sources.txt` and `tests/all-sources.txt`. Final `feature_check.py` exits 0
  with all 8 gates PASS (`gates-2.log`), including complexity and file-length ("no new item in your
  files").
- **Verdict evidence.** The verdict is FIXED. Pre-fix cause: `include/LaunchBindings.h` (at
  `b3003349e6`) had `QHash<int, QJsonObject> m_held` and `QSet<int>` markers; the current fixed
  lines and the RED logs `test-1-red.log` / `test-8-red-final.log` show the defect. No
  ALREADY-FIXED or FALSE-POSITIVE claim is made.

## Other findings

None.
