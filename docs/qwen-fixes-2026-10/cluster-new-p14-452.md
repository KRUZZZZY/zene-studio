FIXED

# Cluster new-p14-452 - an explicit null in an optional enum was treated as the blank

- new-p14-452: FIXED

## Evidence

- `src/gui/CommandFormFields.cpp:480` `writeChoice()` (before the fix, line 486): the blank
  "(Default)" item is first in an optional choice box (`choiceEditor()`,
  `src/gui/CommandFormFields.cpp:184`), and the old loop matched it for
  `value.isUndefined() || value.isNull()` before ever reaching a real `null` enum item, so
  `setField(key, null)` answered true while `collect()` omitted the argument
  (`CommandForm::collect()`, `src/gui/CommandForm.cpp:290`, inserts only non-Undefined values;
  the blank item reads back Undefined through `readValue()`,
  `src/gui/CommandFormFields.cpp:550-552`). The schema side already allows the value:
  `checkEnum` (`src/core/ControlSchema.cpp:102-110`) accepts any value equal to an enum member,
  including `null`, and `typeMatches` (`src/core/ControlSchema.cpp:57`) accepts `"null"` types.
- The fix matches offered values first: any item whose stored JSON value equals the value wins,
  so an explicit `null` member is selected. Only when no offered value matches does the blank
  item apply - for Undefined always, and for Null only when the box offers no Null of its own,
  preserving today's meaning of a null write to a plain enum ("leave it to the command's
  default" for existing callers).
- A null enum member previously rendered as an empty line: `choiceLabel()`
  (`src/gui/CommandMetadata.cpp:490`) fell through to `valueText()`, which returns "" for null.
  It now reads "None", the same label in the choice box (`src/gui/CommandFormFields.cpp:189`)
  and in `addCommandChoices` menus (`src/gui/CommandRun.cpp:175`), whose other path into the
  same function was checked and is consistent.
- Round 1 of this cluster ended without committing, so the whole procedure was re-run this
  session in the r2 log folder; the fix and both regressions were re-applied fresh and every
  result below was seen this session.

## Commands and results

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-452.r2/logs`. Builds ran
from the worktree root; ctest ran from `build/tests`. Exit codes were captured unpiped with
`echo EXIT=$?` after redirecting output to the named log.

| Stage | Command | EXIT | Evidence |
|---|---|---:|---|
| RED build (test only, original product code) | `cmake --build build --target CommandFormTest -j4` | 0 | `build-1.log` |
| RED | `ctest -R '^CommandFormTest$' --output-on-failure` | 8 | `test-1.log`: `anExplicitNullChoiceIsNotTheBlank` FAIL ("an explicit null was omitted as the blank"); the sibling `aNullWriteToAnEnumWithoutNullStillMeansTheBlank` PASS. |
| GREEN build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-2.log` |
| GREEN | `ctest -R '^CommandFormTest$' --output-on-failure` | 0 | `test-2.log`: 1/1 passed. |
| Save product patch | `git diff -- src/gui/CommandFormFields.cpp src/gui/CommandMetadata.cpp > .../logs/fix.patch` | 0 | `fix.patch` (36 lines). |
| Remove product patch | `git apply -R .../logs/fix.patch` | 0 | Reversal proof. |
| Reversed build | `cmake --build build --target CommandFormTest -j4` | 0 | `build-3.log` |
| Reversal RED | `ctest -R '^CommandFormTest$' --output-on-failure` | 8 | `test-3.log`: `anExplicitNullChoiceIsNotTheBlank` FAIL; sibling PASS. |
| Restore product patch | `git apply .../logs/fix.patch` | 0 | Reversal proof. |
| Final build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-4.log` |
| Final GREEN | `ctest -R '^CommandFormTest$' --output-on-failure` | 0 | `test-4.log`: 1/1 passed. |
| Wider family (with fix) | `ctest -R 'Command|Control|Form|Metadata|Palette' --output-on-failure` | 8 | `test-5-family.log`: 235 tests - 91 passed, 23 failed, 109 Not Run (unbuilt targets); `CommandFormTest` passed, `ControlMasteringCommands` passed. |
| Baseline: the same 23 failures on the pristine product file | `git apply -R .../logs/fix.patch` (0), rebuild `zene CommandFormTest` (0, `build-5-baseline.log`), then `ctest -R '<the 23 names>' --output-on-failure` | 8 | `test-6-baseline.log`: the identical 23 tests failed on the pristine build - environmental, not caused by this change. Patch then restored (`git apply`, 0), rebuilt (`build-6.log`, 0), `CommandFormTest` GREEN again (`test-7-final.log`, EXIT 0). |
| GUI proof | `ZENE_FORM_SHOT=.../logs/shots ctest -R '^CommandFormTest$' --output-on-failure` | 0 | `test-8-shot.log`; `shots/command-form-null-choice.png` (sha256 `0bd2d839dc96cde8a81219a580e604a7bd890af57ef6dff01bc7942109e5a428`, 14593 bytes) - the driven form shows `Choice: None` after `setField("choice", null)`, where before the fix it showed `(Default)` and collect omitted the argument. The image was opened and checked this session. |
| Gates (before registration line) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log`: all eight rows PASS. |
| Gates (final) | same | 0 | `gate-2.log`: all eight rows PASS (`complexity`: no new item in your files; `file-length`: no new item in your files). |
| Completion check (first) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-452` | 1 | `submit-r1.log`: one FAIL - `file-length NEW: src/gui/CommandFormFields.cpp (504)`; the first loop version had pushed the file (exactly 500 code lines at the base) over the 500 code-line gate. |
| Fix the length | rewrote `writeChoice()` on `QComboBox::findData` (the idiom `writePick()` already uses in this file) - same behaviour, fewer lines, file back to 498 measured code lines; no gate limit or baseline changed | - | rebuilt `zene CommandFormTest` EXIT 0 (`build-13.log`); `ctest -R '^CommandFormTest$'` EXIT 0 (`test-17-finddata2.log`); gates EXIT 0 (`gate-6.log`), and the file-length log no longer lists the file among those over 500 (`build/feature-check/file-length.log`). |
| Reversal proof on the final form | `git diff c0482f9ec -- <product files> > fix-final2.patch` (0); `git apply -R fix-final2.patch` (0); rebuild (0, `build-14.log`); `./CommandFormTest anExplicitNullChoiceIsNotTheBlank aNullWriteToAnEnumWithoutNullStillMeansTheBlank` EXIT 1 (`test-18-reversal3.log`: FAIL "an explicit null was omitted as the blank", sibling PASS); `git apply fix-final2.patch` (0); rebuild (0, `build-15.log`); `ctest -R '^CommandFormTest$'` EXIT 0 (`test-19-final.log`). Wider family on the final form: the identical 23 baseline failures, none new (`test-20-family-final.log`, EXIT 8). |
| GUI proof (final binary) | `ZENE_FORM_SHOT=.../logs/shots ctest -R '^CommandFormTest$'` | 0 | `test-21-shot-final2.log`; same screenshot, sha256 `0bd2d839...`, opened and checked. |
| Completion check (final) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-452` | see Self-check | `submit-r2.log` (this folder). |

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** `anExplicitNullChoiceIsNotTheBlank`
  (`tests/src/gui/CommandFormTest.cpp`): EXIT 8 on the original code (`test-1.log`, r2) and with the
  product patch reversed (`test-3.log`); EXIT 0 fixed (`test-2.log`, `test-4.log`, `test-7-final.log`).
  The sibling `aNullWriteToAnEnumWithoutNullStillMeansTheBlank` passes both ways, pinning that a null
  write to an enum with no null member still means the blank, so no existing caller changes meaning.
- **The test is deterministic.** It drives the widgets directly (`CommandForm::setField`,
  `QComboBox`, `collect()`) with literal JSON values. No clock, sleep, thread or I/O. No skip was added.
- **The fix is at the cause and complete.** `writeChoice()` is the only writer of a choice box;
  `fitsEditor()` already defers to it for choices, and `readValue()` already returns the stored JSON
  value for a non-blank item, so selecting the real null item is the whole read path. The one sibling
  that formats the same value, `choiceLabel()`, now names null "None" instead of an empty line; its
  other caller (`addCommandChoices`) was checked and shows the same word. `valueText()` is deliberately
  untouched: it is the tooltip/readback text for script values, and an empty tooltip for null in an
  enum box is the pre-existing behaviour outside this finding. (Line numbers after the final
  `findData` rewrite: `writeChoice` `src/gui/CommandFormFields.cpp:480`, `choiceLabel`
  `src/gui/CommandMetadata.cpp:492`.)
- **No collateral damage.** No save format, command, registry or schema changed; no control command
  added. An enum that does not offer null behaves exactly as before (sibling regression). The wider
  `Command|Control|Form|Metadata|Palette` family gave 23 real failures with the fix, and the identical
  23 on the pristine baseline (`test-5-family.log` vs `test-6-baseline.log`); the remaining 109 "Not Run"
  are unbuilt targets in this tree. `CommandFormTest` and `ControlMasteringCommands` passed in the family run.
- **Realtime/undo/commands:** the change is GUI form code on the control thread; nothing allocates,
  locks or logs on the audio thread; no undo path is touched; no command is added.
- **GUI proof:** the `ZENE_FORM_SHOT` harness captured the driven form after
  `setField("choice", QJsonValue::Null)`; the screenshot shows `Choice: None`, the state the fix
  changes (before: `(Default)` with the argument omitted). The image was opened and verified.
- **Registration:** `src/gui/CommandFormFields.cpp` and `src/gui/CommandMetadata.cpp` are already in
  `tests/fork-sources.txt`; `tests/src/gui/CommandFormTest.cpp` gains one
  `tests/upstream-modifications.txt` line for this cluster (the file ends with a newline; verified).
  Gates pass with that line (`gate-2.log` EXIT 0).
- Verdict is FIXED, so no false-positive citation is needed.

## Other findings

- 23 `Control*` tests fail identically with and without this change on this tree (socket/session,
  transcripts, engine wiring, plugin scan, etc.; `test-6-baseline.log`). Pre-existing and
  environmental for this lane; not this cluster's to fix.
- No shipping command schema currently puts `null` inside an `enum` array (real schemas use
  `nullable(type)`, e.g. `src/core/ControlVocabulary.cpp:108-115`); the defect is latent in the
  schema-built form but real, and the regression pins the contract.

## Files committed

- `src/gui/CommandFormFields.cpp`
- `src/gui/CommandMetadata.cpp`
- `tests/src/gui/CommandFormTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p14-452.md`
