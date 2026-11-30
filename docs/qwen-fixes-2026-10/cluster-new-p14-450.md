FIXED

# cluster new-p14-450 — `setField` accepted fractional values for integer fields

## Verdict: REAL

An integer field in a command form is a `QLineEdit` whose value is read back with
`QString::toLongLong()`. Before this change the form's type check treated an integer exactly like a
number, so `setField("count", 1.5)` returned `true`, wrote `1.5` into the field, and `collect()`
then refused the very value the form had reported as accepted.

- [CommandFormFields.cpp:559](../../src/gui/CommandFormFields.cpp#L559) `isOfType()` — before this
  change it stood at line 556 and its line 558 was
  `if (type == QStringLiteral("integer") || type == QStringLiteral("number")) { return value.isDouble(); }`,
  so any JSON number was "of type integer".
- [CommandFormFields.cpp:570](../../src/gui/CommandFormFields.cpp#L570) `fitsEditor()` states the
  contract the old code broke: *"Whether `value` is what `editor` (spec `spec`) can be read back
  as"*.
- [CommandFormFields.cpp:309](../../src/gui/CommandFormFields.cpp#L309) `parseScalar()` reads an
  integer with `text.toLongLong(&ok)`; [CommandFormFields.cpp:431](../../src/gui/CommandFormFields.cpp#L431)
  `readTyped()` turns a failed parse into the field error, which is how `collect()` refused `1.5`
  after `setField()` had accepted it.
- [CommandFormFields.cpp:334](../../src/gui/CommandFormFields.cpp#L334) `itemMatchesType()`
  already carried the rule the scalar path lacked — an integer is a number with no fraction
  (`std::floor(v) == v`), used for list items since the JSON-list work.
- [CommandForm.h:93](../../include/CommandForm.h#L93) documents `setField()`: *"false when there
  is no such field or `value` does not fit it"*; "fits" is the type it is read back as.
- [CommandForm.cpp:247](../../src/gui/CommandForm.cpp#L247) `CommandForm::setField()` is the only
  caller of `writeValue()`; `writeValue()` ([CommandFormFields.cpp:581](../../src/gui/CommandFormFields.cpp#L581))
  is the only caller of `fitsEditor()`; `isOfType()` is called from nowhere else.

Reproduced before the fix (log `10-proof-red-test.log`, EXIT 8):

```
FAIL!  : CommandFormTest::anIntegerFieldRefusesAFractionalValue() '!form.setField(QStringLiteral("count"), 1.5)' returned FALSE. (an integer field took a fractional value)
   Loc: [../../tests/src/gui/CommandFormTest.cpp(298)]
```

## The fix

One line at the cause, in `isOfType()`: an integer is a number with no fraction, and it reuses the
rule the file already defines instead of duplicating it. A whole number stays an integer however
JSON spells it (`3` and `3.0`), so no legitimate caller loses a value.

```cpp
	if (type == QStringLiteral("integer")) { return itemMatchesType(value, type); }
	if (type == QStringLiteral("number")) { return value.isDouble(); }
```

The `number` branch still accepts any JSON number, and the boolean/array/object/string branches are
untouched. `src/gui/CommandFormFields.cpp` goes from 497 to 498 code lines (Gate 7's own counter),
inside the 500-line limit; no header changed, so no dependent target needed a rebuild beyond
`lmmsobjs`/`zene`.

## Test matrix

| Path | Case | Where | Result |
|---|---|---|---|
| Normal | whole integer `3` and `4.0` accepted; the same `QLineEdit` shows `3` then `4`; `collect()` sends `4` | `anIntegerFieldRefusesAFractionalValue()` (CommandFormTest.cpp:293) | PASS |
| Normal, sibling | a `number` field still takes `1.25` and `collect()` sends it | same test | PASS |
| Failure | `1.5` and `-3.25` refused; the field is left untouched (still empty) | same test | PASS |
| Exhaustion | none: a pure value predicate, no queue, pool or capacity, and no new limit — bounds remain `collect()`'s business (`fitsEditor()` comment, CommandFormFields.cpp:572) | code reading | n/a |
| Reconfiguration | the same form refuses a fraction and then takes a corrected value; each test builds its form from the schema | same test | PASS |
| Audio thread | `CommandFormFields.cpp` is GUI-only: no function in it is reached from `processImpl`/`playImpl`/`renderPeriod`/`AudioEngine`; the new branch runs inside `setField()` on the GUI thread and allocates nothing | code reading + `tests/src/gui/CommandFormTest.cpp` is a GUI test | n/a |
| Platforms | `QJsonValue`, `QLineEdit`, `std::floor` (already included via `<cmath>`) — no Qt-6-only API, nothing MSVC-hostile | the file already used this rule at line 334 | n/a |

## Commands and EXIT codes

Builds and CTest ran from the worktree root and `build/tests` respectively, with output redirected
to the named log and the status read from the unpiped command. All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-450.r1/logs`.

| Stage | Command | EXIT | Evidence |
|---|---|---:|---|
| Regression build (product code unchanged) | `cmake --build build --target CommandFormTest -j4` | 0 | `01-red-build.log` |
| Initial RED | `ctest -R '^CommandFormTest$' --output-on-failure` | 8 | `02-red-test.log`: 31 passed, 2 failed. Both failures were the new slots; the second one probed the integer-*list* sibling, which is not part of this fix (see Other findings) and was removed from the test. |
| Fixed build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `04-green-build.log`: `Built target zene`, `Linking CXX executable ../zene` |
| GREEN | `ctest -R '^CommandFormTest$' --output-on-failure` | 0 | `05-green-test.log`: 100% passed, 1/1 |
| GREEN, verbose | `ctest -R '^CommandFormTest$' -V` | 0 | `06-green-test-verbose.log`: `PASS : CommandFormTest::anIntegerFieldRefusesAFractionalValue()`, `Totals: 32 passed, 0 failed` |
| Family (name family `Form`) | `ctest -R 'Form' --output-on-failure` | 8 | `07-family-test.log`: 4/5 passed, `DataFileFormatTest` **Not Run** — its executable is not built in this tree (pre-existing), `CommandFormTest` passed |
| Wider family | `ctest -R 'Command' --output-on-failure` | 8 | `08-command-family-test.log`: 24% tests passed, 32 failed of 42 — all "Not Run" (unbuilt binaries) or the environmental set (no LADSPA/built-in effect, socket safety); `CommandFormTest` passed |
| Wider family, baseline without this fix | `ctest -R 'Command'` with the product patch reversed | 8 | `11-command-family-baseline.log`: the same 32 failures **plus** `CommandFormTest` (33); the difference between the two runs is exactly the regression slot |
| 4b save patch | `git diff -- src/gui/CommandFormFields.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b remove patch | `git apply -R .../logs/fix.patch` | 0 | `git status --short` then showed only the test file modified |
| 4b RED build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `09-proof-red-build.log` |
| 4b RED test | `ctest -R '^CommandFormTest$' --output-on-failure` | **8** | `10-proof-red-test.log`: 1/1 failed — `anIntegerFieldRefusesAFractionalValue` ("an integer field took a fractional value") |
| 4b restore patch | `git apply .../logs/fix.patch` | 0 | Both files modified again |
| 4b GREEN build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `12-proof-green-build.log` |
| 4b GREEN test | `ctest -R '^CommandFormTest$' -V` | **0** | `13-proof-green-test.log`: `PASS : CommandFormTest::anIntegerFieldRefusesAFractionalValue()`, `Totals: 32 passed, 0 failed` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `14-feature-check.log`: all eight rows PASS, `RESULT: PASS` |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui` | 0 | `15-gui-harness.log`: `PASS: shell control-surface driver (every check held)` |
| Screenshot hashes | `sha256sum gui/*.png` | 0 | `16-sha256.log` |

## GUI evidence

The changed entry point is the form's own field: `CommandForm::setField()` →
`formfield::writeValue()` → the `QLineEdit`. No registered command opens a `CommandForm` (the
snapshot's `window.command_palette` opens the palette, which drives no form field), so the widget
itself is driven by the QtTest that builds the real `CommandForm` and its real editors, and
`ZENE_FORM_SHOT` keeps a picture of the state it left (`saveFormShot()`,
CommandFormTest.cpp:166). The same command ran with the product patch reversed and the state was
never reached (the test failed first).

- `gui/command-form-integer-count.png` (560x480) — the form `formtest.echo` after `1.5` and `-3.25`
  were refused and `3`/`4.0` accepted: Name `x`, **Count `4`**, **Ratio `1.25`** (the number field
  still holds a fraction), the Count help "Range: 1 to 9". sha256
  `a8d8e9a7d33018b9349085dcc8da90306e6b01e26727bd5e67a919f3b7bd24c8`.
- `gui/shell-arrange.png`, `gui/shell-mix.png`, `gui/shell-edit.png` — the `window.screenshot` of the
  application window from the harness (sha256 in `16-sha256.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R fix.patch` EXIT 0, rebuild `09-proof-red-build.log` EXIT 0, `ctest -R '^CommandFormTest$'`
  EXIT **8** (`10-proof-red-test.log`: the new slot fails on `setField("count", 1.5)` returning true).
  Restored: `git apply fix.patch` EXIT 0, rebuild `12-proof-green-build.log` EXIT 0,
  `ctest -R '^CommandFormTest$' -V` EXIT **0** (`13-proof-green-test.log`: the slot PASSes, 32 passed,
  0 failed).
- **Deterministic.** No wall-clock value, sleep or thread: the test sets the values it checks
  (`1.5`, `-3.25`, `3`, `4.0`, `1.25`) and compares the editor's text and `collect()`'s reply. The
  only extra work is `QWidget::grab()`, a synchronous render of the widget, no event loop and no wait.
- **Fix at the cause and complete.** `isOfType()` is the single type check: its only caller is
  `fitsEditor()` ([CommandFormFields.cpp:574](../../src/gui/CommandFormFields.cpp#L574)), whose only
  caller is `writeValue()` (:581), whose only caller is `CommandForm::setField()`
  ([CommandForm.cpp:247](../../src/gui/CommandForm.cpp#L247)) — itself called from
  `applyDefaults()` ([CommandForm.cpp:229](../../src/gui/CommandForm.cpp#L229)) and the tests. Every
  sibling branch was checked: `number` still accepts a fraction (asserted in the test), `boolean`
  still refuses a fraction (by design, AGENTS.md "Verified facts"), and `array`/`object`/`string` are
  unchanged. The wider integer path is recorded under Other findings.
- **No collateral damage.** No save format, project data, limit or undo path is touched; the change
  refits an already-existing rule, so no legitimate caller is rejected — `3` and `3.0` still go in,
  and an out-of-range whole number is still written so `collect()` can name the range
  (`fitsEditor()`'s documented split). No command registration or ControlCommandsSnapshot id changed.
  The `Command` family fails the identical 32 tests with and without the fix
  (`08-command-family-test.log` vs `11-command-family-baseline.log`); the only difference is the
  regression slot, which fails without the fix.
- **Undo/realtime.** Nothing added on the audio thread (GUI-only file, no render-path caller), no
  signal, lock or allocation added, and no command or journal entry: filling a form field is not a
  project change, so undo is untouched.
- **Not ALREADY-FIXED / FALSE-POSITIVE**, so no code-reference verdict applies; the evidence above is
  the reproduction.

## Other findings

- **The integer *list* item has the same latent shape and is not fixed here.**
  `writeValue()` on a plain integer list (e.g. `note.step_input`'s `keys`) accepts `[1.5]`, writes
  `1.5`, and `collect()` then refuses it — the same write/read contradiction, one type wider
  ([CommandFormFields.cpp:578](../../src/gui/CommandFormFields.cpp#L578) checks only `array`).
  Two things kept it out of this fix: no production caller reaches it (the only integer-list argument
  in the command surface is `note.step_input.keys`, which has no schema default in
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`, and whose only GUI caller —
  `NoteEditor::stepEnter`, [NoteStepInput.cpp:249](../../src/gui/noteeditor/NoteStepInput.cpp#L249) —
  dispatches the registry directly instead of filling a form; the only caller of `writeValue()` is
  `setField()`, fed by `m_call.defaults`), and the check costs 4-5
  product lines while `CommandFormFields.cpp` sits at 498 of Gate 7's 500 code lines — a gate I may
  not weaken. It is worth its own finding, with room made in that file first.
- **A whole number beyond `long long` still cannot be read back.** `1e300` passes the whole-number
  rule, is written as `1e+300`, and `toLongLong()` refuses it — the same contract, a different cause
  (number formatting, not the type check). Out of this finding's scope and not reachable from any
  registered schema today.
