FIXED

# cluster new-p15-298 — a project name in a command form's fixed field was read as rich text

## Verdict

FIXED. `CommandForm`'s fixed-value row built a `QLabel` and left its text format at Qt's default
(`Qt::AutoText`), so a track or channel name resolved from project data was interpreted as rich text when it
looked like markup. The row is now `Qt::PlainText` (`src/gui/CommandForm.cpp:132`), and the name a person reads
is exactly the name the project holds.

## Where the bug was (REAL, not already fixed on this branch)

| # | Fact | Evidence |
|---|------|----------|
| 1 | The fixed row is a `QLabel` built from `formfield::fixedText(key, value)`, with no text format set (before the fix) | `src/gui/CommandForm.cpp:128-133` (the label is created at :128; before this change it set only `objectName` and `setTextInteractionFlags`) |
| 2 | `fixedText` is not the raw value: it resolves the id to a **name from the project** and appends the id | `src/gui/CommandFormFields.cpp:594-599` — `nameOf(value.toString())`, `"%1  (%2)"` |
| 3 | `nameOf` reads those names out of the project's own data: the song's tracks, the mixer's channels, the selected clip's name | `src/gui/CommandFormFields.cpp:170-177`; `projectTracks()` at `src/gui/CommandFormFields.cpp:126-133` (`Engine::getSong()->tracks()`, `track->name()`), `mixerChannels()` at :135-145 (`mixerChannel(i)->m_name`) |
| 4 | A `QLabel`'s default format is `Qt::AutoText`, i.e. `Qt::mightBeRichText()` decides, so `<b>Muted</b>` renders bold without its tags | Qt's `QLabel::textFormat` property, default `Qt::AutoText` (`QLabel::setTextFormat`/`textFormat`, Qt 6 `qlabel.cpp`); confirmed by the RED run below: the label's `textFormat()` was not `Qt::PlainText` and the row rendered the name as rich text |

The finding's line 126 is this loop on the untouched tree (`for` at :125, the label created at :128); after the
fix the loop runs :125-135 and the label is still created at :128.

Reproduced this session before any product change:

```
FAIL!  : CommandFormTest::aFixedTargetNameIsShownAsPlainText() 'value->textFormat() == Qt::PlainText' returned FALSE.
        (the fixed row renders the project's own name '<b>Muted</b>  (trk-8)' as rich text)
Totals: 42 passed, 1 failed, 0 skipped, 0 blacklisted, 336ms
```
(`logs/test-1-red.log`, ctest EXIT=8)

## The fix

`src/gui/CommandForm.cpp:130-132` — three lines, at the cause, in the loop that builds every fixed row
(track, channel, clip and any other fixed argument):

```cpp
// The name is the project's data, not markup: a track called `<b>Muted</b>` reads as that name, and a
// reviewer of the command's target is not shown a word the project does not hold (new-p15-298).
value->setTextFormat(Qt::PlainText);
```

`Qt::PlainText` is the documented way to stop a `QLabel` interpreting markup, and it leaves `text()` — what a
reviewer selects and copies, and what assistive technology reads — byte-identical to the resolved name. No
other call site: `fixedText(` has one caller (`src/gui/CommandForm.cpp:128`) and one definition
(`src/gui/CommandFormFields.cpp:594`), and `fixed:` is the only object name of that shape in the product
(`src/gui/CommandForm.cpp:129`). The form's other labels carry schema keys, product metadata and help text, not
project data, so they are not siblings of this defect and were left alone.

## Regression tests

1. `tests/src/gui/CommandFormTest.cpp` — `aFixedTargetNameIsShownAsPlainText` (the area's own test file, no real
   interface needed). A sample track named `<b>Muted</b>` is put in the project, the **real** track menu
   (`LibraryCommandMenus::populateTrack`, the menu a track header carries) is built, and its own
   `Add Spacer Below...` entry (`track.set_spacer`, which fixes `track`) is triggered. The form it opens must
   show the fixed row as plain text and must carry the literal name.
2. `tests/src/gui/TrackHeaderOwnedDialogTest.cpp` — `theFixedTargetRowReadsTheTracksNameLiterally` (the real
   application). The track header's own `Track Delay...` entry is triggered for a track named `<b>Muted</b>`;
   the form's `fixed:target` row must be plain text, and the run that asks for a picture renders it with the
   product's own `window.screenshot` command.

## Commands, with the exit codes they printed

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-298.r1/logs/`.

| # | Command | Log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target CommandFormTest -j4` (test added, product unchanged) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R CommandFormTest --output-on-failure` | `test-1-red.log` | **8** (RED: the new case fails, 42 other cases pass) |
| 3 | `cmake --build build --target CommandFormTest zene -j4` (with the fix) | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R CommandFormTest --output-on-failure` | `test-2-green.log` | 0 |
| 5 | `cd build/tests && ./CommandFormTest` | `test-3-green-binary.log` | 0 (`PASS aFixedTargetNameIsShownAsPlainText`; `Totals: 43 passed, 0 failed`) |
| 6 | `cmake --build build --target TrackHeaderOwnedDialogTest -j4` | `build-5-capture.log` | 0 |
| 7 | `ZENE_TEST_FORM_SHOT=<logs>/shots ./TrackHeaderOwnedDialogTest` | `gui-1-capture.log` | 0 (`captured with window.screenshot window=active -> .../shots/fixed-target-name.png`; `Totals: 5 passed, 0 failed`) |
| 8 | `git diff -- src/gui/CommandForm.cpp > <logs>/fix.patch` | — | 0 |
| 9 | `git apply -R <logs>/fix.patch` (product change reverted) | — | 0 |
| 10 | `cmake --build build --target CommandFormTest TrackHeaderOwnedDialogTest -j4` | `build-6-reverted.log` | 0 |
| 11 | `cd build/tests && ./CommandFormTest` | `test-4-reverted.log` | **1** (RED: `FAIL! : aFixedTargetNameIsShownAsPlainText ... as rich text`, 42 passed, 1 failed) |
| 12 | `cd build/tests && ./TrackHeaderOwnedDialogTest` | `test-5-reverted-capture.log` | **1** (RED: `FAIL! : theFixedTargetRowReadsTheTracksNameLiterally ... as rich text`, 4 passed, 1 failed) |
| 13 | `git apply <logs>/fix.patch` (fix restored) | — | 0 |
| 14 | `cmake --build build --target CommandFormTest TrackHeaderOwnedDialogTest zene -j4` | `build-7-restored.log` | 0 |
| 15 | `cd build/tests && ./CommandFormTest` | `test-6-restored.log` | 0 (`PASS aFixedTargetNameIsShownAsPlainText`; `Totals: 43 passed, 0 failed`) |
| 16 | `ZENE_TEST_FORM_SHOT=<logs>/shots ./TrackHeaderOwnedDialogTest` | `test-7-restored-capture.log` | 0 (`PASS theFixedTargetRowReadsTheTracksNameLiterally`; `Totals: 5 passed, 0 failed`) |
| 17 | `cd build/tests && ctest -R 'CommandFormTest\|TrackHeaderOwnedDialogTest' --output-on-failure` | `test-8-family.log` | 0 (`100% tests passed out of 2`) |
| 18 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 |

The gate table as printed (saved unpiped in `gates-1.log`):

```
feature-check kads-new-p15-298 (base 8e48d6bd3, 3 changed files; logs in .../logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## GUI evidence

`shots/fixed-target-name.png`, sha256 `7827ebd48a7a8c5e692c4676693921445b73b7491e17651e47bb44c0c064158f`,
produced by the product's own control command `window.screenshot` with `window: "active"` (the mechanism line
in `logs/gui-1-capture.log` / `test-7-restored-capture.log` says so). It shows the `Track Delay...` form opened
from the track header's menu, its fixed row reading `Target   <b>Muted</b>  (trk-10)` — the tags visible, the
name literal. The same run's assertion fails when the fix is reverted (row 12 above), so the picture is of the
state the fix produces, not of a state it leaves unchanged.

## Self-check

Answering every ASK item from `submit_check.py` (`logs/submit-1.log`):

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
   `git apply -R logs/fix.patch` (EXIT 0) → rebuild (`build-6-reverted.log`, EXIT 0) → `./CommandFormTest`
   EXIT **1** (`test-4-reverted.log`: `'value->textFormat() == Qt::PlainText' returned FALSE ... as rich text`)
   and `./TrackHeaderOwnedDialogTest` EXIT **1** (`test-5-reverted-capture.log`, same assertion).
   Restored: `git apply logs/fix.patch` (EXIT 0) → rebuild (`build-7-restored.log`, EXIT 0) →
   `./CommandFormTest` EXIT **0** (43 passed, `test-6-restored.log`) and `./TrackHeaderOwnedDialogTest` EXIT
   **0** (5 passed, `test-7-restored-capture.log`). The earlier RED before any fix was written
   (`test-1-red.log`, ctest EXIT 8) shows the same failure on the untouched tree.
2. **The test is deterministic.** Nothing waits on wall-clock time: no `qWait`, no sleep, no timer in either
   new case. The seam is the value under test — a track whose `name()` is literally `<b>Muted</b>` is put in the
   project, and the form resolves it through the product's own `nameOf` (`src/gui/CommandFormFields.cpp:170`);
   the assertion reads `QLabel::textFormat()`, a property, not a rendered pixel or a timing. The picture is
   taken after `QCoreApplication::processEvents()`, and its assertion is the same property, so a platform that
   cannot focus a window changes the capture mechanism, never the verdict.
3. **The fix is at the cause and complete.** One production line, in the only loop that builds fixed rows
   (`CommandForm::addBody`, `src/gui/CommandForm.cpp:125-135`): every fixed argument (track, channel, clip,
   anything else) goes through it, and `fixedText()` has exactly one caller. The key label beside it
   (`fieldLabel`) is a schema key, not project data; the form's other labels are product text; the help and
   answer surfaces are a `QLabel` of metadata and a `QPlainTextEdit`. So no sibling of this defect exists in
   this form, and nothing outside the reported behaviour changed (3 lines added, 1 changed file under `src/`).
4. **No collateral damage.** The change is display-only: no serialisation, no schema, no command argument, no
   undo entry, and no data is rewritten — `QLabel::text()` is the same string before and after, so a copied
   fixed row, the accessible name path and any saved project are untouched. Old projects load as before
   (`CommandFormTest`'s 42 other cases and `TrackHeaderOwnedDialogTest`'s 4 other cases pass unchanged, rows
   5, 16 and 17 above), and nothing on the audio thread is involved (the form is UI-thread code; no allocation,
   lock, wait or log was added to render/process code).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED runs above
   show the defect on this branch before the change.

Registration: `src/gui/CommandForm.cpp` is fork-NEW product code, already in `tests/fork-sources.txt:2382` and
`tests/all-sources.txt:2469`, so it needs no ledger line; the two test files are already in
`tests/all-sources.txt` (`tests/src/gui/CommandFormTest.cpp:3510`,
`tests/src/gui/TrackHeaderOwnedDialogTest.cpp:3685`), and Gate 6 allows every change under `tests/**` without a
declaration. Gate 9 (`fork-sources`) and the manifest recipe (`all-sources-reproduce`) both pass in the table
above.

## Other findings

- A new test *target* was not added in this lane: a direct `cmake -S . -B build` is refused by the build guard
  ("bunny-guard: configuring is the parent's job; the lane build tree is already configured"), EXIT 97
  (`logs/build-4-configure.log`), and the first build attempt for a not-yet-configured target failed with
  `make: *** No rule to make target 'CommandFormFixedRowCaptureTest'` (`logs/build-3-capture.log`). The GUI
  capture case therefore lives in the existing real-GUI test that already owns the form a track header opens,
  instead of a separate harness binary; no `tests/CMakeLists.txt` change is in the commit.
- Not fixed here (outside this finding): `src/gui/MixerChannelView.cpp:224` and `src/gui/MixerSendsBanner.cpp:60`
  explicitly choose `Qt::RichText` for their own composed text; they compose it themselves, so they are not the
  same defect, but they are the same class worth a look by whoever owns those views.
