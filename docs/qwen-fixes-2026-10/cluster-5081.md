ALREADY-FIXED

Cluster 5081: Releasing a note used to learn a binding can trigger that new binding.

## Verdict evidence

The reported defect (learning press consumed without marking its release) is already fixed on this branch:

- `include/LaunchBindings.h:138` — `QSet<int> m_learnedNotesAwaitingRelease;  //!< channel * 128 + key -> ignore the consumed press's release` (per-instance UI-thread state, not persisted).
- `src/core/LaunchBindings.cpp:351-356` — learning branch: `if (!m_learning.isEmpty() && note.on) { learnNote(m_learning, note); m_learning = {}; m_learnedNotesAwaitingRelease.insert(held); return; }` records the learning press as consumed before returning.
- `src/core/LaunchBindings.cpp:358` — `if (!note.on && m_learnedNotesAwaitingRelease.remove(held)) { return; }` consumes the matching release before any `bindingFor()` lookup (line 360) or `release(binding)` call (line 366).
- Sibling guards verified consistent: `m_commandNotesHeld` guard at `src/core/LaunchBindings.cpp:332` in `applyTrigger`; `dispatchNoteCommand` defers to `applyNote` while learning is armed at line 338; normal release path at line 360 is preempted by the learned guard.
- Regression test `tests/src/core/RecordingPassTest.cpp:496` `learningANoteDoesNotReleaseAPlayingGateCell()`: launches a Gate slot, reaches `SlotPhase::Playing` (line 516), arms learning via `session.bind_learn` (lines 518-519), presses and releases key 60 via `applyNote` (lines 520-522), processes one scheduler block, and asserts the phase is still `Playing` (line 527). Deterministic: synchronously driven, no sleeps or wall-clock.

## Commands and exit codes (this session)

- Build (green, fix already in tree): `cmake --build build --target RecordingPassTest -j4` → EXIT=0 (`logs/build-1.log`)
- Test (green): `ctest -R '^RecordingPassTest$' --output-on-failure` from `build/tests` → EXIT=0, 1/1 passed (`logs/test-1.log`)
- Revert proof (guard lines removed from `src/core/LaunchBindings.cpp`, saved as `logs/fix.patch`): rebuild EXIT=0 (`logs/build-2.log`); test EXIT=8 (RED, `logs/test-red.log`) — confirms the regression test catches the bug.
- Restore (`git apply -R logs/fix.patch`): EXIT=0; working tree clean again. Rebuild EXIT=0 (`logs/build-3.log`); test EXIT=0 (`logs/test-green.log`).
- Gates: `python3 .../feature_check.py <worktree>` → EXIT=0, RESULT: PASS, all 8 items PASS (`logs/feature-check.log`).

No product code was changed by this unit; the fix landed in an earlier commit (`d8a5893cb9` per scout, ancestor of HEAD) and this unit verified it with a red/green proof.

## Self-check

- Regression test FAILS with product change reverted and PASSES with it: demonstrated above — with the two guard lines removed (`logs/fix.patch`), `ctest -R '^RecordingPassTest$'` exits 8 (`logs/test-red.log`); with the guard restored it exits 0 (`logs/test-green.log`).
- Deterministic, no wall-clock timing: the test drives `applyNote` and `scheduler.processAudio` synchronously with a fixed `SessionClockContext`; no sleeps, no timers, no races.
- Fix at the cause and complete: the guard sits in `LaunchBindings::applyNote` at the learning branch itself; both entry paths (`applyTrigger` line 333 for real MIDI, direct `applyNote` calls) reach it; the command-note sibling (`m_commandNotesHeld`, line 332) and the learning deferral (line 338) use the same consumed-press pattern and were read this session.
- No collateral damage: no product files changed by this unit (`git status` clean after restore); the guard is ephemeral per-instance state, not persisted, so old projects/saved data are unaffected; no new limits or checks added.
- ALREADY-FIXED verdict basis: `include/LaunchBindings.h:138` and `src/core/LaunchBindings.cpp:351-358` (quoted above) implement exactly the "record the learning press as consumed" fix the finding prescribes, and the regression test at `tests/src/core/RecordingPassTest.cpp:496` proves the behaviour.

## Other findings

None.
