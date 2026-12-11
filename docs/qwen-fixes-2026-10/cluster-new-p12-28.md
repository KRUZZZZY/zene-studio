FIXED

# Cluster new-p12-28: repeated and generated notes inherit the source note's original timing

`new-p12-28: FIXED`

## The decision (REAL)

`Note` keeps the timing it had before its first quantise - `m_unquantisedPos` /
`m_unquantisedLength`, the pair `note.restore_timing` puts back
(`include/Note.h:205-210`: `hasUnquantisedTiming`, `rememberTiming`, `restoreTiming`,
`forgetTiming`; written by `Note::rememberTiming` `src/core/Note.cpp:304-309`, put back by
`Note::restoreTiming` `src/core/Note.cpp:311-318`, and saved as `qpos`/`qlen`
`src/core/Note.cpp:617-618`, read back at `src/core/Note.cpp:123-124`).

Three note tools built their notes by copying the source `Note` object whole, so every
generated note carried the SOURCE's original timing:

| command | the copy (before the fix) | the same file's sibling that already cleared it |
|---|---|---|
| `note.repeat` | `Note copy = *note;` - `src/core/ControlCommandsNoteTools.cpp:322` | `note.ratchet` `src/core/ControlCommandsNoteShape.cpp:165`, `note.slice` `src/core/ControlCommandsNoteClipboard.cpp:153` |
| `note.flam` | `Note grace = *note;` - `src/core/ControlCommandsNoteTools.cpp:237` | `note.rotate`'s wrapped half `src/core/ControlCommandsNoteTools.cpp:391` |
| `note.arpeggiate` | `Note step = voices[...]` - `src/core/ControlCommandsNoteTools.cpp:188` | (same as above) |

`note.restore_timing` (`src/core/ControlCommandsNoteShape.cpp:242-266`) then moved such a
generated note back to where its SOURCE sat before that source's first quantise - a
position the generated note never held. `note.generate` is not affected: it builds a fresh
`Note` (`src/core/ControlCommandsNoteTools.cpp:460`), as does `note.add_many`
(`src/core/ControlCommandsNoteShape.cpp:222`).

Measured, with the product hunk reverted (`logs/test-4b-timing-red.log`, `EXIT=8`):

```
FAIL!  : NoteToolsTimingTest::aRepeatCopyKeepsNoTimingOfItsSource() '!copy->hasUnquantisedTiming()' returned FALSE. (a repeat copy kept its source's pre-quantise timing)
   Loc: [../../tests/src/core/NoteToolsTimingTest.cpp(107)]
FAIL!  : NoteToolsTimingTest::aFlamGraceNoteKeepsNoTimingOfItsSource() '!grace->hasUnquantisedTiming()' returned FALSE. (the grace note kept its source's pre-quantise timing)
   Loc: [../../tests/src/core/NoteToolsTimingTest.cpp(124)]
FAIL!  : NoteToolsTimingTest::anArpeggioStepKeepsNoTimingOfItsChord() '!step->hasUnquantisedTiming()' returned FALSE. (an arpeggio step kept its chord member's pre-quantise timing)
   Loc: [../../tests/src/core/NoteToolsTimingTest.cpp(141)]
0% tests passed, 1 tests failed out of 1
```

## The fix (at the cause)

`src/core/ControlCommandsNoteTools.cpp` - the same one-line contract the siblings already
apply (`Note::forgetTiming()`), on each note a tool GENERATES:

* `:193` `step.forgetTiming();` - an arpeggio step (with the reason written out at `:189-192`);
* `:238` `grace.forgetTiming();` - a flam's grace note;
* `:323` `copy.forgetTiming();` - a repeat copy.

Nothing else changed: the commands' argument schemas, their journal checkpoint
(`clip->addJournalCheckPoint()` before the loop, one step per command), their replies and
their reversibility classes are untouched, no control command was added, so
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged.
`Note::forgetTiming()` writes two ints (`include/Note.h:210`); these handlers run on the
control thread, not the audio thread.

## The regression test

`tests/src/core/NoteToolsTimingTest.cpp` (new file, 5 cases: `initTestCase`,
`aRepeatCopyKeepsNoTimingOfItsSource`, `aFlamGraceNoteKeepsNoTimingOfItsSource`,
`anArpeggioStepKeepsNoTimingOfItsChord`, `cleanupTestCase`). Each case makes a note that
keeps a pre-quantise timing of tick 0 (`Note::rememberTiming()` then `setPos(48)`) - the
state `groove.quantize` leaves behind - runs the tool, asserts the generated notes carry no
original timing, then runs `note.restore_timing` and asserts the source returns to tick 0
while the generated notes stay where the tool put them (repeat: 96/144, flam: 45; the
arpeggio reports `restored: 0`).

Why a new file rather than `tests/src/core/NoteToolsTest.cpp`: that file is at its
file-length ratchet. Adding the three cases there produced
`FAIL file-length NEW: new file over 500 lines: tests/src/core/NoteToolsTest.cpp (555)`
(`logs/gates-1.log`), so the cases moved to a sibling test file, registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt` (fork-NEW code) and `tests/all-sources.txt`
(whose own recipe reproduces: `bash tests/all-sources-reproduce.sh` -> `EXIT=0`,
"REPRODUCES").

Registration of the new file is part of this commit:

* `tests/CMakeLists.txt` - `src/core/NoteToolsTimingTest.cpp` in `set(LMMS_TESTS ...)`, next to `NoteToolsValidationTest.cpp`;
* `tests/fork-sources.txt` - `tests/src/core/NoteToolsTimingTest.cpp`;
* `tests/all-sources.txt` - the generated manifest's entry (verified by its recipe).

## Commands and their exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-28.r1/logs`.

Builds (from the worktree root; `-j4`, as the brief requires):

| command | log | exit |
|---|---|---|
| `cmake --build build --target NoteToolsTest -j4` (RED harness, first attempt inside `NoteToolsTest.cpp`) | `build-1.log` | 0 |
| `cmake --build build --target zene NoteToolsTest -j4` (fix in) | `build-2.log` | 0 |
| `cmake --build build -j4 --target NoteToolsValidationTest NoteEditingCommandsTest NoteEditRangeTest NoteCommandTransactionsTest NoteCurvesAcrossTest NoteShapeValidationTest NoteNoOpEditUndoStepTest NoteTransformTest` | `build-3-family.log` | 0 |
| `cmake --build build --target zene NoteToolsTest -j4` (product hunk reverted) | `build-4-reversed.log` | 0 |
| `cmake --build build --target zene NoteToolsTest -j4` (hunk re-applied) | `build-5-reapplied.log` | 0 |
| `cmake --build build --target zene` then `cmake --build build --target NoteToolsTimingTest -j4` (first build of the new test; the first call regenerates the lane makefiles because `tests/CMakeLists.txt` gained a target) | `build-6a-regen.log` | `EXIT1=0`, `EXIT2=0` |
| `cmake --build build --target zene NoteToolsTimingTest -j4` (product hunk reverted - step 4b) | `build-7-reversed.log` | 0 |
| `cmake --build build --target zene NoteToolsTimingTest -j4` (hunk re-applied - step 4b) | `build-8-reapplied.log` | 0 |

Tests (from `build/tests`):

| command | log | exit |
|---|---|---|
| `ctest -R '^NoteToolsTest$' --output-on-failure` - first RED, before any fix | `test-red-1.log` | 8 (3 failures, the 3 new cases) |
| `ctest -R '^NoteToolsTest$' --output-on-failure` - after the fix | `test-green-1.log` | 0 |
| `ctest -R '^NoteToolsTest$' -V` | `test-green-verbose.log` | 0 (`Totals: 31 passed, 0 failed, 0 skipped`) |
| `ctest -R "Note" --output-on-failure` - whole note family, most binaries unbuilt in this tree | `test-family-1.log` | 8 (see Other findings) |
| `ctest -R '^(NoteToolsTest\|NoteToolsValidationTest\|NoteEditingCommandsTest\|NoteEditRangeTest\|NoteCommandTransactionsTest\|NoteCurvesAcrossTest\|NoteShapeValidationTest\|NoteNoOpEditUndoStepTest\|NoteTransformTest)$'` | `test-family-2.log` | 0 (`100% tests passed out of 9`) |

Step 4b, with the product change reverted (`git diff -- src/core/ControlCommandsNoteTools.cpp > .../logs/fix.patch`):

| command | exit |
|---|---|
| `git diff -- src/core/ControlCommandsNoteTools.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-28.r1/logs/fix.patch` | `DIFF_EXIT=0` |
| `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-28.r1/logs/fix.patch` | `REVERSE_EXIT=0` |
| `cmake --build build --target zene NoteToolsTimingTest -j4` -> `logs/build-7-reversed.log` | `EXIT=0` |
| `cd build/tests && ctest -R '^NoteToolsTimingTest$' --output-on-failure` -> `logs/test-4b-timing-red.log` | `EXIT=8` (RED, 3 failures above) |
| `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-28.r1/logs/fix.patch` | `REAPPLY_EXIT=0` |
| `cmake --build build --target zene NoteToolsTimingTest -j4` -> `logs/build-8-reapplied.log` | `EXIT=0` |
| `cd build/tests && ctest -R '^NoteToolsTimingTest$' --output-on-failure` -> `logs/test-4b-timing-green.log` | `EXIT=0` |
| `ctest -R '^NoteToolsTimingTest$' -V` -> `logs/test-4b-timing-green-verbose.log` | `EXIT=0` (`Totals: 5 passed, 0 failed, 0 skipped`) |
| `ctest -R '^(NoteToolsTimingTest\|...10 tests...)$'` -> `logs/test-family-3.log` | `EXIT=0` (`100% tests passed out of 10`) |

Gates and checks:

| command | log | exit |
|---|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (first run, before moving the test) | `gates-1.log` | 1 (`FAIL file-length`) |
| `bash tests/all-sources-reproduce.sh` | `all-sources-1.log` | 0 (`REPRODUCES`) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (final) | `gates-2.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (again with this report in the tree, 6 changed files) | `gates-3.log` | 0 |

```
feature-check kads-new-p12-28 (base 34b5e30a2, 5 changed files; logs in .../build/feature-check)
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

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** `git apply -R .../fix.patch` then rebuild then
  `ctest -R '^NoteToolsTimingTest$'` -> `EXIT=8` (three failures, quoted above);
  `git apply .../fix.patch` then rebuild then the same run -> `EXIT=0`, `Totals: 5 passed,
  0 failed, 0 skipped`. The same pair was also proven inside `NoteToolsTest.cpp` before the
  file moved (`test-4b-red.log` `EXIT=8`, `test-4b-green.log` `EXIT=0`).
* **The test is deterministic.** No clock, no sleep, no thread, no random draw. The timing
  state is injected through the product's own seam: `Note::rememberTiming()` at tick 0, then
  `setPos(48)` - exactly what a quantise does (`src/core/NoteTransform.cpp:281`, `:348`). The
  assertions read `Note::hasUnquantisedTiming()` and `Note::pos()`, and the repeat/flam cases
  also read the position after `note.restore_timing`, so the failure is the data, not the
  schedule.
* **The fix is at the cause and complete; siblings stay consistent.** The cause is a copy
  made with `Note`'s implicit copy constructor, which copies `m_unquantisedPos` /
  `m_unquantisedLength`. Siblings already clearing it: `note.ratchet`
  `src/core/ControlCommandsNoteShape.cpp:165`, `note.slice`
  `src/core/ControlCommandsNoteClipboard.cpp:153`, `note.rotate`'s wrapped half
  `src/core/ControlCommandsNoteTools.cpp:391`, `note.restore_timing`'s freeze
  `src/core/ControlCommandsNoteShape.cpp:260`. Siblings that need none: `note.generate`
  builds a fresh `Note` (`:460`), `note.add_many` does too
  (`src/core/ControlCommandsNoteShape.cpp:218`), `note.move_to_track`
  (`src/core/ControlCommandsNoteMoves.cpp:77`) moves the SAME note, so its timing must
  travel with it, and linked-clip members (`src/core/ClipLinks.cpp:196`) are the same note's
  content. The wider path: `note.across` (`src/core/ControlCommandsNoteAcross.cpp:52-58`)
  offers neither `repeat`, `flam` nor `arpeggiate`, so there is no second entrance into
  these three handlers; the GUI entries (`src/gui/noteeditor/NoteEditorMenus.cpp:90-93`) run
  the registered commands themselves, so they get the fix with no GUI change.
* **No collateral damage.** No limit, check or schema was added; the commands' success
  results and undo steps are unchanged. Old projects load exactly as before:
  `Note::loadSettings` (`src/core/Note.cpp:123-124`) is untouched and still reads `qpos` /
  `qlen` when present, so a project saved before this fix keeps the timing its notes carry;
  the only difference is that notes saved AFTER it never claim a pre-quantise timing they
  never had (`src/core/Note.cpp:617-618`). `note.list`'s per-note `quantised` flag
  (`src/core/ControlCommandsNoteShared.h:61`) now reads `false` for generated notes, which is
  the true state. The 10-test note family is green (`test-family-3.log`, `EXIT=0`), including
  `NoteToolsTest` itself (unchanged file, 31 cases).
* **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED and the RED run
  above reproduces the finding on this branch's base code
  (`git show 34b5e30a2:src/core/ControlCommandsNoteTools.cpp` carried `Note copy = *note;`
  with no `forgetTiming()`).

## Other findings

* **`note.copy` / `note.cut` / `note.paste` / `note.duplicate` are the same class of
  defect, and were left alone on purpose.** The clipboard stores the note whole
  (`src/core/ControlCommandsNoteClipboard.cpp:174-185`) and paste re-adds it at an offset
  (`:229-241`), so a pasted copy still carries the source's pre-quantise timing and
  `note.restore_timing` would move it back to the source's original position. That is the
  clipboard's "everything the note carries" contract rather than a generated note, and it is
  outside this finding's scope, so changing it here would be unreported behaviour. Needs its
  own finding and its own test.
* **`NoteCanvasComplexityGate` fails in this environment** - `complexity-gate: lizard is not
  installed — run: pip install lizard` (`test-family-1.log`). It failed identically with the
  product hunk reverted (`test-4b-unrelated-without-fix.log`, `EXIT=8`), so it is not
  collateral damage from this change.
* **`ControlNoteEditor` is flaky in this environment, not broken by this fix.** It failed in
  `test-family-1.log` ("a real instrument is available for the conversion (devices=[])") and
  passed, with the fix reverted, in `test-4b-unrelated-without-fix.log` and again, with the
  fix in, in `test-family-3.log`. Worth its own investigation: the driver's instrument
  precondition depends on plugin-scan state.
* Twenty-three other `ctest -R "Note"` targets report "Not Run" in this lane because their
  binaries were never built here (`test-family-1.log`); the ten that matter for this area
  were built and run (`test-family-3.log`).
