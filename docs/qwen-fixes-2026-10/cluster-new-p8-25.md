FALSE-POSITIVE

# Cluster new-p8-25: `note.generate` can place notes past the song limit

`new-p8-25: FALSE-POSITIVE`

## The decision

The finding is that `note.generate` writes generated positions without checking
`MaxSongLength`, although `note.repeat` checks it, and that `steps: 128, step: 3072`
ends at tick 393216, "which exceeds the song limit in builds where that limit is
lower". The asymmetry is real - `repeatNotes()` (`src/core/ControlCommandsNoteTools.cpp:303-312`)
refuses a copy that would end past the limit and `generate()` has no such check - but no
request the command accepts can reach the limit:

* `generate()` writes absolute ticks from the clip's own zero only: each hit sits at
  `i * step` for `i < steps` and is `step` ticks long, because the first `Note`
  constructor argument is the LENGTH (`include/Note.h:106-111`) and the call is
  `Note note(TimePos(step), TimePos(0), key, velocity)`
  (`src/core/ControlCommandsNoteTools.cpp:453-463`). So the last tick the command can
  write is `steps * step`, and it never reads a note, a clip position or a caller
  offset (unlike `note.repeat`, whose copy starts from an existing note that may
  already sit at the edge, or `note.generate_melody`, which takes a `start`).
* Both numbers are bounded by the command's own schema, which confirms them in the
  handler: `steps` 1..128 (`src/core/ControlCommandsNoteTools.cpp:506`, clamp at
  `:421`) and `step` 1..3072 (`:508`, floor at `:433`). `rotate` -128..128 (`:507`)
  only permutes which steps are hit (`euclid()`, `:440`), it never moves a step's
  grid position. Arguments are schema-validated before the handler runs
  (`src/core/ControlRegistry.cpp:255`), so these bounds hold for every caller.
* The song limit is a compile-time constant: `MaxSongLength = 9999 * DefaultTicksPerBar`
  (`include/Song.h:81`) with `DefaultTicksPerBar = 192` (`include/TimePos.h:39`), i.e.
  **1919808 ticks**, identical in every build. A "build where the limit is lower"
  would mean editing that constant.
* The largest legal request therefore ends at `128 * 3072 = 393216` ticks,
  **1526592 ticks inside** the song. Measured this session by the new test
  (`logs/test-4.log`):

```
QINFO  : NoteToolsValidationTest::theLargestGenerateRequestEndsInsideTheSongLimit()
         note.generate's largest grid ends at 393216 ticks; the song limit is 1919808 ticks
PASS   : NoteToolsValidationTest::theLargestGenerateRequestEndsInsideTheSongLimit()
```

A check in `generate()` would therefore be dead code: it could never fire, and the
brief says to change only the buggy behaviour. The finding's own example does not
reproduce, so the verdict is FALSE-POSITIVE.

## What changed, and why a test is still here

No product file changed - `git diff -- src include plugins` is empty (0 lines):

```
$ git diff --stat
 tests/src/core/NoteToolsValidationTest.cpp | 85 ++++++++++++++++++++++++++++++
 1 file changed, 85 insertions(+)
$ git diff -- src include plugins | wc -l
0
```

The three slots added to `tests/src/core/NoteToolsValidationTest.cpp` pin the bound
the verdict rests on, so a later widening of the grid without a limit check fails
loudly instead of moving the defect back in:

* `:255 theLargestGenerateRequestEndsInsideTheSongLimit` - the maximum legal euclid
  request writes 128 notes, the last one ends at exactly `128 * 3072`, asserted
  `<= MaxSongLength` (which is asserted to be `9999 * 192`).
* `:272 theLargestRandomGenerateRequestEndsInsideTheSongLimit` - the other `kind`
  draws from the same `steps` positions and reaches the same last tick.
* `:285 aGenerateGridBeyondTheSchemaIsRefused` - `steps: 129` and `step: 3073` are
  refused with `InvalidArgs` and the clip is untouched, so 128 x 3072 really is the
  furthest grid the command can write.

Helpers `largestNoteEnd()` (`:58`), `largestGenerateArgs()` / `largestGenerateRequest()`
(`:72`, `:79`) keep every function at CCN 1-2. The file is the existing home of the
note tools' degenerate-input regressions (fork file, `tests/fork-sources.txt:2986`,
registered at `tests/CMakeLists.txt:1068`); `NoteToolsTest.cpp` is held at its 489-line
base by the file-length gate, so this is where a note-tool case belongs.

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | euclid, `steps` 128 / `step` 3072 / 128 pulses | 128 notes, last end 393216 (`test-4.log`) |
| other branch | `kind: random`, same grid, seed default | 128 notes, same last end (`test-4.log`) |
| refusal | `steps: 129`, then `step: 3073` | `InvalidArgs`, clip still empty (`test-4.log`) |
| exhaustion | the grid is the bound: the handler clamps `steps`/`step` (`:421`, `:433`) and the schema refuses more | `aGenerateGridBeyondTheSchemaIsRefused` |
| reconfiguration | `rotate` only permutes the hit set (`:440`), `kind` picks from the same `steps` positions, no other input moves a position | covered by both largest-grid slots |
| audio thread | `note.generate` is a control command, dispatched on the UI thread (`src/core/ControlRegistry.cpp:274`); the diff adds no product code and touches no render path | nothing added on the audio thread |
| platforms | the test uses QtTest and Qt containers only, no platform API and no Qt-6-only call; built and run here (GCC 16.2.1, Qt 6.12.0) | `build-3.log` EXIT=0 |

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-25.r1/logs`.

| log | command | EXIT |
| --- | --- | --- |
| `build-1.log` | `cmake --build build --target NoteToolsValidationTest -j4` | 0 |
| `test-1.log` | `cd build/tests && ctest -R '^NoteToolsValidationTest$' --output-on-failure` | 0 (1/1 passed) |
| `test-2.log` | `cd build/tests && ./NoteToolsValidationTest theLargestGenerateRequestEndsInsideTheSongLimit theLargestRandomGenerateRequestEndsInsideTheSongLimit aGenerateGridBeyondTheSchemaIsRefused` | 0 (5 passed, 0 failed) |
| `build-2.log` | `cmake --build build --target NoteToolsTest NoteShapeValidationTest NoteCommandTransactionsTest ControlNoteScaleVerbsTest -j4` | 0 |
| `test-3.log` | `cd build/tests && ctest -R '^(NoteToolsTest\|NoteToolsValidationTest\|NoteShapeValidationTest\|NoteCommandTransactionsTest\|ControlNoteScaleVerbsTest)$' --output-on-failure` | 0 (5/5 passed) |
| `build-3.log` | `cmake --build build --target NoteToolsValidationTest -j4` (after the `qInfo` evidence line) | 0 |
| `test-4.log` | the three slots again, by name | 0 (5 passed, 0 failed, the QINFO line above) |
| `test-5.log` | the same five-test `ctest -R` family after the rebuild | 0 (5/5 passed) |
| `gates-1.log` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8/8) |
| `gates-2.log` | the same gate run after the report was written | 0 (`RESULT: PASS`) |
| `gates-3.log` | the same gate run after the mutant section was added to this report | 0 (`RESULT: PASS`, 8/8) |
| `build-4-mutant.log` | `cmake --build build --target NoteToolsValidationTest -j4` with the temporary product mutation below | 0 |
| `test-6-mutant.log` | `cd build/tests && ctest -R '^NoteToolsValidationTest$' --output-on-failure` (mutant) | 8 (2 failed) |
| `build-5-restored.log` | `git checkout -- src/core/ControlCommandsNoteTools.cpp` then the same build | 0 |
| `test-7-restored.log` | the same `ctest -R '^NoteToolsValidationTest$'` after the restore | 0 (1/1 passed) |
| `gates-4.log` | the gate run after the final report commit | 0 (`RESULT: PASS`, 8/8) |
| `submit-1.log`, `submit-2.log`, `submit-3.log` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-25` | 0, 0, 0 (`RESULT: PASS - submit`) |

Procedure step 4b (reverse the product diff, rebuild, see RED) does not apply: there is
no product hunk to reverse. `git diff -- src include plugins | wc -l` printed `0`, so
the only artefact of this cluster is the test file and this report.

### The test catches the bug it denies (temporary mutant, reverted)

With no fix to reverse, the RED half is shown the other way round: a temporary product
mutation that makes `generate()` do what the finding describes - `note.setPos(TimePos(i
* step))` changed to `note.setPos(TimePos(i * step * 5))` in
`src/core/ControlCommandsNoteTools.cpp:460`, so the grid runs to tick 1953792, past
1919808 - and the test fails (`test-6-mutant.log`, EXIT=8):

```
FAIL!  : NoteToolsValidationTest::theLargestGenerateRequestEndsInsideTheSongLimit() Compared values are not the same
   Actual   (largestNoteEnd(euclid)): 1953792
   Expected (qint64{128} * 3072)    : 393216
   Loc: [../../tests/src/core/NoteToolsValidationTest.cpp(262)]
FAIL!  : NoteToolsValidationTest::theLargestRandomGenerateRequestEndsInsideTheSongLimit() Compared values are not the same
   Actual   (largestNoteEnd(clip)): 1953792
Totals: 6 passed, 2 failed, 0 skipped, 0 blacklisted, 768ms
```

`1953792 > 1919808`, which is the finding's scenario. The mutant trips the exact-value
`QCOMPARE` first (it returns from the slot on failure, so the `QVERIFY2(... <=
MaxSongLength)` on the next line is not reached in that run; a grid that satisfied the
`QCOMPARE` but still ended past 1919808 would be refused by it). The mutation was reverted with
`git checkout -- src/core/ControlCommandsNoteTools.cpp`, rebuilt (`build-5-restored.log`,
EXIT=0) and the same test passed again (`test-7-restored.log`, EXIT=0); `git status`
was clean afterwards.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** No
  product change exists, so there is nothing of mine to revert (`git diff -- src include
  plugins` is empty, `wc -l` = 0). The equivalent proof is the temporary mutant above:
  with `generate()` writing `i * step * 5` the two largest-grid slots FAIL
  (`test-6-mutant.log`, ctest EXIT=8, actual 1953792 > the 1919808 limit), and after
  `git checkout` of the product file and a rebuild the same slots PASS
  (`test-7-restored.log`, EXIT=0). On the unmutated tree the slots pass and print the
  measured numbers (`test-4.log`: 393216 vs 1919808, EXIT=0).
* **The test is deterministic.** No timing, sleeps, threads or races: the seed is fixed
  (default), and with `pulses == steps` every one of the 128 steps is a hit under both
  kinds, so nothing depends on the draw. Values are injected as JSON arguments; the only
  seam is `ControlRegistry::invoke`, the same path the GUI and the socket use.
* **The fix is at the cause and complete: every caller and sibling checked.** There is no
  fix to place, and the sweep explains the asymmetry: `note.repeat`
  (`src/core/ControlCommandsNoteTools.cpp:303-312`) and `note.generate_melody`
  (`src/core/ControlCommandsNoteMelody.cpp:200-204`) check because their inputs can
  reach the edge (an existing note near it, a caller `start`); `note.add_many`
  checks (`src/core/ControlCommandsNoteShape.cpp:193-200`, used at `:217`),
  `note.edit`/`note.move` check (`src/core/ControlCommandsNoteEdit.cpp:166-168`, `:215-218`),
  `note.record` checks (`src/core/ControlCommandsNoteRecord.cpp:197-201`). The note tools
  without a limit check cannot reach it: `note.flam` puts a grace note before its
  source, `note.arpeggiate` plays inside the chord's own span, `note.rotate` wraps
  inside the clip length, `note.ratchet` splits inside the source note
  (`src/core/ControlCommandsNoteShape.cpp:171`). `generate()` is the one unchecked
  writer and is bounded to 393216 ticks by its own schema. No `ControlCommands` product
  file changed, so the sibling-command question lists nothing.
* **No collateral damage.** No product code, schema, save format or limit changed: old
  projects load and render exactly as before, and no caller gained a new rejection. The
  only new code is in the test binary.
* **FALSE-POSITIVE evidence.** `src/core/ControlCommandsNoteTools.cpp:453-463` (the
  generated ticks), `:506` and `:508` (the schema bounds, confirmed by the clamps at
  `:421` and `:433`), `include/Song.h:81` with `include/TimePos.h:39` (1919808 ticks),
  and the measured `393216 <= 1919808` in `logs/test-4.log`.
* **Undo.** Untouched: no command, checkpoint or reversibility row changed;
  `note.generate` still takes its one MidiClip journal checkpoint (`:455`) after the hit
  set is decided.

## Other findings

* `note.add` (`src/core/ControlCommandsNotes.cpp:105-106`, handler `:131-140`) takes
  `position` 0..MaxSongLength and `length` 0..MaxSongLength and never checks their sum,
  and `Note::setLength` assigns without clamping (`src/core/Note.cpp:362-365`), so a
  legal request such as `position: MaxSongLength, length: 24` looks like it would write a
  note ending past the limit - unlike `note.move`, which refuses exactly that
  (`tests/src/core/ControlEditCommandsTestParts1.h:103-109`). Found by code reading only;
  not run here, and out of scope for this cluster (`note.add_many` was cluster 4816).
