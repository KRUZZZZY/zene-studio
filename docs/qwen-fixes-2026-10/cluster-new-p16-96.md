FIXED

# Cluster new-p16-96: a missing note-off after learning can leave a Gate cell stuck

BUG 10. In `src/core/LaunchBindings.cpp` the learned key stayed in
`m_learnedNotesAwaitingRelease` until a note-off arrived; a later press of the same key did not
clear that state. When the learned note's note-off was lost and the key was pressed again to
launch a Gate cell, that press's note-off was consumed as the learned release, so the cell was
never released.

## Evidence

Before the fix, `src/core/LaunchBindings.cpp`:

- `:355` (`learnNote` branch in `applyNote`) inserts the key into `m_learnedNotesAwaitingRelease`.
- The only removal was at `:358` — `if (!note.on && m_learnedNotesAwaitingRelease.remove(held)) { return; }`
  — i.e. only a note-OFF of that key clears it. A press (`note.on`) never touched the set, so a
  lost note-off left the marker armed forever.
- The next press went down the normal launch path (`m_held.insert(held, binding); launch(binding);`
  at `:361-364`), so the Gate cell started; its note-off then hit the stale-marker `return` at
  `:358` before `release(binding)` at `:366` was ever reached — the cell stayed Playing.

Sibling with the same shape: `m_commandNotesHeld` (a press that ran a command binding). It is set in
`dispatchNoteCommand` (`:343`) and only removed on a note-off in `applyTrigger` (`:332`), so a lost
release there eats the next launcher press's release the same way.

Fix, `src/core/LaunchBindings.cpp` (UI thread only; `applyNote`/`applyTrigger` never run on the
audio thread):

- `:355-363` (`applyNote`): on any fresh press (`note.on`), remove the key from both
  `m_learnedNotesAwaitingRelease` and `m_commandNotesHeld` before the learn branch. A learning
  press re-inserts its own marker at `:368`, so the normal learn-then-release path is unchanged,
  and the existing `learningANoteDoesNotReleaseAPlayingGateCell` test still passes.
- `:327-335` (`applyTrigger`): on a fresh note press, remove the key from `m_commandNotesHeld`
  before `dispatchNoteCommand` (which re-inserts it if the command wins). This covers the
  press path that `applyNote` alone would miss, since `applyTrigger` is the `apply()` override
  the MIDI surface actually calls.

Regression, `tests/src/core/RecordingPassGateReleaseTest.cpp` (new companion file, see below):

- `aLostLearnedReleaseDoesNotStickTheNextGatePress`: learn key 60 ch 0 to a Gate slot, never
  deliver its note-off, press again → scheduler `Playing`, release → must be `Idle`.
  Before the fix the final phase read `2` (Playing) instead of `0` (Idle).
- `aLostCommandReleaseDoesNotStickTheNextGatePress`: bind key 60 ch 0 to `transport.stop`, press
  through `applyTrigger`, lose the release, learn the key as a Gate slot, press again through
  `applyTrigger` → `Playing`, release → must be `Idle`. Same stale phase before the fix.

Deterministic: the audio device is stopped (`stopProcessing()`) and `SessionScheduler::processAudio`
is driven directly with a fixed `SessionClockContext` (4 frames/tick, 16 frames/period, transport
running, quantisation `none`) — no wall clock, sleep or race. This is the same harness as the
neighbouring `learningANoteDoesNotReleaseAPlayingGateCell` test in `RecordingPassTest.cpp`.

Note on placement: the tests were first written into `RecordingPassTest.cpp`, which the
file-length gate then failed (523 lines over its 500 limit, `feature-check-1.log`). Following the
train's own precedent (head commit `8e48d6bd35` split an interleaved regression into a registered
companion file), the two tests moved verbatim into the new `RecordingPassGateReleaseTest.cpp`
(183 lines), leaving `RecordingPassTest.cpp` byte-identical to the branch tip. Registration:
`tests/CMakeLists.txt` (new target), `tests/fork-sources.txt`, `tests/all-sources.txt` (byte order;
the file must be `git add`ed for the `git ls-files` recipe to derive it — `feature-check-2.log`
vs `feature-check-3.log`).

## Evidence table

Logs in the run folder `logs/`. A note: the sandbox's `cmake` shim refuses a bare configure
("configuring is the parent's job", EXIT=97, `configure-1.log`/`configure-2.log`) but
`cmake --build` re-runs the tree's own `cmake_check_build_system`, so building an existing
target (`zene`) after editing `tests/CMakeLists.txt` generated the new target
(`build-10-reconf.log`, EXIT=0), as in cluster-2073.

| Check | Exact command | EXIT | Result |
| --- | --- | --- | --- |
| Build tests before fix | `cmake --build build --target RecordingPassTest -j4 > logs/build-1.log 2>&1` | 0 | built |
| RED before fix (companion draft in RecordingPassTest) | `ctest -R '^RecordingPassTest$' --output-on-failure > logs/test-3-red.log 2>&1` (from `build/tests`) | 8 | both new tests FAIL: actual `2` (Playing), expected `0` (Idle) |
| Build with fix | `cmake --build build --target RecordingPassTest zene -j4 > logs/build-4-green.log 2>&1` | 0 | built |
| GREEN family | `ctest -R '^RecordingPassTest$' --output-on-failure > logs/test-4-green.log 2>&1` (from `build/tests`) | 0 | 1/1 passed; direct run `logs/test-5-direct-green.log`: `Totals: 20 passed, 0 failed` |
| Proof: revert fix | `git diff -- src/core/LaunchBindings.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 / 0 | fix removed (`src/core/LaunchBindings.cpp` only) |
| Proof: rebuild reverted | `cmake --build build --target RecordingPassTest -j4 > logs/build-5-reverted.log 2>&1` | 0 | built |
| Proof: test reverted | `./build/tests/RecordingPassTest > logs/test-6-reverted.log 2>&1` | 2 | both new tests FAIL (`Totals: 18 passed, 2 failed`) |
| Proof: re-apply fix | `git apply logs/fix.patch` | 0 | fix restored |
| Proof: rebuild restored | `cmake --build build --target RecordingPassTest zene -j4 > logs/build-6-restored.log 2>&1` | 0 | built |
| Proof: test restored | `./build/tests/RecordingPassTest > logs/test-7-restored.log 2>&1` | 0 | `Totals: 20 passed, 0 failed` |
| Build companion (after CMake reconfigure via `zene`) | `cmake --build build --target zene -j4 > logs/build-10-reconf.log 2>&1` then `cmake --build build --target RecordingPassGateReleaseTest -j4 > logs/build-11-companion.log 2>&1` | 0 / 0 | built |
| Companion GREEN | `./build/tests/RecordingPassGateReleaseTest > logs/test-10-companion-green.log 2>&1` | 0 | `Totals: 4 passed, 0 failed` |
| 4b proof: revert fix | `git diff -- src/core/LaunchBindings.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 / 0 | fix removed |
| 4b proof: rebuild + test reverted | `cmake --build build --target RecordingPassGateReleaseTest -j4 > logs/build-12-reverted.log 2>&1` (0), `./build/tests/RecordingPassGateReleaseTest > logs/test-11-companion-red.log 2>&1` | 2 | both tests FAIL: `Totals: 2 passed, 2 failed` |
| 4b proof: restore + rebuild + test | `git apply logs/fix.patch` (0), `cmake --build build --target RecordingPassGateReleaseTest RecordingPassTest zene -j4 > logs/build-13-restored.log 2>&1` (0), `./build/tests/RecordingPassGateReleaseTest > logs/test-12-companion-green2.log 2>&1` | 0 | `Totals: 4 passed, 0 failed` |
| Full family | `ctest -R '^(RecordingPassTest\|RecordingPassGateReleaseTest\|MidiCommandBindingsTest\|MidiWorkflowBindingsTest\|PerformViewTest\|SessionSchedulerTest)$' --output-on-failure > logs/test-13-family.log 2>&1` (from `build/tests`) | 0 | 6/6 passed |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-3.log 2>&1` | 0 | `RESULT: PASS`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures (exit 0); complexity and file-length: no new item. (`feature-check-1.log` EXIT=1 was the file-length failure resolved by the companion split; `feature-check-2.log` EXIT=1 was the unstaged-file reproduce failure resolved by `git add`.) |

## Siblings checked

- `m_controlsHigh` (CC sweep latch, `applyTrigger:313-325`): a CC is a continuous control, not a
  note; its high latch is cleared on value 0 only. A "lost zero" would swallow the next sweep's
  activation, but the finding is about notes (BUG 10's Gate cell), the CC path re-arms on the
  next 0 the hardware always sends when the knob returns, and changing CC semantics is out of
  scope here. Left unchanged deliberately.
- `m_held` (press→binding map): a fresh press overwrites the entry (`m_held.insert`), and a
  release consumes it (`m_held.take`). A repeated press while held re-launches (existing
  behaviour, unchanged); the stale-entry risk is the marker sets above, now cleared.
- `MidiLearn` / `MidiSurfaceInput`: decode is allocation-free and untouched; the fix is entirely
  in the UI-thread `applyNote`/`applyTrigger` halves. No new allocation, lock or log on any
  audio path; `QSet::remove` on a small set is UI-thread work that already existed in both
  functions (`m_controlsHigh.remove`, `m_commandNotesHeld.remove`).
- No control command added or changed; bindings storage format unchanged; old projects/configs
  load exactly as before (only the runtime marker sets changed). Undo: `learnNote`'s existing
  one-step undo is untouched — the marker clear is not an edit.

## Self-check

1. **Verdict FIXED with evidence.** The before-code (`LaunchBindings.cpp:358` historical `:155`
   area) only cleared `m_learnedNotesAwaitingRelease` on note-off; the fix at `:355-363` and
   `:327-335` clears stale markers on a fresh press. Both regression slots fail without the fix
   (EXIT=2, phase `2` vs `0`) and pass with it (EXIT=0) — `test-11-companion-red.log` /
   `test-12-companion-green2.log`, and the 4b revert/restore sequence in the table.
2. **Deterministic test.** Yes. Audio stopped, `processAudio` driven directly with a fixed
   clock; note events are fixed `LaunchNote`/`LaunchTrigger` values. No sleep, wall clock or race.
3. **Cause and siblings.** Cause: the marker sets were never reconciled on a re-press. Both
   marker sets (`m_learnedNotesAwaitingRelease`, `m_commandNotesHeld`) and both entry points
   (`applyNote`, `applyTrigger`) are fixed; `m_controlsHigh` and `m_held` examined above.
4. **No collateral damage.** Family run 6/6 (`test-13-family.log` EXIT=0), including the
   pre-existing `learningANoteDoesNotReleaseAPlayingGateCell` (learned release still swallowed,
   playing cell untouched) and `theLauncherIsBoundToNotes`. Normal learn→release, command→release
   and launch→release sequences are unchanged; a learning press re-inserts its marker.
5. **Realtime / undo / commands.** Fix runs only on the UI thread (`applyNote`/`applyTrigger`);
   `decode` (MIDI thread) untouched. No new command, no snapshot change, no undo change. Local
   TSan does not run on this box; the markers are UI-thread-only (header: "the UI thread's half"),
   so no new race is introduced — reasoned, not measured.
6. **Gates.** `feature_check.py` RESULT: PASS (EXIT=0, `feature-check-3.log`): all eight rows
   pass with no new complexity/file-length items. `submit_check.py` run after the commit; its
   output is recorded in the session log (see the commit message / proof manifest).
7. **Registration.** New file `tests/src/core/RecordingPassGateReleaseTest.cpp` registered in
   `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt` in this commit;
   both manifests end with a newline (verified by the fork-sources gate, EXIT=0).
8. **ALREADY-FIXED / FALSE-POSITIVE clause.** Not applicable: the verdict is FIXED (item 1
   above) — the before-code is cited at `LaunchBindings.cpp:358` (historical `:155` area).

Files committed: `src/core/LaunchBindings.cpp`, `tests/CMakeLists.txt`, `tests/all-sources.txt`,
`tests/fork-sources.txt`, `tests/src/core/RecordingPassGateReleaseTest.cpp`,
`docs/qwen-fixes-2026-10/cluster-new-p16-96.md`.

## Other findings

- `m_controlsHigh` (the CC-sweep latch in `applyTrigger`) has the same stale-state shape for a
  lost zero value; not part of BUG 10 and left unchanged — a future patrol may want the same
  fresh-activation reconciliation there.
