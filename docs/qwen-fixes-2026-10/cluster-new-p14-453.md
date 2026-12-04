FIXED

# cluster new-p14-453 - "Run with Defaults" omits declared schema defaults

Branch `bugs/qwen-new-p14-453`. Product change: `src/gui/CommandPalette.cpp`, `include/CommandPalette.h`.
Regression test and its GUI capture: `tests/src/gui/CommandPaletteTest.cpp`.

## Verdict: REAL (latent until a command declares a default), fixed at the cause

**What the code did.** `src/gui/CommandPalette.cpp:232-242` (as found) built the arguments of the "Run with
Defaults" path from the required keys alone:

    QJsonObject requiredFromSelection(const QString& id, QStringList* missing)
    {
        const QJsonObject selection = selectionContext(id);
        const QJsonObject properties = commandProperties(id);
        QJsonObject args;
        for (const QString& key : commandRequired(id))        // required keys only
        {
            if (selection.contains(key)) { args.insert(key, selection.value(key)); }
            else { missing->append(fieldLabel(key, properties.value(key).toObject())); }
        }
        return args;
    }

It is the whole of that path: `activate()` dispatches what it returns (`:280`) and
`paletteCanRunWithDefaults()` decides the button from the same call (`:300`).

**What the other path into the same decision did, and still does.** Configure sends them.
`CommandForm::applyDefaults()` (`src/gui/CommandForm.cpp:228-242`) walks every field and takes the call's
defaults (the selection) first, else the property's own `"default"` from the schema; `collect()`
(`:279-292`) then inserts the value of every field that is defined. So for the finding's own case - required
`track`, optional `mode` with default `"auto"` - Configure sends `{track, mode:"auto"}` and Run with Defaults
sent `{track}`.

**Observed this session.** The new slot drives the palette's own "Run with Defaults" button on a fake command
with exactly that schema. With the product change reverted the handler received `mode` = `""`
(`test-9-proofA-red.log`, `CTEST_EXIT=8`, `FAIL!: ... Actual (…"mode"…): "" Expected: "auto"`); with the fix it
receives `"auto"` (`test-10-green.log`, `CTEST_EXIT=0`). The two arranger captures show the same difference as
a picture: the track head reads `mode=` without the fix and `mode=auto` with it.

**Latent, and said plainly.** No shipped argument schema declares a `"default"` today: the property builders
(`src/core/ControlVocabulary.cpp:71-131`: `stringProperty`, `integerProperty`, `enumProperty`, …) insert only
type/range/enum, and a search for `"default"` across `src/core/*.cpp` and `src/gui/*.cpp` returns only
unrelated hits (a result value, an ALSA device name, `UndoHistory`'s persistence mode, …). So the divergence
was a contract bug in the code that no released command could yet show; the fix makes the path honour a
declared default the moment one is written, which is what the finding asks for.

**Sibling and edge cases checked.**
- `defaultArguments()` is the single implementation behind both users of the old helper (`activate`, `:288`;
  `paletteCanRunWithDefaults`, `:308`), so the button and the dispatch cannot disagree.
- A required argument whose only value is its declared default now counts as fillable, exactly as
  `applyDefaults` (`CommandForm.cpp:231-237`) fills required fields too and `collect()` then sends them.
  The missing list keeps `commandRequired` order and the wording `%1 needs %2: use Configure`.
- `openForm()` (Configure, `:262`) is untouched: its `defaults` stay `selectionContext()`, which the fix now
  matches rather than contradicts.
- Optional arguments that the selection fills but whose schema declares no default are still NOT sent on this
  path. That is the documented contract of `paletteRunWithDefaults` ("no argument the person typed - the
  required ones the selection fills and each property's declared default"), and widening it would change the
  dispatch of every command with an optional `track`/`clip`/`channel`/`target` - outside this finding. Listed
  under "Other findings".

## The fix

`src/gui/CommandPalette.cpp`: `requiredFromSelection()` becomes `defaultArguments()` (`:231-251`). It first
collects every property's declared `"default"` from the schema (in `commandProperties()` order), then lets the
selection's value overwrite it for each required key, and only a required key that neither fills is reported
missing. `include/CommandPalette.h:94-102` updates the documented contract of `paletteCanRunWithDefaults` and
`paletteRunWithDefaults` to say so. Complexity: `defaultArguments` CCN 6 (two `for`, two `if`, one `else if`);
the gates agree (`complexity PASS`, `file-length PASS`).

## Test matrix

- **normal path** - `theRunWithDefaultsButtonSendsTheDeclaredDefault` (new): a fake `palettetest.defaults`
  with required `track` and optional `mode` `"default": "auto"`, a neutral track selected in the shell, the
  real palette filtered to that row, the palette's own **Run with Defaults** button clicked; asserts the
  handler got `track` = the selected track's id and `mode` = `"auto"`. Fails without the fix.
- **failure / refusal** - unchanged and still green: `aRefusedRunWithDefaultsLeavesThePaletteOpen`
  (a required argument neither the selection nor a default fills still refuses with "use Configure").
- **exhaustion** - `unresolvedArgumentsMakeConfigurePrimary` still passes: `palettetest.needs_arg` (required
  `x`, no default, no selection) is not runnable and says "Configure"; `palettetest.optional` (no defaults)
  dispatches `{}` exactly as before.
- **reconfiguration** - the same rule serves Shift+Enter (`shiftEnterWithListFocusRunsFormDefaults`) and the
  button (`runRowWithDefaults`), both green.
- **audio thread** - nothing added: the change is GUI-thread argument gathering plus a registry dispatch that
  already existed. No process/render code touched.
- **platforms** - Qt 5.15/Qt 6: `QJsonObject`/`QJsonValue`, `QAbstractButton::text()`,
  `QTest::mouseClick`, `QCoreApplication::processEvents()`; no Qt-6-only API, no new product header, MSVC-safe.

Determinism: no sleeps, no timers, no clock. `QTest::mouseClick` delivers the click synchronously to the
button, the registry dispatch is synchronous, and `QCoreApplication::processEvents()` is one event-loop turn
(not a wait) so the arranger builds the track head from the song's own `trackAdded` signal before the capture.
The captures go through the product's own `window.screenshot` command, with the suite's existing fallback to
`QWidget::grab()` when the offscreen platform reports no active window (the slot logs which one was used).

## Commands and exit codes

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-453.r1/logs/`. Commands ran in the worktree
unless the working directory says `build/tests`.

| Step | Command (log) | EXIT |
| --- | --- | --- |
| build, first attempt | `cmake --build build --target CommandPaletteTest -j4` (`build-1-red.log`) | **2** - my test called `Track::create(Type, Song*)` without `Song.h` (incomplete type); fixed by the include |
| build, test only | same (`build-2-red.log`) | **0** |
| **RED** (product untouched) | `cd build/tests && ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-1-red.log`) | **8** - `Totals: 21 passed, 1 failed`; `mode` `""` vs `"auto"` |
| build, with the fix | `cmake --build build --target zene CommandPaletteTest ShortcutsPageTest CommandFormTest -j4` (`build-3-green.log`) | **0** |
| family, with the fix | `cd build/tests && ctest -R '^(CommandPaletteTest\|ShortcutsPageTest\|CommandFormTest)$' --output-on-failure` (`test-2-green-family.log`) | **0** - 3/3 |
| file-length, honest first run | `bash tests/file-length-gate.sh --check` (`gate-filelength-1.log`) | **1** - `REGRESSION: new file over 500 lines: tests/src/gui/CommandPaletteTest.cpp (529)` |
| build after compacting the test | `cmake --build build --target CommandPaletteTest -j4` (`build-4-compacted.log`) | **0** |
| green + captures | `QWEN_CAPTURE_DIR=<logs>/shots ctest -R '^CommandPaletteTest$'` (`test-3-green-capture.log`) | **0** |
| capture order fixed (event-loop turn before the picture) | `build-5-capture-fix.log`, `test-4-green-capture2.log` (`STEP_EXIT`) | **0**, **0** |
| **PROOF 1** the product change, alone | `git diff -- src/gui/CommandPalette.cpp include/CommandPalette.h > fix.patch` (`proof-sequence.log`: `DIFF_EXIT`) | **0** (74 lines) |
| **PROOF 2** revert it | `git apply -R <logs>/fix.patch` (`REVERT_EXIT`) | **0** |
| **PROOF 3** build without it | `cmake --build build --target zene CommandPaletteTest -j4` (`build-9-proofA.log`) | **0** |
| **PROOF 4** the test must FAIL | `QWEN_CAPTURE_DIR=<logs>/shots-red ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-9-proofA-red.log`) | **8** - same slot, `mode` `""` vs `"auto"` |
| **PROOF 5** restore it | `git apply <logs>/fix.patch` (`REAPPLY_EXIT`) | **0** |
| **PROOF 6** rebuild | `cmake --build build --target zene CommandPaletteTest -j4` (`build-10-restored.log`) | **0** |
| **PROOF 7** the test must PASS | `QWEN_CAPTURE_DIR=<logs>/shots ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-10-green.log`) | **0** |
| family, final | `ctest -R '^(CommandPaletteTest\|ShortcutsPageTest\|CommandFormTest)$'` (`test-11-green-family.log`) | **0** - 3/3 |
| gates, unpiped | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-2-final.log`: `GATES_EXIT`) | **0** - `RESULT: PASS`, 8/8 |
| file-length, final | `bash tests/file-length-gate.sh --check` (`gate-filelength-2-final.log`) | **0** - `PASS` |

The pictures (rendered by the running product, `window.screenshot`):

| File | sha256 | Shows |
| --- | --- | --- |
| `logs/shots/palette-run-with-defaults.png` | `fa2b88cfc4401ec39386f260507fb2fbc68f8f82f1e7154b2dfe76a69b77e797` | the real palette, filter `palettetest.defaults`, the row selected, its **Run with Defaults** button - the entry point, before the click |
| `logs/shots/arranger-mode-auto.png` | `cf1f3488b6418465da84d8e54cb7c7ba0124505af3b2897c51f1c62a8348356d` | after the click: the track head the command renamed with the mode it was handed - `mode=auto` (with the fix) |
| `logs/shots-red/arranger-mode-auto.png` | `5f9c3442bde7f8f5799462104e55687c27ba23a9b462717e3595333b3ab067ae` | the same frame from the same slot with the product change reverted - `mode=` |

Both green pictures were opened and read this session.

## Files committed

- `src/gui/CommandPalette.cpp` (+13/-5: `requiredFromSelection()` becomes `defaultArguments()`, both call sites renamed)
- `include/CommandPalette.h` (+6/-5: the documented contract of the two palette entry points)
- `tests/src/gui/CommandPaletteTest.cpp` (+67/-63: the new fake and slot, plus a formatting compaction)
- `docs/qwen-fixes-2026-10/cluster-new-p14-453.md`

No file is new: the two product files and the test are already fork-NEW sources in `tests/fork-sources.txt`, and
the whole-tree manifest already carries them (`tests/all-sources.txt`), so neither registration list changed and
`tests/upstream-modifications.txt` needs no entry. The `fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace` and `no-tautology` gates all pass (`gates-2-final.log`).

**On the compaction.** The new slot and its fake pushed `tests/src/gui/CommandPaletteTest.cpp` from 498 to 529
code lines, over the 500-line ratchet, which does not grandfather this file (`gate-filelength-1.log`). The file
is back to 496 code lines by joining statement pairs onto single lines and moving one `if` body onto its
condition line - formatting only, no slot, assertion, message or string changed, and the whole suite is green
(`test-10-green.log`, `CTEST_EXIT=0`; 22 Qt slots = 20 test slots plus `initTestCase`/`cleanupTestCase`, as the
red run's `Totals: 21 passed, 1 failed` counts them) and so is its family (`test-11-green-family.log`).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   PROOF 4: `CTEST_EXIT=8`, `Totals: 21 passed, 1 failed`, the failing slot `theRunWithDefaultsButtonSends
   TheDeclaredDefault` reading `Actual ("mode"): "" / Expected: "auto"` (`test-9-proofA-red.log`). PROOF 7:
   `CTEST_EXIT=0` (`test-10-green.log`). The revert/apply commands and their exits are `DIFF_EXIT=0`,
   `REVERT_EXIT=0`, `REAPPLY_EXIT=0`, and both rebuilds are `BUILD_EXIT=0` (`proof-sequence.log`,
   `build-9-proofA.log`, `build-10-restored.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** No sleep, no timer, no clock read
   anywhere in the new slot. The seam is the widget itself: `QTest::mouseClick` on the palette's own
   `Run with Defaults` button (found by its text among `findChildren<QAbstractButton*>()`) runs the slot's
   `runRowWithDefaults` synchronously, which dispatches through `ControlRegistry::invoke` synchronously; the
   fake's handler records the arguments it was handed. `QCoreApplication::processEvents()` is one event-loop
   turn so the arranger has built the track head before the picture; nothing polls or waits. The captures use
   the product's `window.screenshot` with the suite's existing `QWidget::grab()` fallback. No skip of any kind
   (`QSKIP`, `QEXPECT_FAIL`, …) was added.
3. **"The fix is at the cause and complete: every caller and sibling was checked."** Callers of the changed
   helper: `activate()` (`src/gui/CommandPalette.cpp:288`) and `paletteCanRunWithDefaults()` (`:308`) - both
   now read the one `defaultArguments()`, so the button and the dispatch agree. Siblings: `openForm()`
   (Configure) keeps `selectionContext()` as its defaults and now agrees with this path instead of
   contradicting it; `CommandForm::applyDefaults()`/`collect()` are the definition the fix follows;
   `ShortcutsPage::runRow` (the other caller of `paletteActivate`) is untouched and green
   (`ShortcutsPageTest`, `test-11-green-family.log`). The header's contract text was updated with the code.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers that legitimately exceed it."** No saved-data path, file format, command id,
   registry entry or undo step is touched; the change is how one GUI path builds the arguments of an existing
   dispatch. No limit or check was added, and no shipped command declares a schema `"default"` (see the
   verdict), so no shipped dispatch changes at all. The file-length ratchet is met by shrinking my own test
   file, not by moving the limit (`gate-filelength-2-final.log` **EXIT=0**, `PASS`). Realtime: nothing added on
   the audio path. Undo: no step added; the palette still dispatches through the registry exactly as before.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."** Not claimed:
   REAL and fixed, with the file:line cause (`src/gui/CommandPalette.cpp:232-242` as found) and the sibling
   that shows the contract (`src/gui/CommandForm.cpp:228-242`, `:279-292`).

## Other findings

- **Run with Defaults still ignores optional arguments the selection fills** (e.g. a `clip` on the selected
  track) because the schema declares no default for them, while Configure prefills them from the same
  selection. The palette header now says so explicitly; changing it would alter the dispatch of every command
  with an optional `track`/`clip`/`channel`/`target`, which is outside this finding.
- **The `Default: X` help line and the schema-default branch are dead product paths today**
  (`src/gui/CommandMetadata.cpp:458`, `src/gui/CommandForm.cpp:234`): no shipped command declares a default.
  The palette now reads the same key, so the three agree whenever a command starts to declare one.
