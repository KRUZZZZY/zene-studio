FIXED

# cluster new-p18-2 — `note.add_many` silently ignored a misspelled note field

The finding is real. `note.add_many` declared `notes` as a bare array (`arrayProperty()`, no item
schema) and `readNewNote` read the four fields it knew without looking at the others, so
`{key: 60, position: 0, length: 120, velocitiy: 20}` was accepted and the note was added at
`DefaultVolume` (100). The fix refuses an entry key other than `key`, `position`, `length` and
`velocity`, before any note is added, and a regression test fails without it and passes with it.

## Decision: REAL, with the code that shows it

- `src/core/ControlCommandsNoteShape.cpp:620-624` — the registration:
  `objectSchema({{"clip", stringProperty()}, {"notes", arrayProperty()}}, {"clip", "notes"})`.
  `arrayProperty()` is `{"type": "array"}` (`src/core/ControlVocabulary.cpp:98-101`), so it carries
  no `items`.
- `src/core/ControlSchema.cpp:114-126` (`checkArrayItems`) validates an array's elements only when
  the schema declares an `items` object (`:117-118` returns OK otherwise). Nothing validated an
  entry, so the registry's pre-handler check (`src/core/ControlRegistry.cpp:255-259`) passed the
  misspelled entry through.
- `src/core/ControlCommandsNoteShape.cpp:225-242` (before the fix, `readNewNote` at `:204`) read
  `key`, `position`, `length` and `velocity` with `entry.value(...)` and never looked at the entry's
  other keys — an unknown key is simply "not given", so `velocitiy` fell back to `DefaultVolume`
  (`include/volume.h:37`).
- The contract the neighbours keep:
  `note.add` declares its four fields through `objectSchema`
  (`src/core/ControlCommandsNotes.cpp:72-82`), which sets `additionalProperties: false`
  (`src/core/ControlVocabulary.cpp:60-68`), so `note.add` with `velocitiy` is refused by the
  registry. `note.edit` refuses an unknown entry field in the handler
  (`src/core/ControlCommandsNoteEdit.cpp:117-122`, `edits[%1].%2 is not an editable note field`).
  `note.transform_where` refuses an unknown filter key the same way
  (`src/core/ControlCommandsNoteShape.cpp:340-358`, cluster new-p8-37). `note.add_many` was the one
  entry-reading verb that dropped the field instead.

Reproduction before the fix (`logs/test-1.log`, exit 8): the new test's first assertion reports
`Actual (addMany(entryWith("velocitiy", 20))): 0` (Ok) against
`Expected (ControlErrorKind::InvalidArgs): 3` — the command succeeded.

## The fix

`src/core/ControlCommandsNoteShape.cpp:203-221`, a new `readEntryKeys` beside `readNewNote`, and its
call at `:227`:

```cpp
bool readEntryKeys(const QJsonObject& entry, int index, ControlResult* error)
{
	static const QStringList recognized{QStringLiteral("key"), QStringLiteral("position"),
		QStringLiteral("length"), QStringLiteral("velocity")};
	for (auto it = entry.constBegin(); it != entry.constEnd(); ++it)
	{
		if (recognized.contains(it.key())) { continue; }
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("notes[%1] has an unknown field '%2' (key, position, length, velocity)")
				.arg(index).arg(it.key()));
		return false;
	}
	return true;
}
```

The check runs in the same pass as the value checks, so a bad entry still refuses the whole batch
before `clip->addJournalCheckPoint()` (`:257`): one undo step or none, unchanged. `readNewNote` has
one caller, `addNotes` at `:256`, which is the only path into it; `note.add_many` is registered once
(`:620`). The three in-tree producers of `notes` send exactly the four fields — the paint tool
(`src/gui/noteeditor/NoteCanvasGestures.cpp:177-184`), `tests/control-note-editor.py:82` and
`tests/control-fill.py:35,46` — so no caller is refused. No schema and no command changed, so
`control.commands_list` carries the same entry; nothing on the audio thread was touched (this is a
control-command handler on the UI thread, one static `QStringList` scan per entry, an error string
only on refusal).

## Regression test

`tests/src/core/NoteShapeValidationTest.cpp` (existing file for the note-shape verbs),
`addManyRefusesAnUnknownEntryField` at `:185-212`, with helpers `entryWith` (`:110`),
`addMany` (`:120`) and `volumeOfKey` (`:128`):

- (a) `{key 60, position 0, length 120, velocitiy 20}` is `invalid_args` and adds no note;
- (b) the check is on the key, not one spelling: `keys`, `pos`, `lengths`, `vel`, `velocities`,
  `pan`, `selected`, `clip` are each refused, and one bad entry refuses the batch;
- (c) negative control: the four fields an entry reads are still accepted, with `velocity` given
  (100) and left out (`DefaultVolume`), and the clip gains exactly two notes.

Deterministic: it calls `ControlRegistry::invoke` synchronously on the clip `freshClip()` builds
(fixed notes, fixed keys); no timers, sleeps, threads or wall-clock values. The existing test file's
`ctest` name is `NoteShapeValidationTest` (test 343).

## Test matrix

| path | case in the test |
| --- | --- |
| normal | (c) four-field entry accepted, `velocity` given and omitted |
| failure | (a) misspelled `velocitiy` refused; (b) other unknown keys refused |
| exhaustion / atomicity | (b) one bad entry refuses the batch and adds nothing |
| reconfiguration | not a state that this command reads — the clip is resolved per call; no settings, no engine state |
| audio-thread constraints | command handler only; no render/period code, no allocation on the audio thread, no locks, no logging |
| supported platforms | plain C++20 + Qt (`QJsonObject`/`QStringList`), no Qt-6-only API; the same test also builds with Qt 5 and MSVC in hosted CI |

## Commands, with the exit codes from this session

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-2.r1/logs/`. Builds run from the
worktree, `ctest` from `build/tests`; every command writes its own log and is never piped.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target NoteShapeValidationTest -j4` (test added, product code untouched) | `build-1.log` | 0 |
| 2 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-1.log` | **8** — RED, `Actual: 0`, `Expected: 3` |
| 3 | `cmake --build build --target zene NoteShapeValidationTest -j4` (fix applied) | `build-2.log` | 0 |
| 4 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-2.log` | **8** — test's own fault: case (c) asserted `notes().back()`, which is not the added note (clip sorted by position, `Actual 160`). Test fixed to look the note up by key (`volumeOfKey`) |
| 5 | `cmake --build build --target NoteShapeValidationTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-3.log` | 0 |
| 7 | `cmake --build build --target ControlChordWriteTest NoteSelectionIdentityTest NoteTransformTest ReversibilityUndoTest NoteEditingCommandsTest NoteEditRangeTest NoteNoOpEditUndoStepTest NoteCurvesAcrossTest NoteToolsTest -j4` | `build-4.log` | 0 |
| 8 | `ctest -R "^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteEditRangeTest\|NoteNoOpEditUndoStepTest\|NoteCurvesAcrossTest\|NoteToolsTest\|NoteSelectionIdentityTest\|NoteTransformTest\|ReversibilityUndoTest\|ControlChordWriteTest)$" --output-on-failure` | `test-4.log` | 0 (10/10 passed) |
| 9 | `cmake --build build --target ControlNoteScaleVerbsTest ControlNoteExpressionCommandsTest UpgradeExtendedNoteRangeTest NoteToolsValidationTest NoteCommandTransactionsTest ControlNoteNoOpUndoTest -j4` | `build-5.log` | 0 |
| 10 | `ctest -R "^(ControlNoteScaleVerbsTest\|ControlNoteExpressionCommandsTest\|UpgradeExtendedNoteRangeTest\|NoteToolsValidationTest\|NoteCommandTransactionsTest\|ControlNoteNoOpUndoTest\|ControlNoteEditor)$" --output-on-failure` | `test-5.log` | 0 (7/7 passed, `ControlNoteEditor` drives the real `zene` over the socket) |

### Step 4b: the test catches the bug

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 11 | `git diff -- src/core/ControlCommandsNoteShape.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-2.r1/logs/fix.patch` | `fix.patch` (37 lines) | 0 |
| 12 | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-2.r1/logs/fix.patch` | — | 0 |
| 13 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-red.log` | 0 |
| 14 | `ctest -R "^NoteShapeValidationTest$" --output-on-failure` | `test-red.log` | **8** — FAILS: `Actual (addMany(entryWith("velocitiy", 20))): 0`, `Expected: 3` |
| 15 | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-2.r1/logs/fix.patch` | — | 0 |
| 16 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-green.log` | 0 |
| 17 | `ctest -R "^(NoteShapeValidationTest\|…\|ControlNoteEditor)$" --output-on-failure` (the 17-test family of rows 8 and 10) | `test-green.log` | 0 (17/17 passed) |

The patch touches product code only (`git diff -- src/core/ControlCommandsNoteShape.cpp`); the test
file was present in all three runs, so rows 14 and 17 differ only in the fix.

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p18-2`
— log `gates-1.log`, unpiped EXIT 0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Collateral damage

- Old projects and saved data: nothing reads or writes a file differently; the fix is a key check on
  a command argument. Notes are still added through `MidiClip::addNote` with the same journal
  checkpoint and the same one undo step (row 8's `NoteEditingCommandsTest`,
  `NoteNoOpEditUndoStepTest` and `ReversibilityUndoTest` pass).
- A value that is legal is untouched: a note ending exactly at `MaxSongLength` is still addable
  (`addManyRefusesANoteThatEndsPastTheSongLimit` case (c) passes), and `velocity` may still be left
  out (the new test's case (c)).
- No limit or check was added that could refuse another caller: the three producers send exactly
  the four fields, and the socket driver `ControlNoteEditor` (row 10) passes against the rebuilt
  `zene`.
- No control command added, no undo step added, no `src/gui` change (so no GUI harness screenshot),
  no change under `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*`, `AudioEngine*` (so
  no state sequence).

## Files committed

- `src/core/ControlCommandsNoteShape.cpp` (the fix)
- `tests/src/core/NoteShapeValidationTest.cpp` (the regression slot; already registered in
  `tests/fork-sources.txt:154` and `tests/CMakeLists.txt:1055`, no list change needed)

## Self-check

- **Real, not already fixed.** `readEntryKeys` did not exist before this commit; `logs/test-1.log`
  (row 2) shows the command accepting `velocitiy` with the product code untouched, and `git diff`
  before the fix shows only the test file modified.
- **The test fails without the fix and passes with it.** Rows 14 (EXIT 8) and 17 (EXIT 0) with the
  same test file and the inverse patch applied in between (rows 11-16).
- **Deterministic.** `ControlRegistry::invoke` is called synchronously in the test; the clip comes
  from `freshClip()` with fixed notes and keys; there are no timers, sleeps, threads or clock reads,
  and no skip/xfail of any kind was added.
- **Fix at the cause and complete.** The only reader of an `add_many` entry (`readNewNote`, one
  caller `addNotes`, one registration) now checks the entry's keys; the three in-tree producers and
  the socket driver still pass; `note.add` and `note.edit` already keep the same rule, cited above.
- **Small functions.** `readEntryKeys` is a four-entry allow list and one loop with one branch;
  the new test function is three cases plus a loop over eight field names. The gate's complexity
  and file-length rows both report "no new item in your files" (`gates-1.log`).
- **Registration and gates.** `feature_check.py` reported RESULT: PASS with all eight rows PASS (see
  above); no new file was added, so no list file changed.
- **Commands are logged, not piped.** Every row above names its log file, and each EXIT is the
  unpiped code of the command as written.

## Other findings

- `tests/src/core/NoteShapeValidationTest.cpp`'s file comment still says "Four inputs the note-shape
  verbs accepted" while the file has since grown more slots; a comment-only mismatch, left as is.
- `note.list` reports every field of a note (`pan`, `probability`, `selected`, `muted`, …) but
  `note.add_many` takes four of them, so a caller cannot round-trip a listed note through it. That
  is a feature gap, not this bug, and is not changed here.
