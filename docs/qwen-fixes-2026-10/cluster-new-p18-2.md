FIXED

# cluster new-p18-2 — `note.add_many` silently ignored a misspelled note field

The finding is real. `note.add_many` declared `notes` as a bare array (`arrayProperty()`, no item
schema) and `readNewNote` read the four fields it knew without looking at the others, so
`{key: 60, position: 0, length: 120, velocitiy: 20}` was accepted and the note was added at
`DefaultVolume` (100). The fix refuses an entry key other than `key`, `position`, `length` and
`velocity`, before any note is added, and a regression test fails without it and passes with it.

## Decision: REAL, with the code that shows it

- `src/core/ControlCommandsNoteShape.cpp:600-604` (the registration):
  `objectSchema({{"clip", stringProperty()}, {"notes", arrayProperty()}}, {"clip", "notes"})`.
  `arrayProperty()` is `{"type": "array"}` (`src/core/ControlVocabulary.cpp:98-101`), so it carries
  no `items`.
- `src/core/ControlSchema.cpp:114-126` (`checkArrayItems`) validates an array's elements only when
  the schema declares an `items` object (`:117-118` returns OK otherwise). Nothing validated an
  entry, so the registry's pre-handler check (`src/core/ControlRegistry.cpp:255-259`) passed the
  misspelled entry through.
- `src/core/ControlCommandsNoteShape.cpp:205-223` (before the fix, `readNewNote` at `:204`) reads
  `key`, `position`, `length` and `velocity` with `entry.value(...)` and never looks at the entry's
  other keys — an unknown key is simply "not given", so `velocitiy` fell back to `DefaultVolume`
  (`include/volume.h:37`).
- The contract the neighbours keep: `note.add` declares its four fields through `objectSchema`
  (`src/core/ControlCommandsNotes.cpp:72-82`), which sets `additionalProperties: false`
  (`src/core/ControlVocabulary.cpp:60-68`), so `note.add` with `velocitiy` is refused by the
  registry. `note.edit` refuses an unknown entry field in the handler
  (`src/core/ControlCommandsNoteEdit.cpp:117-122`, `edits[%1].%2 is not an editable note field`), and
  `note.transform_where` refuses an unknown filter key the same way
  (`src/core/ControlCommandsNoteShape.cpp:340-358`, cluster new-p8-37). `note.add_many` was the one
  entry-reading verb that dropped the field instead.

Reproduction before the fix (`logs/test-1.log` and `logs/test-red2.log`, both exit 8): the new
test's first assertion reports `Actual (addMany(entryWith("velocitiy", 20))): 0` (Ok) against
`Expected (ControlErrorKind::InvalidArgs): 3` — the command succeeded.

## The fix

The check lives beside the other note-vocabulary rules, `control::readNoteEntryKeys`:
declared at `include/ControlNoteShared.h:103`, defined at `src/core/ControlNoteShared.cpp:74-90`,
called from `readNewNote` at `src/core/ControlCommandsNoteShape.cpp:207`.

```cpp
bool readNoteEntryKeys(const QJsonObject& entry, int index, ControlResult* error)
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

It did not start there: the first commit put the same loop next to `readNewNote`, and the
file-length ratchet rejected it — `src/core/ControlCommandsNoteShape.cpp` was at 499 code lines and
the added 15 took it to 514, over the gate's 500 (`logs/gates-3.log`, `logs/submit-1.log`; the
gate's own listing printed `514 src/core/ControlCommandsNoteShape.cpp`). Moving the helper to the
shared note file leaves one added line there, so the file sits at 500 and the gate passes
(`logs/gates-5.log`); the baseline was not touched. This is the shape the report describes.

The check runs in the same pass as the value checks, so a bad entry still refuses the whole batch
before `clip->addJournalCheckPoint()` (`src/core/ControlCommandsNoteShape.cpp:237`): one undo step or
none, unchanged. `readNewNote` has one caller, `addNotes`, which is the only path into it, and
`note.add_many` is registered once. The three in-tree producers of `notes` send exactly the four
fields — the paint tool (`src/gui/noteeditor/NoteCanvasGestures.cpp:177-184`),
`tests/control-note-editor.py:82` and `tests/control-fill.py:35,46` — so no caller is refused. No
schema and no command changed, so `control.commands_list` carries the same entry; nothing on the
audio thread was touched (a control-command handler on the UI thread, one static `QStringList` scan
per entry, an error string only on refusal).

## Regression test

`tests/src/core/NoteShapeValidationTest.cpp` (the existing file for the note-shape verbs),
`addManyRefusesAnUnknownEntryField` at `:185-212`, with helpers `entryWith` (`:110`),
`addMany` (`:120`) and `volumeOfKey` (`:128`):

- (a) `{key 60, position 0, length 120, velocitiy 20}` is `invalid_args` and adds no note;
- (b) the check is on the key, not one spelling: `keys`, `pos`, `lengths`, `vel`, `velocities`,
  `pan`, `selected`, `clip` are each refused, and one bad entry refuses the batch;
- (c) negative control: the four fields an entry reads are still accepted, with `velocity` given
  (100) and left out (`DefaultVolume`), and the clip gains exactly two notes.

Deterministic: it calls `ControlRegistry::invoke` synchronously on the clip `freshClip()` builds
(fixed notes, fixed keys); no timers, sleeps, threads or wall-clock values, and no skip. The
`ctest` name is `NoteShapeValidationTest` (test 343).

## Test matrix

| path | case in the test |
| --- | --- |
| normal | (c) four-field entry accepted, `velocity` given and omitted |
| failure | (a) misspelled `velocitiy` refused; (b) other unknown keys refused |
| exhaustion / atomicity | (b) one bad entry refuses the batch and adds nothing |
| reconfiguration | not a state this command reads — the clip is resolved per call; no settings, no engine state |
| audio-thread constraints | command handler only; no render/period code, no allocation on the audio thread, no locks, no logging |
| supported platforms | plain C++20 + Qt (`QJsonObject`/`QStringList`), no Qt-6-only API; the same test builds with Qt 5 and MSVC in hosted CI |

## Commands, with the exit codes from this session

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-2.r1/logs/`. Builds run from the
worktree, `ctest` from `build/tests`; every command writes its own log and is never piped.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target NoteShapeValidationTest -j4` (test added, product code untouched) | `build-1.log` | 0 |
| 2 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-1.log` | **8** — RED, `Actual: 0`, `Expected: 3` |
| 3 | `cmake --build build --target zene NoteShapeValidationTest -j4` (first fix, helper inline) | `build-2.log` | 0 |
| 4 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-2.log` | **8** — the test's own fault: case (c) asserted `notes().back()`, which is not the added note (the clip sorts by position; `Actual 160`). Fixed by looking the note up by key (`volumeOfKey`) |
| 5 | `cmake --build build --target NoteShapeValidationTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R NoteShapeValidationTest --output-on-failure` | `test-3.log` | 0 |
| 7 | `cmake --build build --target ControlChordWriteTest NoteSelectionIdentityTest NoteTransformTest ReversibilityUndoTest NoteEditingCommandsTest NoteEditRangeTest NoteNoOpEditUndoStepTest NoteCurvesAcrossTest NoteToolsTest -j4` | `build-4.log` | 0 |
| 8 | `ctest -R "^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteEditRangeTest\|NoteNoOpEditUndoStepTest\|NoteCurvesAcrossTest\|NoteToolsTest\|NoteSelectionIdentityTest\|NoteTransformTest\|ReversibilityUndoTest\|ControlChordWriteTest)$" --output-on-failure` | `test-4.log` | 0 (10/10 passed) |
| 9 | `cmake --build build --target ControlNoteScaleVerbsTest ControlNoteExpressionCommandsTest UpgradeExtendedNoteRangeTest NoteToolsValidationTest NoteCommandTransactionsTest ControlNoteNoOpUndoTest -j4` | `build-5.log` | 0 |
| 10 | `ctest -R "^(ControlNoteScaleVerbsTest\|ControlNoteExpressionCommandsTest\|UpgradeExtendedNoteRangeTest\|NoteToolsValidationTest\|NoteCommandTransactionsTest\|ControlNoteNoOpUndoTest\|ControlNoteEditor)$" --output-on-failure` | `test-5.log` | 0 (7/7 passed; `ControlNoteEditor` drives the real `zene` over the socket) |
| 11 | `git diff -- src/core/ControlCommandsNoteShape.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 12 | `git apply -R logs/fix.patch` (inline fix reverted) | — | 0 |
| 13 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-red.log` | 0 |
| 14 | `ctest -R "^NoteShapeValidationTest$" --output-on-failure` | `test-red.log` | **8** — FAILS: `Actual 0`, `Expected 3` |
| 15 | `git apply logs/fix.patch` | — | 0 |
| 16 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-green.log` | 0 |
| 17 | the 17-test family of rows 8 and 10, `--output-on-failure` | `test-green.log` | 0 (17/17) |
| 18 | `python3 …/feature_check.py <worktree>` | `gates-1.log` | 0 (PASS printed; see Self-check — the first gates runs did not catch the file-length item) |
| 19 | commit `0af5e944f0` | — | 0 |
| 20 | `python3 …/submit_check.py <worktree> new-p18-2` | `submit-1.log` | **1** — `FAIL gates (feature_check.py)` / `NEW: new file over 500 lines: src/core/ControlCommandsNoteShape.cpp (514)` |
| 21 | `python3 …/feature_check.py <worktree>` (after the report was written) | `gates-2.log` | 0 (PASS printed) |
| 22 | `python3 …/feature_check.py <worktree>` (after the commit) | `gates-3.log` | **1** — `FAIL file-length NEW: … (514)`; the gate's own listing shows 514 code lines |
| 23 | the move: `readNoteEntryKeys` into `include/ControlNoteShared.h` + `src/core/ControlNoteShared.cpp`, one-line call in the shape file | — | — |
| 24 | `cmake --build build --target zene NoteShapeValidationTest ControlChordWriteTest … ControlNoteNoOpUndoTest -j4` (16 targets, header changed) | `build-6.log` | 0 |
| 25 | the same 17-test family, `--output-on-failure` | `test-6.log` | 0 (17/17) |
| 26 | `python3 …/feature_check.py <worktree>` | `gates-4.log` | 0 (PASS, all eight rows) |

### Step 4b, on the committed code

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 27 | `git diff 34b5e30a2 -- src/core/ControlCommandsNoteShape.cpp src/core/ControlNoteShared.cpp include/ControlNoteShared.h > logs/fix.patch` (base → fixed, 76 lines) | `fix.patch` | 0 |
| 28 | `git apply -R logs/fix.patch` | — | 0 |
| 29 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-red2.log` | 0 |
| 30 | `ctest -R "^NoteShapeValidationTest$" --output-on-failure` | `test-red2.log` | **8** — FAILS at `Actual (addMany(entryWith("velocitiy", 20))): 0`, `Expected: 3` |
| 31 | `git apply logs/fix.patch` | — | 0 |
| 32 | `cmake --build build --target zene NoteShapeValidationTest -j4` | `build-green2.log` | 0 |
| 33 | the 17-test family, `--output-on-failure` | `test-green2.log` | 0 (17/17) |
| 34 | `python3 …/feature_check.py <worktree>` | `gates-5.log` | 0 (PASS) |

Rows 27-33 keep the test file (committed at `0af5e944f0`) in place in all three runs; only the three
product files differ between rows 30 and 33.

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p18-2`
— log `gates-5.log`, unpiped EXIT 0:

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
  checkpoint and the same one undo step (`NoteEditingCommandsTest`, `NoteNoOpEditUndoStepTest` and
  `ReversibilityUndoTest` pass in rows 25 and 33).
- A value that is legal is untouched: a note ending exactly at `MaxSongLength` is still addable
  (`addManyRefusesANoteThatEndsPastTheSongLimit` case (c) passes), and `velocity` may still be left
  out (the new test's case (c)).
- No limit or check was added that could refuse another caller: the three producers send exactly the
  four fields, and the socket driver `ControlNoteEditor` passes against the rebuilt `zene`.
- `control::readNoteEntryKeys` is a new function in an existing shared file; nothing calls it
  besides `readNewNote`, so no other command's behaviour changes. No gate limit or baseline was
  touched (the 500-line limit stayed where it was and the file was brought back under it).
- No control command added, no undo step added, no `src/gui` change (so no GUI harness screenshot),
  no change under `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*`, `AudioEngine*` (so
  no state sequence).

## Files committed

- `include/ControlNoteShared.h`, `src/core/ControlNoteShared.cpp` (the shared key check)
- `src/core/ControlCommandsNoteShape.cpp` (its one-line call in `readNewNote`)
- `tests/src/core/NoteShapeValidationTest.cpp` (the regression slot; already registered in
  `tests/fork-sources.txt:154` and `tests/CMakeLists.txt:1055`, no list change needed)

## Self-check

- **Real, not already fixed.** `readNoteEntryKeys` did not exist before this work; `logs/test-1.log`
  (row 2) shows the command accepting `velocitiy` with the product code untouched, and the diff
  before the first commit shows only the test file modified.
- **The test fails without the fix and passes with it.** Rows 30 (EXIT 8) and 33 (EXIT 0), same test
  file, with the product patch reversed in between (rows 27-33). The earlier cycle on the inline
  version is rows 11-17 with the same result.
- **Deterministic.** `ControlRegistry::invoke` is called synchronously in the test; the clip comes
  from `freshClip()` with fixed notes and keys; no timers, sleeps, threads or clock reads; no
  `QSKIP`/`QEXPECT_FAIL` anywhere in the file.
- **Fix at the cause and complete.** The only reader of an `add_many` entry (`readNewNote`, one
  caller `addNotes`, one registration) now checks the entry's keys; the three in-tree producers and
  the socket driver still pass; `note.add` (schema), `note.edit` (`isEditField`) and
  `note.transform_where` (`readFilterKeys`) already keep the same rule — cited above — so the family
  is consistent.
- **Gates, honestly.** The first two `feature_check.py` runs printed PASS while the gate's own
  listing had the file at 514 code lines; `submit_check.py` (row 20) and the run after the commit
  (row 22) reported it as FAIL. That is why the helper was moved into `ControlNoteShared` instead of
  staying inline: the shape file is back at 500 code lines and `file-length` passes for real
  (`gates-4.log`, `gates-5.log`). No baseline or limit was edited.
- **Small functions.** `readNoteEntryKeys` is a four-entry allow list and one loop with one branch;
  the new test function is three cases plus a loop over eight field names. The gate's complexity and
  file-length rows report "no new item in your files" (`gates-5.log`).
- **Registration.** No new file was added; the gates' `fork-sources`, `all-sources-reproduce` and
  `no-upstream-regression` rows pass (`gates-5.log`).
- **Not ALREADY-FIXED or FALSE-POSITIVE, so there is no code citation to give for that ASK.** The
  verdict is FIXED: the pre-fix behaviour is reproduced in rows 2 and 30 (`Actual 0`, `Expected 3`),
  and `readNoteEntryKeys` is new in this branch.
- **Commands are logged, not piped.** Every row above names its log file, and each EXIT is the
  unpiped code of the command as written.

### submit_check result

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-2`
— log `submit-2.log`, EXIT 0:

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p18-2.md
  PASS  tests added or changed - tests/src/core/NoteShapeValidationTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The earlier run (`submit-1.log`, EXIT 1) failed on the gates row for the file-length item described
above; that is what the move in row 23 fixed.

## Other findings

- `tests/src/core/NoteShapeValidationTest.cpp`'s file comment still says "Four inputs the note-shape
  verbs accepted" while the file has since grown more slots; a comment-only mismatch, left as is.
- `tests/file-length-gate.sh` lets a file sit exactly at 500 code lines, which is why this file now
  has no headroom. The next edit there will trip the ratchet; that is the gate working as designed,
  not something this job should re-anchor.
- `note.list` reports every field of a note (`pan`, `probability`, `selected`, `muted`, …) but
  `note.add_many` takes four of them, so a caller cannot round-trip a listed note through it. A
  feature gap, not this bug, and not changed here.
