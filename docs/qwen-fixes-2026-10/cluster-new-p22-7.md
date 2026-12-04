FIXED

`clip.gain_envelope_set` recorded a journal checkpoint before comparing anything, so a replace with
the points the clip already carries pushed an undo step that takes nothing back. One Ctrl+Z then
consumed a press and the project did not move.

## Verdict: REAL (fixed)

Luna's "BUG 11" line pointer (`:154`) has moved by three lines; the checkpoint is still
unconditional:

- `src/core/ControlCommandsClipEnvelope.cpp:149` - `setEnvelope()` begins; `:154` reads `before`;
  `:156` parses the wire points into `after`. Before this commit the next statement was
  `ref.clip->addJournalCheckPoint()` (old `:157`, the finding's neighbourhood - its `:154` has moved
  by three lines), then `setClipEdits(after)` at old `:158`: nothing between the parse and the
  checkpoint compared `after` with `before`, although both were already in hand. After the fix the
  guard is at `:161` and the checkpoint at `:165`.
- `src/core/Clip.cpp:262-268` - `Clip::setClipEdits()` already returns early when
  `m_edits == edits`, so the value write was never the problem: an identical replace left exactly
  one thing behind, the checkpoint. That is why the finding's "no no-op guard before
  checkpoint/write/transaction" describes the checkpoint and the transaction only.
- `src/core/ProjectJournal.cpp:260-279` - `ProjectJournal::addJournalCheckPoint(JournallingObject*)`
  pushes one step, with no comparison of the state it captures.
- `src/core/ControlRegistry.cpp:317-333` - `changedNothing()`: a true-inverse row that left a
  journal step is NOT "changed nothing", so the empty step was recorded as a change and became one
  undo press rather than none.
- The intended contract is in the tree, not just implied: `ControlRegistry.cpp:317-321` states
  "a true-inverse command leaves a journal step ... whenever it changes something, so a call that
  left neither changed nothing (a report-only call, a value it already had)". Same-file precedent:
  `ControlCommandsNotes.cpp:373` (`note.resize`: `if (changed) { checkpoint }`, and `:384`
  `if (!changed) { return success }` with no `__transaction`), `ControlCommandsNoteShape.cpp:250-254`
  ("nothing changes, so no undo step"), and `ControlCommandsNoteSlide.cpp:192-195`, an earlier fix
  of this exact defect class.

## Fix

`src/core/ControlCommandsClipEnvelope.cpp`, in `setEnvelope()`, between the parse and the
checkpoint:

```cpp
	if (after == before)
	{
		return ControlResult::success({{QStringLiteral("clip"), clipId(ref.id)}, {QStringLiteral("points"), pointsJson(before)}});
	}
```

- Compared AFTER `readPoints()` has sorted into `after`, so the same points in another wire order
  are recognised as equal (the ABI sorts; `ClipEdits::operator==` compares `envelopeCount` plus the
  points, including their order within one tick).
- On equality the reply is the same shape it always was (`clip`, `points`) and carries no
  `__transaction`, which is what makes `changedNothing()` true: no journal step, no undo record.
- `after` is a copy of `before` with only the envelope fields overwritten (`readPoints` touches
  `envelope[]`/`envelopeCount`), so `after == before` means "the envelope is unchanged" and cannot
  hide a change to any other `ClipEdits` field.
- No allocation, lock, wait, I/O or log is added, and `setEnvelope` runs on the control thread, not
  the audio thread.

## Regression test

`tests/src/core/ClipGainEnvelopeTest.cpp` (the existing file for the area; no new test file, so
`tests/CMakeLists.txt` needs no change):

| # | test | what it drives | before the fix | after |
|---|---|---|---|---|
| 1 | `aRepeatedEnvelopePublishesNoUndoStep` | seed `[{0,-12},{96,-6}]`, then the SAME points; `control.undo_depth` and `clipEdits()` | FAIL (depth 2, expected 1) | PASS |
| 2 | `aReorderedButEqualEnvelopePublishesNoUndoStep` | the same points descending; the sort makes them equal | FAIL (2 vs 1) | PASS |
| 3 | `clearingAnEmptyEnvelopePublishesNoUndoStep` | Process > "Clear Gain Envelope" (`ShellCommandMenus.cpp:221` sends `[]` for any clip) on a clip with no envelope | FAIL (1 vs 0) | PASS |
| 4 | `aRealEnvelopeChangeStillRecordsOneStep` | a different envelope: exactly ONE step, and `control.undo` restores the previous points | PASS | PASS |
| 5 | `swappingTheJumpAtOneTickIsARealChange` | two points on one tick, other order: a real change (order within a tick is content) | PASS | PASS |

Cases 4 and 5 are the anti-over-broadening controls: the guard must not swallow a real edit nor
treat a reversed jump as "the same points". The failure path (a point outside the clip, a fractional
tick, a non-finite gain, a MIDI clip) is already covered by `theCommandValidatesAndUndoes` in the
same file and still passes; nothing was weakened, skipped or re-anchored.

Test matrix, beyond the cases above: normal path (case 1 seed, case 4), failure path (existing
refusals, unchanged), exhaustion path (`readPoints` > 32 points is refused before the compare - the
existing `theCommandValidatesAndUndoes` covers the bounds), reconfiguration path (a clip in a fresh
project per case, `clearProject()` in `envelopeClip()`), audio-thread constraint (control thread
only; two fixed-size structs compared), platform (no `std::filesystem`, no Qt-6-only API, no new
header).

## Commands and exit codes

All run in this session from
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-7`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-7.r1/logs/`.

| step | command | EXIT | log |
|---|---|---|---|
| RED build (test written, no fix yet) | `cmake --build build --target ClipGainEnvelopeTest -j 4` | 0 | `build-2-red.log` |
| RED run | `cd build/tests && ctest -R ClipGainEnvelopeTest --output-on-failure` | **8** | `test-1-red.log` (9 passed, 3 failed: cases 1-3) |
| GREEN build (fix in) | `cmake --build build --target ClipGainEnvelopeTest zene -j 4` | 0 | `build-3-green.log` |
| GREEN run | `cd build/tests && ctest -R ClipGainEnvelopeTest --output-on-failure` | **0** | `test-2-green.log` |
| family run | `cd build/tests && ctest -R '^(ClipWaveformEditTest\|ControlClipPolarity\|ClipGainEnvelopeTest)$' --output-on-failure` | **0** | `test-3-family.log` (3/3) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` (8 rows PASS) |
| 4b patch | `git diff -- src/core/ControlCommandsClipEnvelope.cpp > .../logs/fix.patch` | 0 | `fix.patch` (19 lines) |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | - |
| 4b RED build | `cmake --build build --target ClipGainEnvelopeTest -j 4` | 0 | `build-5b-red-proof.log` (`Building CXX ... ControlCommandsClipEnvelope.cpp.o`) |
| 4b RED run | `cd build/tests && ctest -R '^ClipGainEnvelopeTest$' --output-on-failure` | **8** | `test-4-red-proof.log` (9 passed, 3 failed) |
| 4b restore | `git apply .../logs/fix.patch` | 0 | - |
| 4b GREEN build | `cmake --build build --target ClipGainEnvelopeTest zene -j 4` | 0 | `build-6-green-restore.log` |
| 4b GREEN run | `cd build/tests && ctest -R '^ClipGainEnvelopeTest$' --output-on-failure` | **0** | `test-6-green-proof.log` (1/1) |
| 4b GREEN family (after restore) | `cd build/tests && ctest -R '^(ClipGainEnvelopeTest\|ClipWaveformEditTest\|ControlClipPolarity)$' --output-on-failure` | **0** | `test-5-green-proof.log` (3/3) |

The RED failure output, verbatim from `test-4-red-proof.log`:

```
FAIL!  : ClipGainEnvelopeTest::aRepeatedEnvelopePublishesNoUndoStep() Compared values are not the same
   Actual   (undoDepth()): 2
   Expected (depth)      : 1
FAIL!  : ClipGainEnvelopeTest::aReorderedButEqualEnvelopePublishesNoUndoStep() Compared values are not the same
   Actual   (undoDepth()): 2
   Expected (depth)      : 1
FAIL!  : ClipGainEnvelopeTest::clearingAnEmptyEnvelopePublishesNoUndoStep() Compared values are not the same
   Actual   (undoDepth()): 1
   Expected (depth)      : 0
Totals: 9 passed, 3 failed, 0 skipped, 0 blacklisted, 1090ms
```

`test-5-green-proof.log` / `test-6-green-proof.log`: `100% tests passed out of 3` / `out of 1`.

One abandoned attempt is recorded rather than hidden: `build-1-red.log` is empty because a build
launched through the background-process runtime queued in the shared build guard and never started;
the same build was re-run in the foreground as `build-2-red.log` (EXIT 0).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `git apply -R .../fix.patch` (EXIT 0), rebuild `cmake --build build --target
   ClipGainEnvelopeTest -j 4` (EXIT 0, `build-5b-red-proof.log`), `ctest -R '^ClipGainEnvelopeTest$'`
   **EXIT 8** with the three failures quoted above. Restored: `git apply .../fix.patch` (EXIT 0),
   rebuild (EXIT 0), the same ctest command **EXIT 0** (`test-6-green-proof.log`). The first RED
   run, before the fix existed at all, was also EXIT 8 (`test-1-red.log`).
2. **Deterministic, no timing, sleeps or races.** No test sleeps, polls or times anything. Each
   case seeds a fixed points array through `clip.gain_envelope_set` and compares the integer
   `control.undo_depth` and the `ClipEdits` structs - exact values, same on every run. There is no
   thread, no injected clock and no external file; the only state is the fresh project
   `envelopeClip()` builds (`Song::clearProject` + one 192-tick sample clip).
3. **At the cause and complete; callers and siblings checked.** The cause is the unconditional
   checkpoint in `setEnvelope()`, which is where the guard now sits (after the parse that can
   refuse, before the first write). `clip.gain_envelope_set` has exactly one handler binding
   (`registry.registerCommand(set)` in the same file) and its callers all go through the command:
   `src/gui/clips/SampleClipView.cpp:365` (the envelope drag; it has its own identical-value early
   return at `:352-355`, so the command was the only hole left) and
   `src/gui/shell/ShellCommandMenus.cpp:220-221` (the Process menu). Siblings in the file I
   changed - `clip.set_loop`, `clip.set_snap_point`, `clip.set_formant`, `clip.set_transpose`, plus
   the read-only `clip.gain_envelope_get` - are separate handlers; none shares a line of code with
   `setEnvelope`, so none is affected by this change (see the sibling answer below).
4. **No collateral damage.** Nothing on the save/load path changed: the project file writes the same
   `gainenv` attribute through `envelopeToText`, old projects load through the same
   `envelopeFromText`, and a project saved before this fix opens identically. No limit was added or
   tightened - the guard skips only when the whole `ClipEdits` value is already equal, so a call
   that changes anything (including every point count up to `MaxGainPoints`) takes exactly the path
   it took before. A real change still costs exactly one step and one `control.undo` restores it
   (case 4, and `ControlClipPolarity` over the control socket, EXIT 0).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED; the code
   evidence for the verdict is in the section above (`ControlCommandsClipEnvelope.cpp:149-158`,
   `Clip.cpp:262-268`, `ProjectJournal.cpp:260-279`, `ControlRegistry.cpp:317-333`).
6. **Sibling commands in the command file I changed** (`src/core/ControlCommandsClipEnvelope.cpp`):
   `clip.set_transpose` (`:183`, checkpoint `:199`), `clip.set_loop` (`:229`, MIDI path checkpoint
   `:242` and the audio path through `setAudioLoop` at `:211`, checkpoint `:220`),
   `clip.set_snap_point` (`:248`, checkpoint `:265`), `clip.set_formant` (`:271`, checkpoint `:283`),
   and the read-only `clip.gain_envelope_get` (`:174`). Each is a distinct handler with its own
   "no change" semantics, and each keeps the behaviour it had before this commit: `setTranspose` and
   `setFormant` also write the clip's stretch mode (`setWarpStretchMode(Complex)`) when they are
   non-default, so "the value I asked for is the value it has" is not "nothing changed" there;
   `setLoop` recomputes the audio-loop frames from the source sample; `setSnapPoint` only moves an
   index. None is reached from `setEnvelope`, none reads the guard I added, and their
   no-op-on-identical behaviour (a checkpoint each time) is unchanged by this fix - it is listed
   under Other findings as the same shape, not fixed here because the finding, and therefore this
   job's scope, is `clip.gain_envelope_set` alone.

## Other findings

- The same "checkpoint before comparing" shape exists in the file's other setters
  (`ControlCommandsClipEnvelope.cpp:191` transpose, `:212` the audio loop, `:234` the MIDI loop,
  `:257` the snap point, `:275` formants). I did not change them: they are separate commands with
  per-command no-op semantics (transpose and formant also switch the stretch mode, the loop setters
  recompute frames from the source), and changing five unreported commands is outside this job.
  Each would need its own finding and its own regression test.
- `src/gui/shell/ShellCommandMenus.cpp:221` offers "Clear Gain Envelope" on a clip that has no
  envelope. With this fix the call is a harmless no-op; the menu item is still enabled when it does
  nothing, which is a GUI-polish item, not this bug.
- The shared build guard kept this session out of the build slots for about 20 minutes while two
  other sessions held both root-build slots and the jobserver reported `make_processes: 0`
  (`~/.local/share/zene-bunny-fix/bunny/jobserver-state.json`). Builds still ran once a slot freed;
  recorded because the accounting looks loose, not something to change from a bug lane.
