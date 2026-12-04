FALSE-POSITIVE

new-p23-174: FALSE-POSITIVE

# Cluster new-p23-174: "an unknown mixer filter clears the combo box selection"

## Verdict

The code the finding points at is real: `MixerModeBar::refresh` looks the filter up with `findData()` and
sets `currentIndex(row)` with no `row >= 0` check, and `QComboBox::setCurrentIndex(-1)` does clear the
selection. But the condition the finding needs ("`options.filter` is not one of the six known filters")
cannot be produced anywhere in the product. `window.mixer_view`'s `filter` argument is an
`enumProperty(filterNames())`, and the registry refuses anything outside that set before the handler runs;
`merge()` refuses it a second time; and the only writer of the options (`setOptions`) is reached only past
both checks. The saved configuration goes through the same `merge()`. So `findData()` only ever sees a
value it has a row for, and the `setCurrentIndex(-1)` branch is dead code. No product file was changed.

## Evidence (file:line, read this session)

1. `src/gui/MixerModeBar.cpp:298-303` - the reported block:
   `const int row = m_filter->findData(options.filter); if (row != m_filter->currentIndex()) { ... m_filter->setCurrentIndex(row); }`.
   Its neighbours guard their lookups (`:296` `view != nullptr`, `:297` `density != nullptr`).
2. The combo is filled from the list it is looked up in: `src/gui/MixerModeBar.cpp:114-115` adds six
   captions with `mixerviewoptions::filterNames().at(i)` as the data, and `filterNames()` has exactly
   those six names (`src/gui/MixerViewOptions.cpp:175-180`).
3. Entry path, layer one: `src/gui/ControlCommandsMixerView.cpp:520` declares
   `{QStringLiteral("filter"), enumProperty(gui::mixerviewoptions::filterNames())}`.
   `ControlRegistry::dispatch` validates the arguments against the schema before calling the handler and
   answers `invalid_args` (`src/core/ControlRegistry.cpp:255-259`). `enumProperty` is
   `{"type":"string","enum":[the six names]}` (`src/core/ControlVocabulary.cpp:122-128`,
   `include/ControlVocabulary.h:75-81`).
4. Entry path, layer two: `src/gui/ControlCommandsMixerView.cpp:287` refuses the call when
   `mixerviewoptions::merge` fails, and `merge` reads the filter through
   `pick(args, "filter", filterNames(), ...)` (`src/gui/MixerViewOptions.cpp:294`), which sets an error
   for any name outside `filterNames()` (`src/gui/MixerViewOptions.cpp:72-79`).
5. Single writer: `setOptions` stores an `Options` verbatim (`src/gui/MixerViewOptions.cpp:231-237`) and
   its only caller in the tree is `src/gui/ControlCommandsMixerView.cpp:266`, which runs only after 3 and
   4 (`:285-288`).
6. Saved configuration: `options()` assigns the parsed object only when `merge` succeeds
   (`src/gui/MixerViewOptions.cpp:218-229`), so an unknown name in `ui/mixerview` is dropped and the
   struct default stays (`include/MixerViewOptions.h:80`: `QString filter = QStringLiteral("all");`).
7. The contract is already shipped as a control test: `tests/control-mixing-routing.py:79-80`
   ("an unknown filter is refused, typed", `invalid_args`).

## Why not a hardening fix

Every other `findData()` then `setCurrentIndex()` in `src/gui` guards the -1 row
(`src/gui/CommandFormFields.cpp:497-499`, `src/gui/ExportQualityControls.cpp:62`,
`src/gui/CrossfadeEditorDialog.cpp:81`, `src/gui/BrowserSearchView.cpp:419-424`). The missing guard in the
mode bar is a latent inconsistency, not an observable defect: it could only bite if a filter name were
added to `filterNames()` without its caption row. That is exactly what the guard test added below now
catches, so the invariant is protected without changing product behaviour for a state the API cannot
produce.

## Test matrix (step 3)

| path | coverage |
| normal | every name in `filterNames()` is set through `window.mixer_view`, then `MixerView::syncWithMixer` (the production refresh, `src/gui/MixerView.cpp:563-596` -> `MixerModeBar.cpp:295`) must leave the combo showing that name's row |
| failure | `{"filter": "everything"}` must be refused `invalid_args` and leave `options().filter` and the combo as they were |
| exhaustion | the combo has exactly `filterNames().size()` rows, so no accepted name is unrepresentable |
| reconfiguration | all six filters are applied in turn (strips re-lay through the generation counter) and the case restores `all` before it ends |
| audio thread | no product change; `MixerModeBar::refresh` runs on the UI thread from the mixer's sync |
| platform | QtTest only, no new includes, no Qt-6-only API |

The regression target exists: `MixerModesTest` (CTest test 529, `tests/src/gui/MixerModesTest.cpp`), with
`MixerModeBar::filterBox()` (`include/MixerModeBar.h:69`) and `MixerModeBar::refresh()`
(`include/MixerModeBar.h:64`) public.

## Commands and exit codes (from this session's logs)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-174.r1/logs/`. Builds ran with cwd
`<worktree>/build`, ctest with cwd `<worktree>/build/tests`.

| # | command | log | EXIT |
| 1 | `cmake --build . --target MixerModesTest -j4` | `01-build-baseline.log` | 0 |
| 2 | `ctest -R '^MixerModesTest$' --output-on-failure` before that build | `02-test-baseline.log` (overwritten) | 8 - `Unable to find executable ... MixerModesTest`, `Not Run`: the target was not built yet |
| 3 | same `ctest -R '^MixerModesTest$' --output-on-failure` after the build | `02-test-baseline.log` | 0 - `1/1 Test #529: MixerModesTest ... Passed` (baseline, untouched sources) |
| 4 | `cmake --build . --target MixerModesTest -j4` (with the new case) | `03-build-guard.log` | 0 |
| 5 | `ctest -R '^MixerModesTest$' --output-on-failure` | `04-test-guard.log` | 0 - 1/1 passed |
| 6 | `./MixerModesTest -functions` | `05-test-functions.log` | 0 - `everyFilterNameHasItsRowAndNoUnknownOneIsAccepted()` is registered |
| 7 | `./MixerModesTest everyFilterNameHasItsRowAndNoUnknownOneIsAccepted` | `06-test-guard-single.log` | 0 - `PASS : MixerModesTest::everyFilterNameHasItsRowAndNoUnknownOneIsAccepted()`, `3 passed, 0 failed, 0 skipped` |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `07-gates.log` | 0 - `RESULT: PASS` (complexity and file-length: "no new item in your files") |
| 9 | scratch: a seventh name `"scratch7"` added to `filterNames()` (`src/gui/MixerViewOptions.cpp:177-178`), `cmake --build . --target MixerModesTest -j4` | `10-build-scratch7.log` | 0 |
| 10 | `./MixerModesTest everyFilterNameHasItsRowAndNoUnknownOneIsAccepted` with that scratch name | `11-test-scratch7.log` | 1 - `FAIL!  : ... Compared values are not the same`, `Totals: 2 passed, 1 failed` |
| 11 | scratch reverted (`cp` back from the saved copy; `git status --porcelain` empty, `sha256sum` matches the committed file), `cmake --build . --target MixerModesTest -j4` | `12-build-restored.log` | 0 |
| 12 | `./MixerModesTest everyFilterNameHasItsRowAndNoUnknownOneIsAccepted` | `13-test-restored.log` | 0 - `PASS`, `3 passed, 0 failed, 0 skipped` |
| 13 | `ctest -R '^MixerModesTest$' --output-on-failure` | `14-test-family-restored.log` | 0 - 1/1 passed |

Step 4b (revert the product change, rebuild, the test must fail) does not apply: there is no product
change to revert, so there is no RED/GREEN pair. The new case is a guard/characterization test that pins
the invariant which makes the -1 row unreachable; it passes on the untouched product (row 3 above is the
same suite before the case was added, EXIT=0).

Rows 9-13 are the scratch experiment that shows the guard is not vacuous: with a seventh name in
`filterNames()` and no caption row for it, the case fails (row 10, EXIT=1); with the file restored byte
for byte (`sha256 2fc699e1da444698ac5c3afd0e9a92f769ec63d4ebfcfe5001f1b09583efb534`, the committed one)
it passes again (rows 12-13). That is also the demonstration that the reported `setCurrentIndex(-1)` is
reachable only by breaking the two-layer invariant in product code, which is the situation the guard now
watches; the working tree was left clean (`git status --porcelain` empty after row 11).

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it."** No product change
  was made (verdict FALSE-POSITIVE), so there is nothing to revert and no fix-RED run exists: the case
  passes on the untouched product (EXIT=0, log `06-test-guard-single.log`), and the whole suite was green
  before and after the addition (`02-test-baseline.log`, `04-test-guard.log`, both EXIT=0). That the case
  is not vacuous is shown separately (rows 9-13): breaking the invariant with a scratch seventh filter
  name makes it fail (EXIT=1, `11-test-scratch7.log`), and restoring the file byte for byte makes it pass
  again (EXIT=0, `13-test-restored.log`, `14-test-family-restored.log`). The scratch edit was reverted and
  is not part of the commit; `git status --porcelain` is empty.
- **"The test is deterministic."** No wall-clock timing, sleeps or races. It uses the existing seams: the
  registry's `invoke` (`run()`), `MixerView::syncWithMixer()` called directly (the same helper the file's
  other cases use), and `mixerviewoptions::options()` as the injected state. Every value is an injected
  string from `filterNames()`.
- **"The fix is at the cause and complete: every caller and sibling checked."** There is no fix. The
  callers/siblings were checked and are consistent: every other `findData()` -> `setCurrentIndex()` in
  `src/gui` guards -1 (`CommandFormFields.cpp:497-499`, `ExportQualityControls.cpp:62`,
  `CrossfadeEditorDialog.cpp:81`, `BrowserSearchView.cpp:419-424`); the same function's view and density
  reflections guard their lookups (`MixerModeBar.cpp:296-297`); and the accepted values are produced only
  by `filterNames()` (schema `ControlCommandsMixerView.cpp:520`, `merge` `MixerViewOptions.cpp:294`,
  default `MixerViewOptions.h:80`).
- **"No collateral damage."** Nothing in `src/`, `include/` or `plugins/` changed; the diff is one test
  case. Old configurations load exactly as before (`options()`'s all-or-nothing `merge` is untouched), and
  the new case restores `filter` to `all` so the cases after it start from the same state.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it."** See Evidence 3-7: the schema at `ControlCommandsMixerView.cpp:520` plus
  `ControlRegistry.cpp:255-259`, the second check at `ControlCommandsMixerView.cpp:287` with
  `MixerViewOptions.cpp:294`/`:72-79`, the single writer at `ControlCommandsMixerView.cpp:266`, the load
  path at `MixerViewOptions.cpp:218-229`, and the shipped contract test `tests/control-mixing-routing.py:79-80`.
- **GUI proof.** No `src/gui` product file changed, so no GUI entry point changed and no screenshot is
  claimed. The added test does drive the real widget (the Show combo through `MixerModeBar::filterBox()`
  and the production refresh) rather than calling the model directly.
- **Registration.** No product file was added (`tests/fork-sources.txt` unchanged), no inherited file was
  modified (`tests/upstream-modifications.txt` unchanged), and `tests/src/gui/MixerModesTest.cpp` already
  exists and is registered. Gates: `07-gates.log`, `RESULT: PASS`, EXIT=0.

## Other findings

- `MixerModeBar::refresh` is the only unguarded `findData()` -> `setCurrentIndex()` left in `src/gui`; if a
  filter is ever added to `filterNames()` without its caption row, the bar will silently lose its
  selection. The added case fails in that situation, which is the protection this cluster needs until the
  guard is worth adding for its own sake.
- `mixerviewoptions::setOptions` is exported and stores an `Options` without validating its names; today it
  has a single caller that validates first, so this is a contract note, not a defect in behaviour.
