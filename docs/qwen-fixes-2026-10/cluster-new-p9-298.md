FIXED

Cluster new-p9-298: MPE expression carried from one note to the next on the
same member channel. Verdict: REAL (verified in this session, then fixed).

## Evidence (pre-fix, as read in this session)

- `src/core/midi/MpeExpression.cpp:284-288` (pre-fix): `noteOff()` only
  called `removeActiveNote(channelState(channel), key)`; the channel's
  `bend14`/`pressure`/`timbre` were untouched.
- `src/core/midi/MpeExpression.cpp:275-279` (pre-fix): `noteOn()` only
  called `addActiveNote(...)`; no neutral initialization.
- `src/core/midi/MpeExpression.cpp:258-270` (pre-fix): `removeActiveNote()`
  compacts `keys[]` and decrements `keyCount` only.
- `include/MpeExpression.h:220-227`: `ChannelState` neutrals
  (`bend14=8192, pressure=0, timbre=0`) apply only at construction/`reset()`.
- `src/core/midi/MpeExpression.cpp:321-330` (pre-fix): `current(channel)`
  returned the persisted channel state verbatim.
- `src/tracks/InstrumentTrack.cpp:615-618` (pre-fix): a new MIDI-input note
  is birth-stamped with `m_mpeExpression.current(event.channel())`, i.e.
  the previous note's expression.
- Sibling: `publishLiveMpeExpression()` (pre-fix
  `src/tracks/InstrumentTrack.cpp:435-452`) was only called from the
  expression-event path, and `applyLiveMpeExpression()` (pre-fix `:457-504`,
  early return for released notes at `:470-475`) applies `m_mpeLive[channel]`
  on the render thread - so a stale published word would resurrect the old
  expression onto a correctly neutral-stamped next note. Fixing
  `MpeExpression` alone was insufficient end-to-end.
- The existing tests encoded the bug: `MpeExpressionTest` expected
  `current(1).pitchCents == 2400` after note-off, and `MpeInputPathTest`
  expected a later note to be "born with" the previous 2400/64.

## Fix

1. `src/core/midi/MpeExpression.cpp:284-304` - `noteOff()` now resets
   `bend14=8192, pressure=0, timbre=0` when removing the key drops the
   channel's tracked count on the 1 -> 0 transition (last tracked note
   ends). Keyed on the transition, not on any note-off:
   - a second note still held on the same member channel (MPE+) keeps its
     expression when the first ends (over-cap untracked notes are not
     tracked, `include/MpeExpression.h:174`, and a stray note-off cannot
     wipe a held note);
   - a stray/duplicate note-off for a key not held resets nothing;
   - a bend sent while the channel is idle, *after* that reset, is still
     the channel's current gesture and seeds the next note. This preserves
     the existing idle-bend case in
     `MpeInputPathTest::liveExpressionReachesTheNoteOnTheRenderThread`
     (bend after note-off, before the next note-on, inherited by that note),
     which a reset-in-`noteOn()` design would have broken. Explicit
     decision on idle-channel expression: preserve post-reset gestures.
2. `src/tracks/InstrumentTrack.cpp:373-408` - `trackMpeInputEvent()` now
   republishes the member channel's current expression (the existing
   `publishLiveMpeExpression()`, one atomic store at `:452-469`) on both
   note-on and note-off transitions, so the neutral state after a last
   note-off replaces the stale `m_mpeLive` word before the next note's
   first `play()`, and the published word matches the birth stamp. The
   note-on-velocity-0 spelling goes through the same republish.
3. `tests/upstream-modifications.txt` - one new ledger line for
   `src/tracks/InstrumentTrack.cpp` with the reason above (inherited file);
   `src/core/midi/MpeExpression.cpp` is already fork-new in
   `tests/fork-sources.txt`. No new product files, no header change, no
   serialization change, no control commands.

Realtime contract: the reset is plain `int` field writes in
`MpeExpression::noteOff()`; the track adds at most the existing
`publishLiveMpeExpression()` atomic store. No allocation, lock, logging or
note-handle write on the MIDI/audio thread (the note-off-for-unheld-key
no-model-lock test passes; see below). Released notes are unaffected:
`applyLiveMpeExpression()` returns early for `isReleased()`, and already
stamped/recorded handles keep their captured values (asserted in the new
tests). Old projects/saves are untouched: no format change.

## Tests (RED first, then GREEN)

Updated the two assertions that deliberately encoded the carryover
(consciously, not weakened - the note *handle* keeps its captured value in
both; the *channel* is now neutral, and the input-path case now also
renders a period and re-asserts neutral):

- `tests/src/core/MpeExpressionTest.cpp`: `captureIsPerChannel()` now
  expects `current(1)` neutral after note-off while `note60` keeps 2400.
- `tests/src/core/MpeInputPathTest.cpp`:
  `liveExpressionIsNotWrittenByTheInputThread()` now expects the later
  note born and rendered at 0/0/0 instead of 2400/64.

New regression slots (deterministic, no sleeps/timing):

- `MpeExpressionTest::expressionDoesNotCarryToTheNextNote` - noteOn(1,60),
  bend 12288 + pressure 100 + CC74 30, noteOff, noteOn(1,62): `current(1)`
  must be neutral `{0,0,0}`; plus still-held-second-note, stray-note-off
  and idle-bend-seeds-next-note sub-cases.
- `MpeInputPathTest::expressionDoesNotCarryToTheNextNoteOnTheSameChannel`
  - real `processInEvent` path on channel 11: noteOn/bend/pressure/CC74,
  render (2400/100/30), noteOff (released note keeps 2400/100/30, channel
  neutral), noteOn key 65 (born 0/0/0 and still 0/0/0 after
  `renderOnePeriodOf`, catching a stale `m_mpeLive` word), then an idle
  bend 4096 seeding the following note at -2400.

## Commands and EXIT codes (all logs in the run log folder)

RED (tests written, product untouched):

- `cmake --build build --target MpeExpressionTest MpeInputPathTest -j4 > logs/build-red1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'MpeExpressionTest|MpeInputPathTest' --output-on-failure > logs/test-red1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  (2 failed slots per binary at the neutral assertions, e.g.
  `mpe.current(1).pitchCents: 2400, Expected 0` at MpeExpressionTest.cpp:162)

GREEN:

- `cmake --build build --target zene MpeExpressionTest MpeInputPathTest -j4 > logs/build-green1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'MpeExpressionTest|MpeInputPathTest' --output-on-failure > logs/test-green1.log 2>&1; echo EXIT=$?` -> EXIT=0 (2/2 passed)
- First `ctest -R 'Mpe' ...` -> EXIT=8 (`logs/test-green-mpe-all.log`): the
  other five MPE test binaries had not been built in this tree ("Not Run"),
  not a test failure.
- `cmake --build build --target MpeNoteStorageTest MpeStreamSnapshotTest MpePlaybackTest MpeSynthExpressionTest MpeInputActionTest -j4 > logs/build-mpe-all.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'Mpe' --output-on-failure > logs/test-green-mpe-all2.log 2>&1; echo EXIT=$?` -> EXIT=0 (7/7 passed)

Procedure 4b proof (test fails without the product fix, passes with it):

- `git diff -- src/core/midi/MpeExpression.cpp src/tracks/InstrumentTrack.cpp > logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `git apply -R logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target MpeExpressionTest MpeInputPathTest -j4 > logs/build-4b-reverted.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'MpeExpressionTest|MpeInputPathTest' --output-on-failure > logs/test-4b-reverted.log 2>&1; echo EXIT=$?` -> EXIT=8 (same 4 failing slots as RED)
- `git apply logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target zene MpeExpressionTest MpeInputPathTest -j4 > logs/build-4b-restored.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'MpeExpressionTest|MpeInputPathTest' --output-on-failure > logs/test-4b-restored.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'Mpe' --output-on-failure > logs/test-green-mpe-final.log 2>&1; echo EXIT=$?` -> EXIT=0 (7/7 passed after restore)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check1.log 2>&1; echo EXIT=$?` -> EXIT=0
  Table: PASS fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity (no new item),
  file-length (no new item); RESULT: PASS.

## Self-check

Answers to the completion check's ASK items, with evidence:

1. Regression test fails without the fix and passes with it: yes - RED
   `ctest` EXIT=8 (logs/test-red1.log); procedure 4b, product fix reverted
   via `git apply -R logs/fix.patch`, rebuilt and retested EXIT=8
   (logs/test-4b-reverted.log), fix re-applied, retested EXIT=0
   (logs/test-4b-restored.log). Full command list above.
2. Deterministic: yes - both new slots drive synthetic `MidiEvent`s through
   `MpeExpression` / `InstrumentTrack::processInEvent` and read state
   synchronously; the input-path slot's seam is the existing
   `renderOnePeriodOf()` helper (one `NotePlayHandle::play()` period, where
   `applyLiveMpeExpression` runs). No sleeps, wall-clock timing or races in
   the new slots; the pre-existing threaded slots in the same binary still
   pass unchanged (7/7 MPE family, logs/test-green-mpe-final.log).
3. Fix at the cause and complete: the cause is the missing
   expression lifecycle in `MpeExpression` (fixed at
   `src/core/midi/MpeExpression.cpp:284-304`). Every sibling was checked:
   the velocity-0 note-on spelling and the `MidiNoteOff` branch
   (`src/tracks/InstrumentTrack.cpp:373-408`, both republish), the
   expression-event path (`publishLiveMpeExpression`, unchanged except now
   also reached on note transitions), `applyLiveMpeExpression` and its
   released-note early return, the birth stamp in `processInEvent`
   (`:632` area, unchanged and now fed neutral state), sustain/released
   tails, still-held second notes on a channel, over-cap untracked notes,
   stray/duplicate note-offs, idle-channel bends, and the master channel
   (still excluded by `isMemberChannel`). `grep`/`multi_grep` over
   `mpeExpression`, `trackMpeInputEvent`, `publishLiveMpeExpression`,
   `applyLiveMpeExpression` and `m_mpeLive` found no other caller.
4. No collateral damage: no serialization/format change (no `Note` save/load
   code touched; `MpeNoteStorageTest` passes in the 7/7 family run, proving
   old/stored expression data still loads and round-trips). No new limit or
   check was added - the reset keys off the existing tracked-note
   1 -> 0 transition, so over-cap (untracked) notes and still-held notes
   are not rejected or wiped; behaviour outside the carryover (idle bends,
   master-channel bends, MPE-off path) is unchanged and covered by the
   pre-existing slots in both test binaries.
5. ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable - the verdict is
   FIXED (REAL). The pre-fix code evidence is in "Evidence" above
   (`MpeExpression.cpp:284-288` note-off leaving expression untouched,
   `:275-279` note-on not initializing, `current()` returning persisted
   state, and the two pre-existing tests asserting the carryover).

- GUI screenshot/recording: not applicable - no file under `src/gui` changed
  (changed files: `src/core/midi/MpeExpression.cpp`,
  `src/tracks/InstrumentTrack.cpp`, two core test files,
  `tests/upstream-modifications.txt`, this report).
- State-sequence artifact: not applicable - no file matching `src/core/Song*`,
  `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` was changed.
- Header rebuild: no header changed, so no includer rebuild obligation
  beyond the targets built above (`zene` + the MPE test binaries).
- Skips in tests: none added (no QSKIP/QEXPECT_FAIL); both new slots run on
  this machine and passed.
- Races: no TSan run on this box (per brief). Reasoning: the only new
  cross-thread write is the existing packed-atomic `publishLiveMpeExpression`
  store, called from the same input-thread paths that already called it for
  expression events; `MpeExpression` remains single-threaded input state as
  before, reset by plain field writes. The threaded
  note-off/no-model-lock tests in `MpeInputPathTest` pass.
- Undo/commands: no control commands added; no undoable state changed;
  saved projects load exactly as before (no serialization change, and
  `MpeNoteStorageTest` passes in the 7/7 family run).

## Other findings

- None fixed here. Note (pre-existing, not changed): while MPE is toggled
  off mid-stream `trackMpeInputEvent()` returns early and neither tracks
  notes nor republishes, so the published word and `MpeExpression` state
  can be frozen from before the toggle; the birth stamp and the published
  word can then disagree until the next expression/note transition
  republishes. Out of scope for this finding (MPE mode is a process-global,
  off by default, with no product toggle yet).
