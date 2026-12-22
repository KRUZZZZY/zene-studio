FIXED

# cluster new-p14-453 - "Run with Defaults" omits declared schema defaults

Branch `bugs/qwen-new-p14-453`. Product change: `src/gui/CommandPalette.cpp`, `include/CommandPalette.h`.
Regression test: `tests/src/gui/CommandPaletteTest.cpp` with its fixtures in `tests/src/gui/CommandPaletteTestSupport.h`.

Round 2 answered the auto-check that sent round 1 back (a test-weakening hit, not a product defect). The product
fix and the RED/GREEN proof were kept and re-run from scratch on this tree; see "Round 2" and "Commands and exit
codes" below.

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

It was the whole of that path: `activate()` dispatched what it returned, and `paletteCanRunWithDefaults()`
decided the button from the same call.

**What the other path into the same decision did, and still does.** Configure sends the defaults.
`CommandForm::applyDefaults()` (`src/gui/CommandForm.cpp:228-244`) walks every field and takes the call's defaults
(the selection) first, else the property's own `"default"` from the schema (`:234`); `collect()`
(`src/gui/CommandForm.cpp:279-292`) then inserts the value of every field that is defined. So for the finding's own
case - required `track`, optional `mode` with default `"auto"` - Configure sent `{track, mode:"auto"}` and Run with
Defaults sent `{track}`.

**Observed this session.** The regression slot drives the palette's own "Run with Defaults" button on a fake
command with exactly that schema. With the product change reverted the handler received `mode` = `""`
(`test-2-proof-red.log`, `CTEST_EXIT=8`, `Actual ("mode"): "" / Expected: "auto"`); with the fix it receives
`"auto"` (`test-3-green.log`, `CTEST_EXIT=0`). The two arranger captures show the same difference as a picture:
the track head reads `mode=` without the fix and `mode=auto` with it.

**Latent, and said plainly.** No shipped argument schema declares a `"default"` today. Re-verified this session
with the fff tools: the only product code that reads the key is `CommandForm.cpp:234`, `CommandMetadata.cpp:458`
and now `CommandPalette.cpp:242`; the only `insert(QStringLiteral("default"), ...)` in `src/` is a reply field in
`src/core/ControlCommandsHardwareIo.cpp:176`, not a schema. The property builders in `src/core/ControlVocabulary.cpp`
(`stringProperty()` `:70-73`, the enum builder `:128-133`) insert only type/range/enum. So the divergence was a
contract bug in the code that no released command could yet show; the fix makes the path honour a declared default
the moment one is written, which is what the finding asks for.

**Sibling and edge cases checked.**
- `defaultArguments()` is the single implementation behind both users of the old helper (`activate`,
  `src/gui/CommandPalette.cpp:288`; `paletteCanRunWithDefaults`, `:308`), so the button and the dispatch cannot
  disagree.
- A required argument whose only value is its declared default now counts as fillable, exactly as `applyDefaults`
  (`CommandForm.cpp:231-237`) fills required fields too and `collect()` then sends them. The missing list keeps
  `commandRequired` order and the wording `%1 needs %2: use Configure`.
- `openForm()` (Configure, `src/gui/CommandPalette.cpp:268-275`) is untouched: its `defaults` stay
  `selectionContext()`, which the fix now matches rather than contradicts.
- Optional arguments that the selection fills but whose schema declares no default are still NOT sent on this
  path. That is the documented contract of `paletteRunWithDefaults` (`include/CommandPalette.h:98-102`: "no
  argument the person typed - the required ones the selection fills and each property's declared default"), and
  widening it would change the dispatch of every command with an optional `track`/`clip`/`channel`/`target` -
  outside this finding. Listed under "Other findings".

## The fix

`src/gui/CommandPalette.cpp`: `requiredFromSelection()` becomes `defaultArguments()` (`:235-251`). It first
collects every property's declared `"default"` from the schema (in `commandProperties()` order, `:240-244`), then
lets the selection's value overwrite it for each required key (`:245-249`), and only a required key that neither
fills is reported missing. `include/CommandPalette.h:94-102` updates the documented contract of
`paletteCanRunWithDefaults` and `paletteRunWithDefaults` to say so. Complexity: `defaultArguments` CCN 6 (two
`for`, two `if`, one `else if`); the gates agree (`complexity PASS`, `file-length PASS`, `gates-2-final.log`).

## Round 2 - the test weakening the previous attempt was sent back for

The auto-check reported:

    kads_submit_extra: 1 problem(s) against base 8e48d6bd35:
     - WEAKENING tests/src/gui/CommandPaletteTest.cpp: 6 assertion(s) removed and not replaced
       (removed: QVERIFY x21, QCOMPARE x6, QVERIFY2 x2)

**What that check measures.** `weakening()` in
`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py` counts assertion *lines* in
`git diff -U0 base..HEAD -- <test file>`: lines matching `ASSERT_RE` (QVERIFY, QVERIFY2, QCOMPARE, ...) that start
with `-` versus `+`, and reports a positive difference. **Cause of the hit:** round 1 shrank the test file under
the 500-line ratchet by joining statement pairs onto single lines; 29 assertion lines were removed and 23 added,
so six assertions existed but no longer on their own lines. The product code was not involved.

**The repair, done on this tree.**
1. `tests/src/gui/CommandPaletteTest.cpp` was restored to its exact base content
   (`git show 8e48d6bd35c7c62202d5d0f880e43926500f4e15:tests/src/gui/CommandPaletteTest.cpp`, kept as
   `base-CommandPaletteTest.cpp` in this run's log folder) - every base slot and every base assertion verbatim.
2. Only the non-assertion helper block (base lines 75-227: fixture helpers, the `palettetest.*` fakes, the
   capture helpers) moved out, unchanged apart from `inline` and a namespace, into the new
   `tests/src/gui/CommandPaletteTestSupport.h`. That block contains no assertion (verified by diff: the header's
   removed/added assertion-line count is 0). The `.cpp` keeps `using namespace lmms::gui::commandpalettetest;`, so
   no call site changed.
3. The new slot `theRunWithDefaultsButtonSendsTheDeclaredDefault` and the `palettetest.defaults` fake (which now
   records the arguments it was handed in `g_lastArgs`) live in the header/`.cpp` as before, and every assertion
   stays on its own line.
4. `tests/fork-sources.txt` and `tests/all-sources.txt` gained the new header right after the `CommandPaletteTest.cpp`
   line (LC_ALL=C order: `.` < `S`); both end with a newline.

**Re-measured with the check's own rule** (`git diff -U0 8e48d6bd35..HEAD` over both test files, same `ASSERT_RE`):

| File | assertion lines removed | assertion lines added | net lost |
| --- | --- | --- | --- |
| `tests/src/gui/CommandPaletteTest.cpp` | **0** | 7 (QVERIFY x2, QVERIFY2 x3, QCOMPARE x2 - the new slot) | none |
| `tests/src/gui/CommandPaletteTestSupport.h` | **0** | 0 | none |

The check itself now agrees: `kads_submit_extra.py --base 8e48d6bd35c7c62202d5d0f880e43926500f4e15` prints
`kads_submit_extra: weakening, registration and ratchet checks pass against base 8e48d6bd35`, `EXTRA_EXIT=0`
(`extra-2-final.log`; an earlier identical run is `extra-1.log`).

File length (the gate's own code-line count): `CommandPaletteTest.cpp` 396 code lines, `CommandPaletteTestSupport.h`
161 code lines - both under the 500-line ratchet, and the header is a new file registered in both manifests.

## Test matrix

- **normal path** - `theRunWithDefaultsButtonSendsTheDeclaredDefault` (new): a fake `palettetest.defaults` with
  required `track` and optional `mode` `"default": "auto"`, a neutral track selected in the shell, the real palette
  filtered to that row, the palette's own **Run with Defaults** button clicked; asserts the handler got `track` =
  the selected track's id and `mode` = `"auto"`. Fails without the fix.
- **failure / refusal** - unchanged and still green: `aRefusedRunWithDefaultsLeavesThePaletteOpen` (a required
  argument neither the selection nor a default fills still refuses with "use Configure").
- **exhaustion** - `unresolvedArgumentsMakeConfigurePrimary` still passes: `palettetest.needs_arg` (required `x`,
  no default, no selection) is not runnable and says "Configure"; `palettetest.optional` (no defaults) dispatches
  `{}` exactly as before.
- **reconfiguration** - the same rule serves Shift+Enter (`shiftEnterWithListFocusRunsFormDefaults`) and the
  button (`runRowWithDefaults`), both green.
- **audio thread** - nothing added: the change is GUI-thread argument gathering plus a registry dispatch that
  already existed. No process/render code touched, no allocation/lock/log added on any audio path.
- **platforms** - Qt 5.15/Qt 6: `QJsonObject`/`QJsonValue`, `QAbstractButton::text()`, `QTest::mouseClick`,
  `QCoreApplication::processEvents()`; no Qt-6-only API, no new product header, MSVC-safe.

Determinism: no sleeps, no timers, no clock. `QTest::mouseClick` delivers the click synchronously to the button,
the registry dispatch is synchronous, and `QCoreApplication::processEvents()` is one event-loop turn (not a wait)
so the arranger builds the track head from the song's own `trackAdded` signal before the capture. The captures go
through the product's own `window.screenshot` command, with the suite's existing fallback to `QWidget::grab()` when
the offscreen platform reports no active window (the slot logs which one was used).

## Commands and exit codes

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-453.r2/logs/`. Commands ran in the worktree unless
the working directory says `build/tests`.

| Step | Command (log) | EXIT |
| --- | --- | --- |
| build test + support header | `cmake --build build --target zene CommandPaletteTest -j4` (`build-1.log`) | **0** |
| red/green baseline after the rework | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/shots ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-1-green.log`) | **0** |
| **PROOF 1** the product change, alone | `git diff 8e48d6bd35c7c62202d5d0f880e43926500f4e15..HEAD -- src/gui/CommandPalette.cpp include/CommandPalette.h > <logs>/fix.patch` (`proof-sequence-2.log`: `DIFF_EXIT`) | **0** - 74-line patch |
| **PROOF 2** revert it | `git apply -R <logs>/fix.patch` (`REVERT_EXIT`) | **0** - both product files then `M` |
| **PROOF 3** build without it | `cmake --build build --target zene CommandPaletteTest -j4` (`build-2-proof-red.log`: `BUILD_EXIT`) | **0** |
| **PROOF 4** the test must FAIL | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/shots-red ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-2-proof-red.log`: `CTEST_EXIT`) | **8** - `Totals: 21 passed, 1 failed`; `Actual ("mode"): "" / Expected: "auto"` at `CommandPaletteTest.cpp(309)` |
| **PROOF 5** restore it | `git apply <logs>/fix.patch` (`REAPPLY_EXIT`) | **0** |
| **PROOF 6** rebuild | `cmake --build build --target zene CommandPaletteTest -j4` (`build-3-green.log`: `BUILD_EXIT`) | **0** |
| **PROOF 7** the test must PASS | `cd build/tests && QWEN_CAPTURE_DIR=<logs>/shots ctest -R '^CommandPaletteTest$' --output-on-failure` (`test-3-green.log`: `CTEST_EXIT`) | **0** |
| family, final | `cd build/tests && ctest -R '^(CommandPaletteTest\|ShortcutsPageTest\|CommandFormTest)$' --output-on-failure` (`test-4-family.log`: `CTEST_EXIT`) | **0** - 3/3 |
| weakening / registration / ratchet check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 8e48d6bd35c7c62202d5d0f880e43926500f4e15` (`extra-2-final.log`: `EXTRA_EXIT`) | **0** - `weakening, registration and ratchet checks pass` |
| gates, unpiped | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-2-final.log`: `GATES_EXIT`) | **0** - `RESULT: PASS`, 8/8 |
| captures hashed | `sha256sum <logs>/shots/*.png <logs>/shots-red/arranger-mode-auto.png` (`shots-sha256.log`) | **0** |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-453` (`submit-1.log`) | **0** - every check PASS, `RESULT: PASS - submit`, `SUBMIT_EXIT=0` |
| final re-run on this tree | `kads_submit_extra.py --base 8e48d6bd35...` (`extra-3-final.log`) and `feature_check.py` (`gates-3-final.log`) | **0**, **0** - both at `RESULT: PASS` |

**Honest note on the proof.** The first attempt at PROOF 1 used `git diff -- <product files>` (no range), which
produced an EMPTY patch because the product change is already committed: `REVERT_EXIT=128` and a no-op RED run
(`proof-sequence.log`). It was corrected to the base-to-HEAD range above, and every number in the table comes from
that corrected run (`proof-sequence.sh`, `proof-sequence-2.log`, ending in `SEQUENCE_DONE`).

The pictures (rendered by the running product, `window.screenshot`):

| File | sha256 | Shows |
| --- | --- | --- |
| `logs/shots/palette-run-with-defaults.png` | `fa2b88cfc4401ec39386f260507fb2fbc68f8f82f1e7154b2dfe76a69b77e797` | the real palette, filter `palettetest.defaults`, the row selected, its **Run with Defaults** button - the entry point, before the click |
| `logs/shots/arranger-mode-auto.png` | `66bdd583dc082314d9f2946387527bfaf9a827252e6a9b12ba70a2b5b8075890` | after the click: the track head the command renamed with the mode it was handed - `mode=auto` (with the fix) |
| `logs/shots-red/arranger-mode-auto.png` | `191f4bd33483453c786a0fdf1d2f09c8d7223f069c0b0a6276536bd6b7411985` | the same frame from the same slot with the product change reverted - `mode=` |

All three pictures were opened and read this session: the green arranger capture reads `mode=auto`, the red one
reads `mode=`, and the palette capture shows the filtered row with its Run with Defaults button.

## Files committed

- `src/gui/CommandPalette.cpp` (+13/-5: `requiredFromSelection()` becomes `defaultArguments()`, both call sites
  renamed) - commit `43ee4c2746`
- `include/CommandPalette.h` (+6/-5: the documented contract of the two palette entry points) - `43ee4c2746`
- `tests/src/gui/CommandPaletteTest.cpp` - round 2 restores it to the base content plus the new slot and the
  support-header include: `f30a6e0b62`
- `tests/src/gui/CommandPaletteTestSupport.h` - new file (161 code lines), `f30a6e0b62`
- `tests/fork-sources.txt`, `tests/all-sources.txt` - the new header registered, `f30a6e0b62`
- `docs/qwen-fixes-2026-10/cluster-new-p14-453.md` - this report

`tests/upstream-modifications.txt` needs no entry: both product files are already fork-NEW sources in
`tests/fork-sources.txt`, and the `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace` and `no-tautology` gates all pass (`gates-2-final.log`).

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   PROOF 4: `CTEST_EXIT=8`, `Totals: 21 passed, 1 failed`, the failing slot
   `theRunWithDefaultsButtonSendsTheDeclaredDefault` reading `Actual ("mode"): "" / Expected: "auto"`
   (`test-2-proof-red.log`). PROOF 7: `CTEST_EXIT=0` (`test-3-green.log`). The revert/apply commands and their
   exits are `DIFF_EXIT=0`, `REVERT_EXIT=0`, `REAPPLY_EXIT=0`, and both rebuilds are `BUILD_EXIT=0`
   (`proof-sequence-2.log`, `build-2-proof-red.log`, `build-3-green.log`). The same slot is the only failing one
   in the red run, so the test is the thing that catches the bug.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values)."**
   No sleep, no timer, no clock read anywhere in the new slot. The seam is the widget itself:
   `QTest::mouseClick` on the palette's own `Run with Defaults` button (found by its text among
   `findChildren<QAbstractButton*>()`) runs the slot's `runRowWithDefaults` synchronously, which dispatches
   through `ControlRegistry::invoke` synchronously; the fake's handler records the arguments it was handed in
   `g_lastArgs`. `QCoreApplication::processEvents()` is one event-loop turn so the arranger has built the track
   head before the picture; nothing polls or waits. No skip of any kind (`QSKIP`, `QEXPECT_FAIL`, ...) was added,
   and the weakening check above shows no assertion line was lost.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** Callers of the changed helper: `activate()` (`src/gui/CommandPalette.cpp:288`) and
   `paletteCanRunWithDefaults()` (`:308`) - both now read the one `defaultArguments()`, so the button and the
   dispatch agree. Siblings: `openForm()` (Configure, `:268-275`) keeps `selectionContext()` as its defaults and
   now agrees with this path instead of contradicting it; `CommandForm::applyDefaults()`/`collect()`
   (`src/gui/CommandForm.cpp:228-244`, `:279-292`) are the definition the fix follows; `ShortcutsPage::runRow`
   (the other caller of `paletteActivate`) is untouched and green (`ShortcutsPageTest`, `test-4-family.log`).
   The header's contract text was updated with the code (`.h` and `.cpp` in the same commit, and `zene` rebuilt
   with it: `BUILD_EXIT=0`).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
   does not hit other callers that legitimately exceed it."** No saved-data path, file format, command id,
   registry entry, control command or undo step is touched; the change is how one GUI path builds the arguments
   of an existing dispatch. No limit or check was added, and no shipped command declares a schema `"default"`
   (re-verified this session with the fff tools, see the verdict), so no shipped dispatch changes at all. The
   test-file ratchet is met by moving fixtures into a registered new header, not by touching the limit, and the
   weakening check confirms every base assertion is still there.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract."**
   Not claimed: REAL and fixed, with the file:line cause (`src/gui/CommandPalette.cpp:232-242` as found) and the
   sibling that shows the contract (`src/gui/CommandForm.cpp:228-244`, `:279-292`,
   `include/CommandPalette.h:98-102`).
6. **Answered for the round-1 send-back ("WEAKENING ... 6 assertion(s) removed and not replaced").** Every base
   assertion is back, verbatim, one per line: the diff from `8e48d6bd35` to this branch removes **0** assertion
   lines from `tests/src/gui/CommandPaletteTest.cpp` and adds the new slot's 7 (table under "Round 2"). The
   fixtures moved to `tests/src/gui/CommandPaletteTestSupport.h`, which contains no assertion and is registered
   in `tests/fork-sources.txt` and `tests/all-sources.txt`. `kads_submit_extra.py --base 8e48d6bd35...` reports
   `weakening, registration and ratchet checks pass`, `EXTRA_EXIT=0` (`extra-2-final.log`).

## Other findings

- **Run with Defaults still ignores optional arguments the selection fills** (e.g. a `clip` on the selected track)
  because the schema declares no default for them, while Configure prefills them from the same selection. The
  palette header now says so explicitly; changing it would alter the dispatch of every command with an optional
  `track`/`clip`/`channel`/`target`, which is outside this finding.
- **The `Default: X` help line and the schema-default branch are dead product paths today**
  (`src/gui/CommandMetadata.cpp:458`, `src/gui/CommandForm.cpp:234`): no shipped command declares a default. The
  palette now reads the same key, so the three agree whenever a command starts to declare one.
