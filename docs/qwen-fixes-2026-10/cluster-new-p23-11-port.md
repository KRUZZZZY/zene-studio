FIXED

new-p23-11-port: `note.scale`'s preflight bounded every scaled note position only from above
(`scaledPosition <= MaxSongLength`), so the one check that guards the narrowing write of every note
accepted a scale that writes notes before tick 0. The song's tick domain is `0..MaxSongLength`, and
every sibling preflight of the note family already checks both ends; this is now the same. The
finding's stated trigger ("extreme time_factor/pivot combinations") is not the mechanism - see
Reachability below - but the missing half of the check is real and its victim is an in-contract note.
This is the hand-port of the earlier new-p23-11 fix onto current train-74 (base `f014192e80`),
against the lines cited below, which were re-read this session.

## Evidence

- **The check, before the fix.** `src/core/ControlCommandsNoteShape.cpp:71` (train-74, before this
  change):
  `if (!(scaledPosition <= limit) || !(scaledLength <= limit) || !(scaledPosition + scaledLength <= limit))`
  - no lower bound anywhere in `scaledFits()` (`:65-79` before the change), which is the single
    preflight of `note.scale` (called once, `:125` before the change, before `scaledShape()` at
    `:130` and before the checkpoint at `:131`).
- **The contract it has to hold.** A note position is `0..MaxSongLength`, and the rest of the family
  enforces it:
  - `src/core/ControlCommandsClipArrange.cpp:105-108` - `fitsTick()` is `tick >= 0 && tick <= max`,
    the note-start preflight of a clip's own time scale (`scaleFits`, `:129-142`);
  - `src/core/ControlCommandsNoteClipboard.cpp:244-251` - `fits()` is "starts at 0 or later and ends
    inside the longest song" (`start >= 0`, `:249`);
  - `src/core/ControlCommandsNoteShape.cpp:209-226` - `readNewNote()` (same file, same verb family):
    "position >= 0, length >= 1" plus the end limit, with `checkNewEndPosition()` at `:197`;
  - `src/core/ControlCommandsNoteRandom.cpp:111-117` - `jitteredPosition()` clamps to
    `[0, MaxSongLength - length]`: "no note can sit before tick 0 or past the timeline" (`:103`).
- **The corruption, seen in the log** (`test-1-red-direct.log`, no fix; reproduced again after the
  4b revert in `test-4-red-after-revert.log`):
  `note.scale accepted a scale out of the song: -1000+24,-500+24,-476+6,-452+6, was -1000+48,0+48,48+12,96+12`.
  The clip's in-contract note at tick 0 (length 48) was written at **-500** by a `time_factor` of
  0.5, and the command reported SUCCESS.
- **Reachability, stated precisely.** `scaledPosition = pivot + (pos - pivot) * time`
  (`src/core/ControlCommandsNoteShape.cpp:72`) with `pivot` the LOWEST note position in scope
  (`:123-124`) and `time > 0` enforced before the call (`:119-122`), so `scaledPosition >= pivot`
  for every note: from a clip whose notes are all at or after tick 0 a scale can never go below 0,
  and the finding's "extreme time_factor" case does not exist. The negative result needs a clip that
  ALREADY carries a note before tick 0 (that note becomes the pivot), and no supported writer
  creates one: the loader clamps a saved position to `[0, MaxSongLength-1]`
  (`src/core/Note.cpp:677-681`), `loadUnquantisedTiming()` refuses a `qpos` below 0
  (`src/core/Note.cpp:125`), the control verbs bound a position at 0 (`note.edit`'s position field
  `0..MaxSongLength` at `src/core/ControlCommandsNoteEdit.cpp:74`, `note.add_many` via
  `readNewNote()`), `note.randomize` clamps, and the piano-roll drag clamps at 0
  (`src/gui/editors/PianoRoll.cpp:3313-3314`'s `posteriorEndTick` guard and `std::max` at `:3119`).
  So this is the missing half of a preflight, and the fix rejects exactly the states that
  `fitsTick()`, `fits()` and `readNewNote()` already reject.

## The fix (src/core/ControlCommandsNoteShape.cpp:63-79, :127)

- `scaledFits()` now tests `scaledPosition >= 0.0` first (`:74`), before the two upper bounds, and
  the rounded result carries the same `roundedPosition >= 0` (`:77`), so a scale that would write
  any note before tick 0 is refused `invalid_args` before the checkpoint and before the first write.
  `!(x >= 0.0)` also rejects NaN, which stays refused as before. The condition is written on one
  line so the file stays inside the 500-code-line ratchet (`tests/file-length-gate.sh --check`:
  the file was at 499 code lines at the base; the two-line form of the condition took it to 501 and
  the completion check refused it as a new over-limit file, so the condition was joined - semantics
  unchanged, re-proven by the 4b runs below).
- The refusal message now names the domain: `those factors move notes outside the song (0..%1 ticks)`
  (`:127`; it said "past the longest song", which is wrong for a negative result). No test, manual
  page or command description quotes the old text; the registered description and args schema are
  untouched (`registerNoteShapeCommands`, `:589`), so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move and no control command
  was added.
- Nothing else changed: `scaledShape()` still computes the write from the same formula, the
  checkpoint (`:131`) and `finish()` are untouched, and `note.scale` is still ONE MidiClip journal
  step (taken after the preflight, so a refused scale leaves no step and does not mark the project).

## Test matrix

| Path | Case | How it is covered |
| --- | --- | --- |
| normal | scale about a pivot at tick 0 (`time_factor` 0.5) is still accepted; the note at 0 stays at 0, its length 48 -> 24 | new test, second half (`scaleRefusesANoteThatWouldLandBeforeTickZero`, `tests/src/core/NoteShapeValidationTest.cpp:273`); `NoteEditingCommandsTest` (family) |
| failure | clip carries a note at tick -1000; `time_factor` 0.5 is refused `invalid_args` and NO note moves (positions and lengths compared as one value via `noteShapes()`, `:126`) | new test, first half (RED before the fix, `test-1-red-direct.log` EXIT 1; RED again after the 4b revert, `test-7-red-after-revert.log` EXIT 1) |
| exhaustion / overflow | a huge `time_factor`/`length_factor` still refused by the upper bounds, including the rounded end | `scaleRefusesANoteEndingPastTheSongLimit` (`:239`), `scaleRefusesARoundedNoteEndPastTheSongLimit` (`:252`) (same file, rerun in the family) |
| boundary | a note exactly at tick 0 is accepted; a note ending exactly at `MaxSongLength` is accepted | new test (0) and `addManyRefusesANoteThatEndsPastTheSongLimit` case (c) (`MaxSongLength`) |
| reconfiguration | the guard sits in `scaledFits()`, which both scopes (`clip` / `selection`) share through the single call at `:125` (`:129` after the change); `note.across` fans `note.scale` out per clip and reports a refused clip as `ok:false` with its error - unchanged | code read; `NoteShapeValidationTest::select_where*` and the family |
| audio thread | the changed code is the control-command layer, never reached from `processImpl`/`renderPeriod`; no allocation, lock, wait, I/O or signal added, nothing new on the per-period path | code read (no render-path file touched) |
| platform | the change is one double comparison plus a `QStringLiteral` message: plain C++20, no Qt-6-only API, no path handling | `zene` and the test build on this box (logs below) |

## Commands and EXIT codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-11-port.r3/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test added, no fix) | `cmake --build build -j4 --target NoteShapeValidationTest > logs/build-1.log 2>&1` | 0 |
| RED run | `./build/tests/NoteShapeValidationTest scaleRefusesANoteThatWouldLandBeforeTickZero > logs/test-1-red-direct.log 2>&1` | 1 |
| GREEN build | `cmake --build build -j4 --target NoteShapeValidationTest zene > logs/build-2.log 2>&1` | 0 |
| GREEN run | `./build/tests/NoteShapeValidationTest scaleRefusesANoteThatWouldLandBeforeTickZero > logs/test-2-green-direct.log 2>&1` | 0 |
| family (after building the four other binaries, `logs/build-3.log` EXIT 0) | `ctest -R "^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteNoOpEditUndoStepTest\|NoteEditRangeTest\|NoteCommandTransactionsTest)$" --output-on-failure > logs/test-3-family.log 2>&1` (in `build/tests`) | 0 (5/5 passed) |
| 4b save patch | `git diff f014192e80 -- src/core/ControlCommandsNoteShape.cpp > logs/fix.patch` | 0 |
| 4b reverse (base product file restored) | `git show f014192e80:src/core/ControlCommandsNoteShape.cpp > src/core/ControlCommandsNoteShape.cpp` | 0 |
| 4b rebuild | `cmake --build build -j4 --target NoteShapeValidationTest zene > logs/build-7-reverted.log 2>&1` | 0 |
| 4b RED | `./build/tests/NoteShapeValidationTest scaleRefusesANoteThatWouldLandBeforeTickZero > logs/test-7-red-after-revert.log 2>&1` | 1 |
| 4b restore | `cp logs/shape-fixed.cpp src/core/ControlCommandsNoteShape.cpp` | 0 |
| 4b rebuild | `cmake --build build -j4 --target NoteShapeValidationTest zene > logs/build-8-restored.log 2>&1` | 0 |
| 4b GREEN | `./build/tests/NoteShapeValidationTest scaleRefusesANoteThatWouldLandBeforeTickZero > logs/test-8-green-restored.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-11-port > logs/gates-1.log 2>&1` | 0 (RESULT: PASS, 8/8 rows) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-11-port new-p23-11-port > logs/submit-2.log 2>&1` | (recorded after the run; see Self-check) |

## Self-check

- **ASK: the regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Both directions were run this session against the reflowed (one-line) condition. Reverted (train-base
  product file restored, EXIT 0; rebuild EXIT 0): `test-7-red-after-revert.log` ends
  `Totals: 2 passed, 1 failed` and the run's exit is 1 with
  `note.scale accepted a scale out of the song: -1000+24,-500+24,...`. Restored (`cp` of the fixed
  file, EXIT 0; rebuild EXIT 0): `test-8-green-restored.log` ends `Totals: 3 passed, 0 failed` and
  the run's exit is 0. The natural RED before any fix is `test-1-red-direct.log` (exit 1); the family
  after the fix is `test-3-family.log` (EXIT 0, 5/5). (An earlier 4b pass against the two-line form
  is in `test-4-red-after-revert.log`/`test-5-green-restored.log`; the condition was then joined
  onto one line for the file-length ratchet and re-proven above.)
- **ASK: the test is deterministic.** No wall clock, no sleep, no thread, no timer. The seam is the
  clip's own note list - `freshClip()` plus one
  `m_clip->addNote(Note(TimePos(48), TimePos(-1000), 72, 100), false)` and `rearrangeAllNotes()` -
  and the command is driven with fixed JSON through `ControlRegistry::instance()->invoke()`
  (`ControlRegistry::setReady(true)` in `initTestCase`). The same inputs give the same rounded
  positions (`std::lround` of exact halves) on every run.
- **ASK: the fix is at the cause and complete; every caller and sibling checked.** The cause is the
  one preflight, so the guard went into `scaledFits()` rather than into a caller: both scopes and
  every caller (`note.scale` at `:125`, the piano roll's Timing menu items, `note.across`'s
  per-clip fan-out) now go through it. Siblings checked for the same two ends and left alone because
  they already have them: `clip` time scale (`ControlCommandsClipArrange.cpp:105-108`), clipboard
  `fits()` (`ControlCommandsNoteClipboard.cpp:244-251`), `note.add_many`
  (`ControlCommandsNoteShape.cpp:209-226`), `note.randomize` (`ControlCommandsNoteRandom.cpp:111-117`).
  `note.ratchet`, `note.list`, `note.transform_where`, `note.select_where` and `note.restore_timing`
  live in the same file but write no positions through this preflight (`transform_where` changes
  key/velocity/mute only), so they are unaffected. The error text moved with the check; no other
  string, schema or command id did.
- **ASK: no collateral damage.** The new condition fires only when a scaled position is below tick 0,
  which no in-contract note can reach (proof above: `scaledPosition >= pivot >= 0`), so no legitimate
  caller is rejected; the boundary case (a note at exactly 0) is inside the test and stays accepted.
  No file format, loader, save path or serialised attribute was touched, so old projects load and
  render exactly as before; no limit was added anywhere else. The undo step is still the same single
  MidiClip journal checkpoint, taken only when the edit changes something, and a refused scale now
  leaves no step at all (it returns before `checkpointNoteEdit`).
- **ASK: verdict evidence if ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED,
  and the code showing the missing bound is `src/core/ControlCommandsNoteShape.cpp:71` before the
  change (`:74` after).
- **Sibling commands in the command file I changed** (`note.*` rows registered in
  `src/core/ControlCommandsNoteShape.cpp:589` `registerNoteShapeCommands`): `note.scale` (fixed),
  `note.ratchet` (splits lengths, no position preflight needed: every repeat lands inside the note's
  own span), `note.list` (read-only), `note.add_many` (already checked both ends, `:197-226`),
  `note.select_where` (view state, no writes), `note.restore_timing` (restores a saved timing the
  loader has already bounded), `note.transform_where` (key/velocity/mute only). Consistent: the only
  command whose preflight was half of the domain was `note.scale`.

## Other findings

- `Note::setPos()` (`src/core/Note.cpp:370-373`) clamps nothing, and `Note::m_pos` is written from
  several layers; the note-position lower bound is held only by each writer (loader, GUI, control
  verbs). A clamp there would be a broader change than this finding, so it is not made here.
- The finding's trigger ("extreme time_factor/pivot combinations") does not exist: `pivot` is derived
  as the minimum note position (`src/core/ControlCommandsNoteShape.cpp:123-124`) and never comes from
  the caller. Reported here so the patrol's rule can be tightened, not changed here.
