FIXED

# Cluster gui-1203-session-launch-an-audio-cell-in-session--3121c182d6f2

gui-1203-session-launch-an-audio-cell-in-session--3121c182d6f2: FIXED

Finding: "Edit Cell rejects valid audio-cell settings because its pattern default is -1"
(`src/gui/SessionGridMenus.cpp:186`, sweep 050/m0-train-62, use "Launch an audio cell in Session view with
gain, loop and warp applied"). Luna's repro: a launched audio cell, `Edit Cell...`, `-6` dB in the gain
field, Run -> the cell launched but the gain was not saved, refused with
`Pattern: -1 is outside the range 0 to 2147483647`.

## 1. Verdict: REAL, and the cause is where the finding says

The `Edit Cell...` entry seeds its form from the cell's `session.get_state` entry. That entry ALWAYS
carries `pattern`, and for an audio (or empty) cell it is -1, "no pattern":

- `src/core/ControlCommandsSessionShared.h:307` - `clipSlotState` inserts `pattern` unconditionally
  (`state.insert(QStringLiteral("pattern"), slot.patternId());`).
- `src/core/SessionClip.cpp:131-136` - `ClipSlot::setAudioReference` sets `m_patternId = -1`.
- `src/core/ControlCommandsSession.cpp:491` - `session.set_slot`'s args schema declares
  `{"pattern", integerProperty(0, 0x7fffffff)}`.
- `src/gui/SessionGridMenus.cpp:186-189` (before the fix) - `populateCell`'s `Edit Cell...` lambda copied
  every one of `type, name, mode, quantisation, pattern, source, legato` into `CommandCall::defaults`.

The form is schema-built, so the seeded `-1` becomes the `Pattern` field's text and
`CommandForm::collect()` refuses the WHOLE form before dispatch (`src/gui/CommandForm.cpp:279-291`), which
is why an unrelated gain edit never reached `session.set_slot`. Reproduced in this session as RED (see
§4): the test's failure message is the finding's message verbatim.

The form-level behaviour is intended, not the defect: bounds stay `collect()`'s business so an out-of-range
value a person typed stays correctable, and `docs/bunny-fixes-2026-10-05/gui/batch-03.md` records that
contract. A caller must therefore not seed a value the command would refuse.

## 2. The fix (smallest change at the cause)

`src/gui/SessionGridMenus.cpp:168-185` - new `cellEditDefaults(const QJsonObject& slot)` in the file's
anonymous namespace: same key list, same order, but a `pattern` below 0 is left out. `populateCell`
(`:205`) now does `edit.defaults = cellEditDefaults(slot);`.

Dropping the key is the form's own documented meaning of "not sent": "A field left empty is not sent, so an
optional argument keeps the command's own default" (`include/CommandForm.h:84`). `session.set_slot`
then leaves the cell's content alone (`applySlotReference`, `src/core/ControlCommandsSession.cpp:123-155`:
no `type`, `pattern` or `source` key -> no reference written; with `type: "audio"` + `source` it keeps the
audio clip). Clamping -1 to 0 would have re-pointed the cell at pattern 0, a content change the person did
not ask for - rejected for that reason.

## 3. Test matrix

| path | how it is covered |
| --- | --- |
| normal path (audio cell, gain edit, Run) | `editCellSavesAnAudioCellsGainWithoutItsMissingPattern`: real `session.get_state` slot for the fixture's audio cell (0,0), `Edit Cell...` action triggered, `gain_db = -6` written, `collect()` accepted, the form's own **Run** button clicked; slot reads -6 |
| failure path (the bug) | same test, first assertion `form->collect(...)`: without the fix it answers `Pattern: -1 is outside the range 0 to 2147483647` (RED, §4) |
| sibling: a MIDI cell keeps its pattern | same test, second half: slot state with `type: "midi"`, `pattern: 0` -> the form collects `pattern == 0` (the fix only drops negative ids) |
| empty cell | same seeding code; an empty cell's `pattern` is -1 too, so its `Edit Cell...` form no longer refuses either (not launched in the test - the audio cell covers the same branch) |
| reconfiguration / exhaustion | not applicable: the change is a set of JSON form defaults, no state, no queue, no budget. Nothing is exhausted and nothing is reconfigured. |
| undo | one Run = one journal step; a single `control.undo` puts the gain back to 0 and leaves the cell an audio clip (asserted) |
| audio thread | none touched: `cellEditDefaults` runs while a context menu is built on the GUI thread. No render, process, play or playback code changed. |
| platforms | Qt 5.15/Qt 6 and MSVC: only `QJsonObject`/`QJsonValue`/`QLatin1String`, a range-for over a `const char*` array and `QStringLiteral`; the test uses `QPointer`, `QPushButton`, `QTest::mouseClick`, `QTRY_COMPARE_WITH_TIMEOUT`, `QCoreApplication::sendPostedEvents` - all in Qt 5.15. No POSIX path literal, no Qt-6-only API. |

## 4. RED -> GREEN, and the proof the test catches the bug

`$L` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-launch-an-audio-cell-in-session--3121c182d6f2.r1/logs`

| step | command | EXIT |
| --- | --- | --- |
| RED build (test added, product untouched) | `cmake --build build --target SessionGridViewTest -j4 > $L/build-red-1.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^SessionGridViewTest$' --output-on-failure > $L/test-red-1.log 2>&1` | **8** |
| fix applied, build | `cmake --build build --target zene SessionGridViewTest -j4 > $L/build-green-1.log 2>&1` | 0 |
| GREEN build (final code) | `cmake --build build --target zene SessionGridViewTest CommandFormTest PerformViewTest -j4 > $L/build-green-4.log 2>&1` | 0 |
| family run | `cd build/tests && ctest -R '^(SessionGridViewTest\|CommandFormTest\|PerformViewTest)$' --output-on-failure > $L/test-family-2.log 2>&1` | 0 (3/3) |

RED message, from `$L/test-red-1.log`:

```
FAIL!  : SessionGridViewTest::editCellSavesAnAudioCellsGainWithoutItsMissingPattern() 'form->collect(&args, &error)' returned FALSE. (Pattern: -1 is outside the range 0 to 2147483647)
   Loc: [../../tests/src/gui/SessionGridViewTest.cpp(761)]
Totals: 19 passed, 1 failed, 0 skipped, 0 blacklisted, 3329ms
```

4b, with the patch saved from the FINAL product code (`sha256 d8ad9a008191bf732f61fc5c12d409ac94637db651071c38cdf7bf3e396cd979`):

| step | command | EXIT |
| --- | --- | --- |
| save the product patch | `git diff -- src/gui/SessionGridMenus.cpp > $L/fix.patch` | 0 |
| revert it | `git apply -R $L/fix.patch` | 0 |
| rebuild reverted | `cmake --build build --target zene SessionGridViewTest -j4 > $L/build-4b-reverted-2.log 2>&1` | 0 |
| RED | `cd build/tests && ctest -R '^SessionGridViewTest$' --output-on-failure > $L/test-4b-red-2.log 2>&1` | **8** (same refusal, 1 failed of 20) |
| re-apply | `git apply $L/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene SessionGridViewTest -j4 > $L/build-4b-reapplied-2.log 2>&1` | 0 |
| GREEN | `cd build/tests && ZENE_EDIT_CELL_FORM_SHOT=$L/gui/edit-cell-form.png ZENE_EDIT_CELL_SAVED_SHOT=$L/gui/edit-cell-saved-gain.png ctest -R '^SessionGridViewTest$' --output-on-failure > $L/test-4b-green-2.log 2>&1` | 0 (20/20) |

(One test iteration is in the logs and worth naming: the first GREEN attempt asserted
`control.undo_depth` + 1 and failed `Actual 100 / Expected 101` because this long-lived suite has already
reached the history's count cap, so a new step evicts the oldest. The assertion was replaced by the
honest one-step check - a single `control.undo` restores the gain - not by weakening anything.)

## 5. The GUI path, driven and pictured

The change is a menu entry's form defaults, so the pictures are of the form that entry opens, rendered by
`QWidget::grab()` inside the test behind an environment variable - the seam
`theGridSizeDialogNamesItselfWithoutTheRawCommandId` already uses (`ZENE_GRID_SIZE_DIALOG_SHOT`).

| file | sha256 | what it shows | driver |
| --- | --- | --- | --- |
| `$L/gui/edit-cell-form.png` (600x640) | `50c432efb9979e211da6c0a6976e8deeb14fed6201dcd89e63ab8c024465f7fe` | `Edit Cell...` for the audio cell (Track 1, scene 1): Name `kick`, Gain (dB) `-6` typed, no refusal line - the state the finding's repro reaches before Run | `ZENE_EDIT_CELL_FORM_SHOT=... ctest -R '^SessionGridViewTest$'` (EXIT 0) |
| `$L/gui/edit-cell-saved-gain.png` (600x640) | `be4e7ed03d52dc2b88aed50010ea6258a970c1a3bb18185abd51b713ee3e2483` | the same cell's `Playback and Warp > Gain, Pitch, Loop and Warp...` form AFTER that Run: Gain (dB) reads `-6`, i.e. the level the fix saved into the slot (that entry seeds the cell's current playback values) | same command, `ZENE_EDIT_CELL_SAVED_SHOT=...` |

Both images were opened and read this session; the second one shows `-6` in the Gain (dB) row, the first
shows the same field holding -6 with no red error line. With the fix reverted the run stops before either
Run (RED, §4), and the finding's refusal is the failure message.

GUI harness (the shell the entry lives in), run on the FINAL binary:

- `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene $L/gui > $L/gui-harness-2.log 2>&1` -> EXIT **0**,
  `PASS: shell control-surface driver (every check held)` (arrange/mix/edit views, screenshots
  `shell-arrange.png`, `shell-mix.png`, `shell-edit.png` unchanged by this fix, same sha256 as the run
  before it).

## 6. Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-2.log 2>&1` -> EXIT **0**
  (with all four changed files in place: product, test, ledger, this report. `$L/gates-1.log` is the same table
  taken before the report existed - EXIT 0, same 8 rows.)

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

`src/gui/SessionGridMenus.cpp` was already in `tests/fork-sources.txt:2471`; the changed inherited test file
gets its ledger entry at `tests/upstream-modifications.txt:6415` (`gui-1203: ...`), in the same commit.

## 7. Files changed

- `src/gui/SessionGridMenus.cpp` - `cellEditDefaults`, used by `populateCell`'s `Edit Cell...` entry.
- `tests/src/gui/SessionGridViewTest.cpp` - `editCellSavesAnAudioCellsGainWithoutItsMissingPattern`, plus the
  `cellForm` / `clickRun` helpers and includes.
- `tests/upstream-modifications.txt` - the ledger entry for that test file.
- this report.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** §4:
  reverted -> `ctest` EXIT 8 with `Pattern: -1 is outside the range 0 to 2147483647`
  (`$L/test-4b-red-2.log`); restored -> EXIT 0, 20/20 (`$L/test-4b-green-2.log`). The first RED run
  (`$L/test-red-1.log`, EXIT 8) was the same failure before the fix existed at all.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The form is built from the slot
  state `session.get_state` answers, the assertion is on `collect()` (a pure function of the form's fields),
  and the Run's effect is read from the same command's answer (`session.get_state`) with a
  `QTRY_COMPARE_WITH_TIMEOUT` that is satisfied synchronously by the registry call the click makes - no
  sleeps, no threads, no audio device involvement beyond the suite's Dummy device. The undo check calls
  `control.undo` and reads the resulting state, not a timer.
- **The fix is at the cause and complete: every caller and sibling checked.** Only `populateCell` seeds
  `Edit Cell...` defaults from a slot state; its siblings in the same file were read and remain consistent:
  `addPatternPicker` (`:148`, pattern always a real id from `session.pattern_list`),
  `addPlaybackEntries` (`:132-172`, playback keys `gain_db/transpose/detune/loop_start/loop_length/warp/warp_bpm/ram`
  are all in range for any slot the model can hold), `populateScene` (`name/color/tempo/timesig`),
  `browser.save_clip` (name only), `session.jump_slot` (`position_ticks: 0`). `populateCell`'s signature and
  its other entries are unchanged; `include/SessionGridMenus.h` needed no change. A MIDI cell's form still
  carries its pattern id (asserted).
- **No collateral damage.** No data format, command schema, handler or model changed; only which optional
  form default the menu hands to `session.set_slot`. Old projects' `<session>` blocks load through
  `SessionModel` untouched. The only check touched is the form's own; the seeded values are unchanged for
  every cell that HAS a pattern (id >= 0) or is audio/empty without one.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the refusal was
  reproduced in this session (§4).
- **Undo, realtime, commands.** One Run is one journal step (asserted: a single `control.undo` restores the
  gain). Nothing new runs on the audio thread - the changed code builds a `QJsonObject` while a context
  menu is populated on the GUI thread. No control command was added, and no command schema changed, so
  `ControlCommandsSnapshot` is untouched.
- **Completion check:** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1203-session-launch-an-audio-cell-in-session--3121c182d6f2 > $L/submit-1.log 2>&1` -> EXIT **0**,
  `RESULT: PASS - submit` (commits on the branch, clean tree, report, tests changed, gates all PASS).
- **Sibling commands (`submit_check` note):** the diff touches no `ControlCommands*` or
  `ControlReversibilityTable*` file, so there is no sibling command set to re-check. `session.set_slot`
  itself is unchanged - the fix is entirely on the caller side.

## Other findings

- `session.get_state` reporting `pattern: -1` for a cell that has no pattern is the source of this class of
  bug (it is also what an agent must special-case). Making the state say `pattern: null` (or omitting it)
  for non-MIDI cells would be a wire-contract change affecting agents, the MCP snapshot and tests - out of
  scope here, and reported rather than done.
- The `Edit Cell...` form does not seed the playback fields (`gain_db`, loop, warp) even for an audio cell,
  although `addPlaybackEntries` does; a person editing a gain there starts from blank. Not this bug, not
  changed.
