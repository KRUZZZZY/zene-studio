FIXED

# Cluster new-p14-45: repeating an unchanged `transport.punch_set` added a needless journal checkpoint

The finding is REAL. `punchSet` took a Timeline checkpoint and wrote before it asked whether the
request differed from the transport's state, so a repeat of an identical range/arm call pushed an
extra `ProjectJournal` step and a transaction record for a write that changed nothing. One
`control.undo` after such a repeat unwound the no-op checkpoint - restoring the identical region -
and left the original edit in place: the undo was spent on nothing. The fix compares the requested
range and arm flag with the transport's before checkpointing, so a call that asks for the state the
transport already holds writes nothing and records nothing, while any change in any of the three
stored values still checkpoints exactly as before.

## Evidence: the defect on this branch (before the change)

- `src/core/ControlCommandsPunch.cpp:199-204` (at HEAD, `git show HEAD:src/core/ControlCommandsPunch.cpp`)
  - the sequence is `const QJsonObject before = punchStateJson(timeline, song);` at `:199`,
  then `timeline.addJournalCheckPoint();` at `:202`, `setPunchRange` at `:203` and
  `setPunchEnabled` at `:204`, with no comparison of `start`/`end`/`enabled` against
  `timeline.punchBegin()`, `punchEnd()` and `punchEnabled()` anywhere before the checkpoint. The
  finding's historical line 199 points at this block (its checkpoint moved from 199 to 202 when the
  no-op guard above it landed). (The `sed` output is in `evidence-1-code.log`.)
- `src/core/ProjectJournal.cpp:260-281` - `ProjectJournal::addJournalCheckPoint(JournallingObject*)`
  pushes one `CheckPoint` per call (`m_undoCheckPoints.push(step)` at `:275`), clears redo and
  notifies the stack change. It does not compare the captured state with the top step, so equal
  checkpoints are retained, one per call.
- `src/core/ControlRegistry.cpp:322-333` - `changedNothing()` returns FALSE whenever a step was
  produced (`if (step != 0 ...) return false;`), so the repeat's record was `true_inverse` and
  reversible instead of being dropped as a change that did not happen.
- `src/core/ControlReversibilityTableLive.cpp:519-526` - `transport.punch_set`'s row (`R(id, cls,
  rev, reason, mechanism, fallback)`, `fallback == ""`) declares no coalescing target, and
  `src/core/ControlUndoCoalescing.cpp:99-104` returns an empty key for such a command, so
  `UndoCoalescer::continues()` refuses the run: the repeat opened a new undo step rather than
  joining the previous call's.
- `src/core/ControlCommandsControl.cpp:346-360` - a true-inverse command is undone by
  `journal->undo()`, i.e. by popping exactly one step, which is the step the repeat pushed.
- `Timeline::setPunchRange`/`setPunchEnabled` (`src/core/Timeline.cpp:81-94`) already return early
  when the value is unchanged, so the repeat's only effect was the checkpoint and its record: the
  bug is the missing "does this call change anything" question, not the setters.

## The fix

`src/core/ControlCommandsPunch.cpp:199-210` (13 added lines, no other product change):

```cpp
	if (timeline.punchBegin() == start && timeline.punchEnd() == end
		&& timeline.punchEnabled() == enabled)
	{
		return ControlResult::success(punchStateJson(timeline, song));
	}
```

It sits after `parsePunchRange` (so every refusal still writes nothing, as SPEC A16 says) and
before the checkpoint. The reply is the same six-key state object, so the wire shape is unchanged;
because no step is produced and no `__transaction` is attached, `ControlRegistry::changedNothing`
drops the record (`ControlRegistry.cpp:332`), which is the rule `transport.metronome_options`
(`src/core/ControlCommandsRecordTools.cpp:74-97`, its `changed` guard at `:90`) and
`trim.set`/`chord.follow_set` (`src/core/ControlCommandsAutomationTools.cpp:109`,
`src/core/ControlCommandsChordEdit.cpp:218`) already follow.

## Regression test

`tests/src/core/RecordToolsTest.cpp:270` - `RecordToolsTest::aRepeatedPunchSetCostsNoUndoStep`
(declared at `:209`; registered as CTest 373, `RecordToolsTest`). The body lives in the .cpp and
not in the companion `RecordToolsTestParts1.h` because that header already sits at the file-length
ratchet's limit: the first gates run (`gates-1.log`) failed `file-length` with
`REGRESSION: new file over 500 lines: tests/src/core/RecordToolsTestParts1.h (515)`; after the move
`gates-filelength-final.log` is PASS / EXIT=0.

The test uses only state that exists when the call returns: `ProjectJournal::undoDepth()` (the
seam the p12-326/p10-94 units already use), the Timeline's punch getters, and the command's own
reply. No clock, no sleep, no thread, no wait.

| Case | Assertion | Covered |
|---|---|---|
| Normal write | one `transport.punch_set` on a cleared timeline: region `[192,384)` armed, `undoDepth() == depth + 1` | yes, `RecordToolsTest.cpp:278-286` |
| The no-op repeat | the identical call again: reply reports the same region, `undoDepth() == depth + 1` (before the fix: `depth + 2`) | yes, `:288-299` |
| Undo stays one honest step | one `control.undo` returns the depth AND clears the region to `0/0/unarmed` - the first call's step, not the repeat's | yes, `:301-307` |
| Reconfiguration still journals | the same range re-armed (`enabled` false -> true) and then a longer range: each is `depth + 1`, `+ 2`, `+ 3` and the stored values follow | yes, `:309-322` |
| Failure / refusal path | refusals precede the guard, so the state and the depth are untouched; the same case is asserted end to end by `ControlPunchTranscript`'s refusal block (passed: `test-10-family-final.log`) | by the existing transcript |
| Exhaustion path | a call that pushes no step cannot evict a step, so a journal bound behaves as before; `UndoBounds`/`UndoHistory` code untouched. Not separately exercised by the new test (say so rather than imply it) | design argument + unchanged code |
| Audio thread | no render/process code touched; the handler runs on the control (GUI) thread, as every command handler does (`include/ControlRegistry.h:108`) | by inspection |
| Platform | Qt/C++ only (QJsonObject, tick_t); no platform API, no new file, no Qt-6-only call | Linux/Qt 6.12 measured |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-45.r1/logs/`. Each build/test
command appended `EXIT=<code>` from `echo EXIT=$?` to its own log; nothing was piped.

| Purpose | Command (worktree = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-45`) | Exit | Log |
|---|---|---:|---|
| Code evidence | `git show HEAD:src/core/ControlCommandsPunch.cpp \| sed -n '190,205p'` and the sibling ranges listed above | 0 | `evidence-1-code.log` |
| Build (RED, test only) | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-1.log` |
| Run (RED, initial) | `cd build/tests && ctest -R "^RecordToolsTest$" --output-on-failure` | 8 | `test-1-red.log` |
| Build (GREEN) | `cmake --build build --target zene RecordToolsTest -j4` | 0 | `build-2-green.log` |
| Run (GREEN) | `cd build/tests && ctest -R "^RecordToolsTest$" --output-on-failure` | 0 | `test-2-green.log` |
| Build family | `cmake --build build --target TimelineTest PunchWindowTest ProvenanceSectionTest ControlNoteNoOpUndoTest -j4` | 0 | `build-3-family.log` |
| Run family | `cd build/tests && ctest -R "^(RecordToolsTest\|PunchWindowTest\|TimelineTest\|ProvenanceSectionTest\|ControlNoteNoOpUndoTest\|ControlPunchTranscript\|ControlCommandsSnapshot)$" --output-on-failure` | 0 (7/7) | `test-4-family.log` |
| Gates (first run) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 (`file-length` FAIL) | `gates-1.log` |
| File-length detail (before the move) | `bash tests/file-length-gate.sh --check` | 1 | `gates-filelength-detail.log` |
| Build (test body moved) | `cmake --build build --target RecordToolsTest -j4` | 0 | `build-6-test-moved.log` |
| Run (test body moved) | `cd build/tests && ctest -R "^RecordToolsTest$" --output-on-failure` | 0 | `test-7-green-moved.log` |
| Gates (final) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-2.log` |
| File-length (final) | `bash tests/file-length-gate.sh --check` | 0 | `gates-filelength-final.log` |
| Run family (final) | `cd build/tests && ctest -R "^(RecordToolsTest\|PunchWindowTest\|TimelineTest\|ProvenanceSectionTest\|ControlNoteNoOpUndoTest\|ControlPunchTranscript\|ControlCommandsSnapshot)$" --output-on-failure` | 0 (7/7) | `test-10-family-final.log` |

`test-1-red.log` (before the fix, the body then lived in the companion header):

```
1/1 Test #373: RecordToolsTest ..................***Failed    1.56 sec
FAIL!  : RecordToolsTest::aRepeatedPunchSetCostsNoUndoStep() Compared values are not the same
   Actual   (journal->undoDepth()): 31
   Expected (depth + 1)           : 30
   Loc: [../../tests/src/core/RecordToolsTestParts1.h(416)]
EXIT=8
```

## Reverse-patch proof (procedure step 4b)

The product hunk was reverted with the patch file, rebuilt, run, restored, rebuilt and run again,
against the FINAL test file:

```
git diff -- src/core/ControlCommandsPunch.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-45.r1/logs/fix.patch   # EXIT=0  (step4b-3-reverse-final.log)
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-45.r1/logs/fix.patch                                      # EXIT=0  (step4b-3-reverse-final.log)
cmake --build build --target zene RecordToolsTest -j4                                                                      # EXIT=0  (build-7-reverted-final.log)
cd build/tests && ctest -R "^RecordToolsTest$" --output-on-failure                                                         # EXIT=8  (test-8-red-final.log)
git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-45.r1/logs/fix.patch                                         # EXIT=0  (step4b-4-restore-final.log)
cmake --build build --target zene RecordToolsTest -j4                                                                      # EXIT=0  (build-8-restored-final.log)
cd build/tests && ctest -R "^RecordToolsTest$" --output-on-failure                                                         # EXIT=0  (test-9-green-final.log)
```

`test-8-red-final.log`, with the product change reverted and the final test file in place:

```
1/1 Test #373: RecordToolsTest ..................***Failed    2.14 sec
FAIL!  : RecordToolsTest::aRepeatedPunchSetCostsNoUndoStep() Compared values are not the same
   Actual   (journal->undoDepth()): 31
   Expected (depth + 1)           : 30
   Loc: [../../tests/src/core/RecordToolsTest.cpp(299)]
EXIT=8
```

`test-9-green-final.log` with it restored: `1/1 Test #373: RecordToolsTest ... Passed`, `EXIT=0`.
The second gates run (`gates-2.log`) was made with the fix in place and the test in its final file.

## Gates (final)

`gates-2.log`:

```
feature-check kads-new-p14-45 (base 8e48d6bd3, 2 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Registration: no product file was added (`src/core/ControlCommandsPunch.cpp` is an existing fork
file and already registered; the changed test file `tests/src/core/RecordToolsTest.cpp` is
registered in `tests/fork-sources.txt:3061`), so neither list needed a new line. No inherited
(upstream) file was modified, so `tests/upstream-modifications.txt` is untouched.

## Callers and siblings checked

- `transport.punch_here` (`src/core/ControlCommandsRecordTools.cpp:99-132`) is the other path into
  `punchSet`: it builds `{start, end, enabled: true}` and calls the handler directly through
  `handlerOf` (`:116`, `:130`). Its edge cases are unchanged; a repeated "in" at the same play position now writes
  nothing instead of taking a checkpoint, which is this fix's rule. `RecordToolsTest`'s punch_here
  slots and `ControlPunchTranscript` still pass (`test-10-family-final.log`).
- `transport.punch_clear` (`src/core/ControlCommandsPunch.cpp:225-242`) already refuses when
  `!timeline.shouldPersistPunch()` - it cannot be a no-op, so it needs no guard.
- `transport.punch_get_state` is non-mutating; unchanged.
- The GUI entry points call the same command: the toolbar arm/disarm action
  (`src/gui/editors/SongEditor.cpp:908-925`) always toggles `enabled`, and a ruler drag commits
  through `TimeLineWidget::commitPunchDrag` (`src/gui/editors/TimeLineWidget.cpp:673-699`), which
  restores the pre-drag range before invoking so the checkpoint is the pre-drag state. A drag that
  ends where it started now records nothing (previously it spent an undo step).
- Remaining `transport.*` commands (26 ids in the committed snapshot) do not write the punch
  region; only `punch_set`/`punch_clear`/`punch_here` touch it.
- The `ControlCommandsSnapshot` canary did not move: no command id, description, args schema,
  mutability or class changed (`test-10-family-final.log`, `ControlCommandsSnapshot` Passed).

## No collateral damage

- The save side is untouched: `Timeline::shouldPersistPunch()`/`saveSettings` write
  `punch0pos`/`punch1pos`/`punchstate` only for a non-default region exactly as before
  (`src/core/Timeline.cpp:122-127`), and `loadSettings` still clears them on absence (`:130-149`).
  `ControlPunchTranscript` passed end to end: save, reload, a never-punched file with no punch
  attributes, and undo of the first punch of a project (`test-10-family-final.log`).
- No limit or check was added; a call that changes any of the three values still checkpoints, so
  no caller is newly refused or newly journalled.
- A no-op repeat no longer marks the document modified through the journal's `notifyChange`, which
  is the correct reading of "nothing was written".

## Other findings

- `src/gui/editors/PianoRoll.cpp:4529-4530` (this session's `multi_grep`) reads the punch gate from
  `song->getTimeline(song->playMode())`, while every punch command addresses
  `Song::PlayMode::Song` (`songTransport()` at `src/core/ControlCommandsPunch.cpp:103-106`). Whether
  a region set for the song should gate a MIDI-clip-mode recording is a design question I did not
  settle; not changed here (outside this finding's scope).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `step4b-3-reverse-final.log`: `git diff` EXIT=0, `git apply -R fix.patch` EXIT=0;
   `build-7-reverted-final.log` EXIT=0; `test-8-red-final.log` EXIT=8 with `Actual
   (journal->undoDepth()): 31 / Expected (depth + 1): 30` at `RecordToolsTest.cpp(299)`.
   `step4b-4-restore-final.log`: `git apply fix.patch` EXIT=0; `build-8-restored-final.log` EXIT=0;
   `test-9-green-final.log` EXIT=0.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It reads
   `ProjectJournal::undoDepth()`, the Timeline's punch getters and the command's reply; the only
   setup is `timeline.clearPunch()` for a known start and the calls are synchronous on the test
   thread. There is no timer, no `QTest::qWait`, no second thread, no file.
3. **The fix is at the cause and complete: every caller and sibling checked and consistent.**
   See "Callers and siblings checked": `punch_here` (same handler), `punch_clear` (already refuses
   a no-op), the toolbar action and the ruler drag (both still change the arm flag or the range on
   every committed edit), and the 26 `transport.*` ids. `ControlRegistry`'s
   `changedNothing`/`recordCall` path is what turns "no step and no payload" into "no record"; that
   is the documented rule for a true-inverse command, not a new mechanism.
4. **No collateral damage.** Save/load untouched and proven by `ControlPunchTranscript`;
   `ProvenanceSectionTest` (which drives five consecutive `punch_set` calls with different ranges
   and counts records) passes; `TimelineTest` and `PunchWindowTest` pass; `ControlCommandsSnapshot`
   passes; no inherited file changed. The gate run `gates-2.log` is PASS/EXIT=0.
5. **Verdict REAL, not ALREADY-FIXED/FALSE-POSITIVE.** The pre-fix code is
   `git show HEAD:src/core/ControlCommandsPunch.cpp` line 199 (`addJournalCheckPoint()` with no
   comparison) plus `ProjectJournal.cpp:275` (one push per call) and
   `ControlRegistry.cpp:324` (a produced step defeats the no-op rule). The measured RED run above
   is the same defect seen from the outside: depth grew by two for one real edit plus its repeat.
6. **Sibling commands in the changed command file (`transport.*`, 26 ids).** Checked:
   `transport.punch_set` (fixed), `transport.punch_clear` (refuses a no-op by design, unchanged),
   `transport.punch_get_state` (non-mutating, unchanged), `transport.punch_here` (routes into
   `punch_set`, inherits the guard and is consistent). The rest -
   `audition_start`, `audition_stop`, `get_state`, `groove`, `low_latency`, `metronome_options`,
   `midi_options`, `panic`, `play`, `record`, `record_options`, `seek`, `set_metronome`,
   `set_tempo`, `stop`, `tempo_map_add`, `tempo_map_clear`, `tempo_map_from_clip`,
   `tempo_map_get`, `tempo_map_remove`, `tempo_map_set_active`, `time_format` - do not read or
   write the punch region and were not touched. TSan was not run (it does not run on this box);
   the changed handler runs only on the control thread, and no render/process code was touched.
