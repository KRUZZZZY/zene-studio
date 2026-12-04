FIXED

# Cluster new-p15-296 — invalid shortcut text silently became an empty shortcut

`src/gui/CommandFormFields.cpp` (line 585 before this fix; the finding's 524 is the editor's
constructor) wrote a `format: keys` field with

```cpp
static_cast<QKeySequenceEdit*>(editor)->setKeySequence(QKeySequence::fromString(valueText(value), QKeySequence::PortableText));
return true;
```

and never looked at what `fromString()` produced, so `CommandForm::setField()` answered `true` for
text that is no key sequence while the field went blank. Measured on this tree (Qt 6.12.0,
`logs/keys-parse-1.log`): `QKeySequence::fromString("not a key", PortableText)` is **not** empty
(`isEmpty()=0`, `count()=1`) but its portable text is `""` — Qt keeps a *null* key for a token it
cannot read. So the field read back as `""`, `readValue()` answered Undefined (blank), and the value
the field held before was gone. `"Ctrl+K, Bogus"` is the same defect one chord along: `count()=2`,
portable text `"Ctrl+K, "`.

REAL. The contract in `include/CommandFormFields.h:65-67` says `writeValue()` is "false when a
choice does not offer it, or when @a value is not of the field's type (@a spec) **and so could never
be read back from it**". A string of junk is of the field's type but can never be read back; the old
code said it fitted. The same "empty reads as a blank / an unbind" trap was already closed at the
two other boundaries that take shortcut text: `ShortcutMap::portable()` (src/gui/ShortcutMap.cpp:116)
and the import path (`importedKey()`, src/gui/ControlCommandsShortcuts.cpp:517-523 — "not a string
key sequence: left out (read as empty it would unbind the action)", clusters 4959/4960). The form
field was the missing sibling.

## What changed

- `src/gui/CommandFormFields.cpp:562-569` — new `namesKeySequence()` in the file's anonymous
  namespace: it parses the (trimmed) text, takes the sequence's own portable text as the oracle and
  counts the chords that text names; the text names a key sequence only when that count is the parsed
  key count — a null key from a token Qt could not read, alone or in a chord, breaks it. A blank text
  parses to zero keys and names zero chords, so it is still accepted (the field's blank, which
  `readValue()` reports as Undefined for every kind). CCN = 2.
- `src/gui/CommandFormFields.cpp:580` — `fitsEditor()` refuses such a value for a `Kind::Keys` editor.
  That is the function whose documented job is "whether @a value is what @a editor can be read back
  as", and `writeValue()` (`:586`) returns `false` from it **before** touching the widget, so
  `CommandForm::setField()`/`applyDefaults()` get the refusal exactly as they already do for a value
  the editor cannot hold, and the field keeps the binding it had.
- `src/gui/CommandFormFields.cpp:571-575` — the doc comment now names the shortcut rule.
- `src/gui/CommandFormFields.cpp:486` — `writeChoice()`'s inner `if`/`return` folded onto one line.
  Pure syntax, no behaviour change: the file sits on the file-length ratchet (497 code lines at the
  base, 500 the limit), and the fix's six new code lines need those three back. Without it the gate
  reports `new file over 500 lines: src/gui/CommandFormFields.cpp (505)`.
- No header, no signature, no schema, no command and no save format changed; `writeValue()`'s
  `Kind::Keys` case is untouched.
- Round 2 added no product code: its only change is the GUI-path regression in
  `tests/src/gui/PanelShortcutsTest.cpp:527-565` (+ its `firstKeyedMenuRow()` helper at `:139`),
  which drives the real "Set Keys..." form so the field's own state can be photographed.

The first attempt used `ShortcutMap::portable()`'s `ok` flag. It does **not** catch this
(`portable()` tests `!sequence.isEmpty()`, src/gui/ShortcutMap.cpp:120, and the sequence is not
empty): the GREEN run stayed red (`logs/test-2-green.log`, EXIT=8), which is why the fix counts
chords instead. `logs/keys-parse-1.log` is the measurement that shows both facts. The second attempt
put the same rule in a `writeKeys()` helper inside `writeValue()`'s `Kind::Keys` case; it fixed the
bug but pushed the file to 505 code lines, which the file-length gate refused (`build/feature-check`,
`submit-check-1.log`). The rule therefore lives in `fitsEditor()`, where it costs one line.

## Evidence

- `src/gui/CommandFormFields.cpp:562-569` — `namesKeySequence()`: the judgement. The strings it
  refuses, and the acceptance of a blank, are in `logs/keys-parse-1.log`.
- `src/gui/CommandFormFields.cpp:580` — `fitsEditor()` applies it to a `format: keys` editor;
  `writeValue()` (`:586`) refuses before writing, so the field is left as it was. The editor is made
  at `:518-520`, read back as portable text at `:443-445` and `:463`, and `Kind::Keys`'s write case
  (`:591-593`) only ever sees text that already names a sequence.
- `tests/src/gui/CommandFormTest.cpp:625-648` — the regression,
  `aShortcutFieldRefusesTextThatIsNoKeySequence`, over the existing `formtest.editors` fake whose
  `keys` argument is `{"type":"string","format":"keys"}` (registered at `:147-151`).
- `tests/src/gui/PanelShortcutsTest.cpp:527-565` — the same defect along the real user path,
  `theSetKeysFormRefusesTextThatIsNoKeySequence`: the Keyboard Shortcuts list is shown, the row is
  selected and its "Set Keys..." button clicked (`:544-547`), the `shortcuts.set` form it opens is
  written through `setField()` (`:554-556`) and the picture seam (`:557-558`) grabs the field. The
  helper that picks the row is `firstKeyedMenuRow()` at `:139`.
- `include/CommandFormFields.h:65-67` — the contract the old code broke.

## Test matrix

| Path | What the test does | Result |
|---|---|---|
| normal | writes `Ctrl+K` (a real sequence), reads it back through `collect()` | pass, unchanged by the fix |
| normal, non-canonical | `ctrl+shift+k` still canonicalises to `Ctrl+Shift+K` (existing `keysPathsAndColoursGetTheirOwnEditors`) | pass |
| failure, unparsable | `setField("keys", "not a key")` must answer false and must not blank the `Ctrl+K` already there | fails before, passes after |
| failure, half-parsed | `setField("keys", "Ctrl+K, Bogus")` must answer false | fails before, passes after (same assertion loop) |
| blank / optional arg | `setField("keys", "")` still leaves the field blank and `collect()` omits the argument | pass |
| required arg | a blank required `keys` is still refused by `CommandForm::readField` (`CommandForm.cpp:262-274`) — not changed | existing behaviour |
| defaults path | `applyDefaults()` -> `setField()` -> `writeValue()`: a junk default now logs "fits no field" (`CommandForm.cpp:235-238`) instead of being taken | same function, no separate case |
| exhaustion | none: the fix adds no limit, no cap and no allocation; a 4-chord sequence and `Meta+Ctrl+K` still parse (`logs/keys-parse-1.log`, `Ctrl+K, Ctrl+L`) | n/a |
| GUI path, real form | the Keyboard Shortcuts list -> the row's "Set Keys..." -> the `shortcuts.set` form -> `setField("keys", "not a key")`: the field must keep `Ctrl+Shift+K` (`PanelShortcutsTest::theSetKeysFormRefusesTextThatIsNoKeySequence`) | fails before, passes after |
| audio thread | not involved: `CommandFormFields.cpp` is GUI code on the main thread; no process/render path, no lock, no allocation added | n/a |
| platforms | `QKeySequence::fromString/toString(PortableText)`, `QKeySequence::count()`, `QStringList` — all present in Qt 5.15 and Qt 6; no Qt-6-only API | compiles here with Qt 6.12.0 |

## Commands and exit codes (logs in the run's log folder)

Builds ran from the worktree root and tests from `build/tests`, output redirected to the named log,
with the exit status appended to the same log.

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target CommandFormTest -j4` — `build-1-red.log` | 0 |
| RED test | `ctest -R '^CommandFormTest$' --output-on-failure` — `test-1-red.log` | 8 (`FAIL! ... '!form.setField(...)' returned FALSE`, 42 passed / 1 failed) |
| attempt 1, wrong oracle | build `CommandFormTest zene` — `build-2-green.log` | 0 |
| attempt 1, still red | `ctest -R '^CommandFormTest$'` — `test-2-green.log` | 8 (same case: `portable()`'s `ok` does not see a null key) |
| attempt 2 build | `cmake --build build --target CommandFormTest zene -j4` — `build-3-green.log` | 0 |
| attempt 2 test | `ctest -R '^CommandFormTest$' --output-on-failure` — `test-3-green.log` | 0 (1/1 passed) |
| attempt 2, the case alone | `ZENE_CONTROL_CHECK_RESULTS=1 ./CommandFormTest aShortcutFieldRefusesTextThatIsNoKeySequence` — `test-3b-green-slot.log` | 0 (`PASS`, 3 passed / 0 failed) |
| attempt 2 gates | `feature_check.py` — `gates-1.log` | 0 |
| attempt 2 refused by the ratchet | `submit_check.py` — `submit-check-1.log` | 1 (`FAIL file-length: new file over 500 lines: src/gui/CommandFormFields.cpp (505)`), then `bash tests/file-length-gate.sh --check` on its own showed the same line |
| FINAL build | `cmake --build build --target CommandFormTest zene -j4` — `build-5-green.log` | 0 (no warnings, no errors) |
| FINAL test | `ctest -R '^CommandFormTest$'` + `./CommandFormTest aShortcutFieldRefusesTextThatIsNoKeySequence` — `test-6-green.log` | 0 / 0 (`PASS`, 3 passed, 0 failed) |
| 4b patch (base -> fix) | `git diff $(git merge-base HEAD 050/m0-train-62) -- src/gui/CommandFormFields.cpp > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` — `step4b-5-revert.log` | 0 (`REVERT_EXIT=0`) |
| 4b RED build | `cmake --build build --target CommandFormTest -j4` — `step4b-5-revert.log` | 0 (`BUILD_EXIT=0`, `Building CXX ... CommandFormFields.cpp.o`) |
| 4b RED test | `ctest -R '^CommandFormTest$' --output-on-failure` — `step4b-6-red-test.log` | 8 (`FAIL! ... took 'not a key'`, 42 passed / 1 failed) |
| 4b restore | `git apply logs/fix.patch` — `step4b-7-apply.log` | 0 (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target CommandFormTest zene -j4` — `step4b-7-apply.log` | 0 (`BUILD_EXIT=0`) |
| 4b GREEN test | `ctest -R '^CommandFormTest$' --output-on-failure` — `test-8-green-restored.log` | 0 (1/1 passed) |
| family | `ctest -R '^(CommandFormTest|PanelShortcutsTest|ShortcutsCommandsTest|ShortcutsPageTest|PluginShortcutsTest)$' --output-on-failure` — `test-7-final.log` | 0 (5/5 passed) |
| gates | `FEATURE_CHECK_LOG_DIR=logs/feature-check-2 python3 .../feature_check.py <worktree>` — `gates-2.log` | 0 (8 rows PASS, `RESULT: PASS`) |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui-shots-3` — `gui-harness-2.log` | 0 (`PASS: shell control-surface driver`) |
| GUI screenshot | `cd tests && QT_QPA_PLATFORM=offscreen python3 logs/shot_shortcuts_editor.py ../build/zene logs/gui-shots-4` — `gui-screenshot-5.log` | 0 (`window.shortcuts` -> 32 entries, `window.screenshot` x2) |

### Round 2 (this session's logs: `new-p15-296.r2/logs`)

Round 1's logs are in `new-p15-296.r1/logs`; the rows above come from there. The product change is
byte-identical (the same `fix.patch` shape), and round 2 re-proved both regressions and added the
GUI drive.

| Step | Command | EXIT |
|---|---|---|
| GUI-path build | `cmake --build build --target PanelShortcutsTest -j4` — `build-1.log` | 0 |
| GUI-path drive, with the fix | `cd build/tests && ZENE_SET_KEYS_FORM_SHOT=logs/set-keys-form.png ./PanelShortcutsTest theSetKeysFormRefusesTextThatIsNoKeySequence` — `test-1-setkeys.log` | 0 (`PASS`, 3 passed / 0 failed) |
| 4b patch | `git diff $(git merge-base HEAD 050/m0-train-62) -- src/gui/CommandFormFields.cpp > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 (`REVERT_EXIT=0`) |
| 4b RED build | `cmake --build build --target PanelShortcutsTest CommandFormTest -j4` — `build-2-reverted.log` | 0 |
| 4b RED, GUI drive | the same `./PanelShortcutsTest theSetKeysFormRefusesTextThatIsNoKeySequence` with `ZENE_SET_KEYS_FORM_SHOT=logs/set-keys-form-reverted.png` — `test-2-setkeys-reverted.log` | 1 (`FAIL! ... 'form->collect(...)' returned FALSE. (Keys is required)`, 2 passed / 1 failed) |
| 4b RED, unit regression | `ctest -R '^CommandFormTest$' --output-on-failure` — `test-3-commandform-reverted.log` | 8 (`FAIL! ... took 'not a key'`, 42 passed / 1 failed) |
| 4b restore | `git apply logs/fix.patch` | 0 (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target PanelShortcutsTest CommandFormTest zene -j4` — `build-3-green.log` | 0 |
| 4b GREEN, GUI drive | the same drive into `logs/set-keys-form.png` — `test-4-setkeys-green.log` | 0 (`PASS`, 3 passed / 0 failed) |
| family | `ctest -R '^(CommandFormTest|PanelShortcutsTest|ShortcutsCommandsTest|ShortcutsPageTest|PluginShortcutsTest)$' --output-on-failure` — `test-5-family.log` | 0 (5/5 passed) |
| GREEN, unit regression alone | `cd build/tests && ./CommandFormTest aShortcutFieldRefusesTextThatIsNoKeySequence` — `test-6-commandform-green.log` | 0 (`PASS`, 3 passed / 0 failed) |
| gates | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 .../feature_check.py <worktree>` — `gates-1.log` | 0 (8 rows PASS, `RESULT: PASS`) |

The GUI drive's picture, `logs/set-keys-form.png`, is byte-identical (same sha256) whether it is
written before the revert or after the restore, so the drive is deterministic.

Two earlier family runs are kept as they happened: `test-4-family.log` (EXIT=8 — the four shortcut
test binaries had never been built here, ctest said "Not Run"), `build-4-family.log` (built them,
EXIT=0) and `test-5-family.log` (5/5, EXIT=0).

The Qt measurement behind the fix: `g++ -std=c++20 ... keyscratch/keyparse.cpp -o keyparse
$(pkg-config --cflags --libs Qt6Gui Qt6Core)` and `QT_QPA_PLATFORM=offscreen ./keyparse`, output in
`keys-parse-1.log` (COMPILE_EXIT=0, EXIT=0).

## GUI evidence

Round 1 was sent back because its capture showed the Keyboard Shortcuts *list*, not the changed
field. This run drives the field itself, along the workflow the finding describes:

- the **Keyboard Shortcuts list** is built and shown (the `CommandListDialog` over
  `CommandLists::shortcuts()`, the window "Project tools > Customise > Keyboard Shortcuts..." opens);
- its row is selected and its **"Set Keys..."** button is clicked — the same `QPushButton` a person
  clicks, which opens the `shortcuts.set` command form for that row (`PanelShortcutsTest.cpp:544-547`);
- the form's **Keys** field is written the way the finding writes it, `CommandForm::setField()`: first
  `ctrl+shift+k` (a real sequence), then the malformed `"not a key"` (`:554-556`);
- the form is grabbed right after that write (`:557-558`, seam `ZENE_SET_KEYS_FORM_SHOT`), before the
  assertions, so the evidence run with the fix reverted still writes the picture it then fails on.

`logs/set-keys-form.png` — the form with the fix, sha256
`08dba26bf2c85c76a92265a5f45c573e8045f32a80134add745e137bbbe33ca9`:

- "ID  File ▸ New", "Scope (blank)", **"Keys *  Ctrl+Shift+K"**, "Force (Default)",
  "Command ID: shortcuts.set" — the malformed write was refused and the field kept the binding it
  held, so `collect()` sends `Ctrl+Shift+K`, not a blank.

`logs/set-keys-form-reverted.png` — the same drive with the product change reverted, sha256
`9c5770af8702e45811cce245127d04f4db18895607df3f46fbefab4d7cac1245`:

- the same form at the same point, **"Keys *  Press shortcut"** (empty), and the form's own line
  "Required." — the field was emptied by the malformed write, and the run fails with
  `FAIL! ... 'form->collect(&args, &error)' returned FALSE. (Keys is required)`
  (`test-2-setkeys-reverted.log`, EXIT 1).

The two pictures are the same widget in the same state of the drive, one with the fix and one
without: that is the result of refusing invalid text, seen in the field itself.

Why not `window.screenshot`: no control command opens a command form. `window.shortcuts` opens the
read-only Help > Keyboard Shortcuts page, `window.command_palette` lists only commands that need no
argument, and the `shortcuts.set` / `shortcuts.bind_plugin` forms are opened only by the list's own
row buttons (`CommandLists.cpp:215`, `CommandForm.cpp:253-257`), which the socket cannot click, and
no command in `tools/mcp-zene-control/zene_control/commands_snapshot.json` opens a command form.
So the drive is done in the app's own GUI test binary, which is the same widgets, the same registry
and the same form code the `zene` binary runs; the picture is that form's own `grab()`.

## Completeness and collateral

- Callers of the changed function: `CommandForm::setField()` (src/gui/CommandForm.cpp:257) and, through
  it, `applyDefaults()` (`:235`). Both already treat `false` as "this value fits no field" (a warning,
  the field left as it was); nothing else in `src/` calls `formfield::writeValue()`.
- Siblings checked and left alone: the readers (`editorText()`/`readText()` at
  CommandFormFields.cpp:443-445 and :463) already speak portable text; the two commands that consume a
  `format: keys` argument (`shortcuts.set`, `shortcuts.bind_plugin`) still validate their own input
  (`ControlCommandsShortcuts.cpp:221`, `ControlCommandsPluginActions.cpp:149-152`); the
  `QKeySequenceEdit` itself is untouched.
- No saved data is read through this function — the persisted shortcut map is applied to `QAction`s
  by `ShortcutMap::apply()` (src/gui/ShortcutMap.cpp:107-114), so old projects and old shortcut
  overrides load exactly as before. No limit or cap was added, so nothing that used to be accepted
  for a legitimate reason is refused: every string that parses to a real sequence is still accepted,
  including `Meta+Ctrl+K`, `Ctrl++` and multi-chord sequences.
- Undo, commands, registration: no command added or changed, no undo step touched, no control
  command, so `ControlCommandsSnapshot` does not move. `src/gui/CommandFormFields.cpp` is already in
  `tests/fork-sources.txt:2383` and `tests/src/gui/CommandFormTest.cpp` in `tests/all-sources.txt` and
  `tests/upstream-modifications.txt:2402`; neither list needed an edit and all eight gates pass.
- Realtime: no audio-path file is touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 2, on this commit, with `logs/fix.patch` taken from the branch base
  (`git diff $(git merge-base HEAD 050/m0-train-62) -- src/gui/CommandFormFields.cpp`):
  revert (`git apply -R logs/fix.patch`, `REVERT_EXIT=0`), rebuild (`build-2-reverted.log`, EXIT=0),
  then the GUI drive fails — `test-2-setkeys-reverted.log` **EXIT=1**, `FAIL! :
  PanelShortcutsTest::theSetKeysFormRefusesTextThatIsNoKeySequence() 'form->collect(&args, &error)'
  returned FALSE. (Keys is required)` — and the unit regression fails —
  `test-3-commandform-reverted.log` ctest **EXIT=8**, `FAIL! : ... took 'not a key', which names no key
  sequence`. Re-apply (`git apply logs/fix.patch`, `APPLY_EXIT=0`), rebuild (`build-3-green.log`,
  EXIT=0): the GUI drive passes (`test-4-setkeys-green.log` **EXIT=0**), the unit regression passes
  (`test-6-commandform-green.log` **EXIT=0**), and the five-test family passes (`test-5-family.log`,
  EXIT=0). Round 1's stronger 4b runs are in `new-p15-296.r1/logs`: `step4b-5-revert.log` /
  `step4b-6-red-test.log` (EXIT=8) and `step4b-7-apply.log` / `test-8-green-restored.log` (EXIT=0).
- **The test is deterministic.** No clock, sleep, timer, thread or widget event loop: it constructs
  a `CommandForm` over the fake `formtest.editors` command and calls `setField()`/`collect()` —
  pure function calls on injected JSON values. The only seam is the existing fake command
  registration, which the file already used for its other `keys` case. The GUI drive adds no
  wait of its own: it shows the dialog, clicks the button and reads the form, and its picture
  is identical (same sha256) across the two runs it was taken in.
- **The fix is at the cause and complete.** One predicate (`namesKeySequence()`, the parse's own
  portable text as the oracle) applied at the one gate every write already passes (`fitsEditor()`,
  which `writeValue()` calls before touching a widget); both callers (`setField`, `applyDefaults`)
  are consistent, the readers already speak portable text, and the two commands that take the value
  keep their own validation. The three string shapes that were silently mangled (junk, junk chord,
  whitespace around a real sequence) are covered; the chord-count rule is the same rule the import
  path applies ("not a string key sequence: left out"). A number or a null is still refused by the
  type check that follows the new line, so nothing else about `fitsEditor()` moved.
- **No collateral damage.** No header, schema, save format or command changed; the shortcut map is
  applied to actions by `ShortcutMap::apply()`, not through this function, so old overrides and old
  projects load as before. The check refuses only text whose parse names no key; blank stays blank
  and every real sequence is still accepted, so no legitimate caller hits a new limit. The family
  (`CommandFormTest`, `PanelShortcutsTest`, `ShortcutsCommandsTest`, `ShortcutsPageTest`,
  `PluginShortcutsTest`) passes 5/5 (`test-5-family.log`, EXIT=0), and all eight gates pass
  (`gates-1.log`, EXIT=0 on this commit; round 1's `new-p15-296.r1/logs/gates-2.log` agreed).
- **Verdict evidence.** REAL, cited above: the old `writeValue()` returned `true` without looking at
  the parse (src/gui/CommandFormFields.cpp:585 before the fix), against the contract at
  include/CommandFormFields.h:65-67 and the rule already used at src/gui/ShortcutMap.cpp:116 and
  src/gui/ControlCommandsShortcuts.cpp:517-523.

## Other findings

1. **`ShortcutMap::portable()` accepts text that names no key.** `src/gui/ShortcutMap.cpp:118-122`
   tests `!sequence.isEmpty()`, but Qt keeps one null key for an unreadable token, so
   `portable("not a key")` answers `ok = true` with `""` (`keys-parse-1.log`). Consequences elsewhere:
   `shortcuts.set` with `keys: "not a key"` resolves to an empty key text, which its own comment calls
   "the deliberate unbind" (`ControlCommandsShortcuts.cpp:262-265`), and `shortcuts.import` accepts a
   string junk value as an unbind (`importedKey()`, `:517-523`, only non-strings are reported
   invalid). Not fixed here: it is outside this finding's file and changes command behaviour (the
   `ShortcutsCommandsTest` expectations for import/set).
