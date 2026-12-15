FALSE-POSITIVE

# Cluster new-p8-142: the XY list cannot expose an editable axis with no macro

No product code changed, and no committed test changed. The finding says `XySource::rowCount()` can
expose both XYZ rows while the Y macro id is empty. On this branch the X and Y combos of
`XyPadDialog` are filled from one macro array and cleared together only when that array is empty, so
`macroId(false)` is empty exactly when `macroId(true)` is empty. The X-only gate at
`src/gui/ItemListSurfaceSources.cpp:76` therefore yields either 2 rows (both axes set) or 0 rows
(neither set) — never an editable Y row with an empty macro. A scratch probe driven through the real
`XyPadDialog` and `itemlists::xyAxes()` in `XyPadPairTest` proved the invariant live at 0, 1 and 2
macros (`logs/test-1-probe.log`); the scratch diff is kept at `logs/scratch-experiment.diff` and was
reverted, so the branch carries no test change.

## Code evidence (file:line, current branch)

| Claim | Evidence |
| --- | --- |
| Both axis combos are members created empty, then `fillMacros()` runs in the constructor | `src/gui/XyPad.cpp:281-284` (`m_x`, `m_y`), `:309` (`fillMacros()`), `:310` (moved callback wired to `send`). |
| `fillMacros()` fills BOTH combos from the one macro array; neither has a 'none' entry | `src/gui/XyPad.cpp:357-362` — per macro, `m_x->addItem(name, "macro-%1")` and `m_y->addItem(name, "macro-%1")`. |
| When the array is non-empty both axes always get an index; Y defaults to the sole macro when only one exists | `src/gui/XyPad.cpp:363-376` (X fallback 0; Y fallback `macros.size() > 1 ? 1 : 0` at `:369` and `:373`). |
| When the array is empty both combos were cleared together and stay at `count()==0`/`currentIndex()==-1`, so both ids are empty | `src/gui/XyPad.cpp:355-356` (`m_x->clear(); m_y->clear();`), `:363` (`if (!macros.isEmpty())` skips re-selection), `macroId` at `:337-340` is `currentData().toString()` (empty at index -1). |
| The reported code pattern is present but keyed to the invariant, not to an independent Y state | `src/gui/ItemListSurfaceSources.cpp:76` — `rowCount()` returns `!m_pad->macroId(false).isEmpty() ? 2 : 0`; `:77` `rowId`, `:79-83` `value`, `:85-89` `text`, `:91-95` `setValue` all hardcode row 0 = X and row 1 = Y. With both ids empty the count is 0, so no row is reachable. |
| The listener re-runs `fillMacros()` on every rack macro-list change, and pre-adjusts combo data before the refill | `src/gui/XyPad.cpp:319-329` — the listener updates item data for indices at/after the change, then calls `fillMacros()`; no transient state is observable because the listener runs synchronously in the mutator. |
| The source is constructed only over an already-constructed open `XyPadDialog` | `src/gui/ControlCommandsAccessibleEditing.cpp:129-133` — `surfaceFor("xy")` finds the open pad via `openOne<gui::XyPadDialog>()` and constructs `xyAxes(pad, parent)`; the pad's constructor already called `fillMacros()` at `src/gui/XyPad.cpp:309`. |
| Even if an empty id were sent, `rack.macro_set` refuses it before any write or undo step | `src/core/ControlCommandsRackMacros.cpp:470-472` — `const int macro = resolveMacroIndex(rack, args.value("macro").toString(), &error); if (macro < 0) { return error; }`; the value write is at `:485` and the undo step only after a successful resolve at `:490-493`. |
| Both-axes-same-macro case (one macro) shows both rows and edits through each row's own macro id | `src/gui/XyPad.cpp:80-88` — `padCall()` sends `rack.macro_set` for X alone when `x == y`; the list path edits `macroId(row == 1)` per row (`src/gui/ItemListSurfaceSources.cpp:94-95`), so both rows stay non-empty and equal in the one-macro case. |
| `XyPadDialog::send()` reads both combo ids and goes through `padCall()` | `src/gui/XyPad.cpp:403-411` — reads `m_x`/`m_y` current data at `:405-406`; an empty-axis concept, if ever added to the pad, would need handling there too. Not added here: the state is unreachable. |

## The probe (scratch, reverted — positive control, not committed)

The probe `scratchXyAxesNeverExposeAnEmptyAxis` was added temporarily to
`tests/src/gui/XyPadPairTest.cpp` (plus `#include "ItemList.h"`), built and run. It drives the real
`XyPadDialog` on a fresh channel and the real `itemlists::xyAxes()` source:

1. Zero macros: `macroId(false).isEmpty() == macroId(true).isEmpty()`, both empty, `rowCount()==0`.
2. One macro (`rack.macro_add`): both ids are `"macro-0"`, `rowCount()==2`, and `setValue(1, 2, 25)`
   on the Y row writes 0.25 to macro-0 (the same macro both axes name).
3. Two macros: neither id empty, `rowCount()==2`.
4. An empty macro id sent to `rack.macro_set` is refused (`ok == false`) and the existing macro
   value is unchanged (0.25).

`logs/test-1-probe.log`:

```
PASS   : XyPadPairTest::scratchXyAxesNeverExposeAnEmptyAxis()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 537ms
```

The probe is green with **no product change at all**, which is why this is a not-real verdict rather
than a fix: the test a regression would need (assert `rowCount()==1` when X is set and Y is empty)
cannot be written against reachable UI state, because the precondition `!macroId(false).isEmpty() &&
macroId(true).isEmpty()` is false in every state `fillMacros()` produces. The scratch diff is kept at
`logs/scratch-experiment.diff` (47 lines) and was reverted with `git restore`; the committed suite was
re-run green on the restored tree (`logs/test-2-clean.log`, EXIT=0).

No `src/gui` product file changed, so the GUI screenshot/harness requirement for a GUI change does not
apply: the proof manifest asks for a screenshot under a `src/gui` change, and no file under `src/gui`
changed. The probe drives the same entry point the finding names (`itemlists::xyAxes()` over a live
`XyPadDialog`) inside the unit test, which is the driven interaction for this entry point.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-142.r1/logs`.

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target XyPadPairTest -j4` (with the scratch probe) | 0 | `build-1.log` |
| `./XyPadPairTest scratchXyAxesNeverExposeAnEmptyAxis` (from `build/tests`) | 0 | `test-1-probe.log` (`PASS ... scratchXyAxesNeverExposeAnEmptyAxis()`, `Totals: 3 passed, 0 failed`) |
| `git diff -- tests/src/gui/XyPadPairTest.cpp > .../logs/scratch-experiment.diff` | 0 | `scratch-experiment.diff` (47 lines) |
| `git restore tests/src/gui/XyPadPairTest.cpp` (then `git status --short` empty) | 0 | — (verified by the restore command's own output) |
| `cmake --build build --target XyPadPairTest -j4` (restored tree) | 0 | `build-2-clean.log` |
| `ctest -R '^XyPadPairTest$' --output-on-failure` (from `build/tests`, restored tree) | 0 | `test-2-clean.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-142` | 0 (`RESULT: PASS`, 8/8 gates) | `feature-check.log` |
| `python3 .../qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-142 new-p8-142` (first run, report uncommitted — its FAILs are the uncommitted report / dirty tree, cleared by committing) | 1 | `submit-check.log` |
| the same `submit_check.py` on the committed tree | 0 | `submit-check-final.log` |

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   There is no product change and no committed regression test: the verdict is FALSE-POSITIVE, so there
   is nothing to revert. The inverse check is the evidence: the probe that drives the finding's scenario
   through the real pad and the real `xyAxes()` source is **green with no product change**
   (`logs/test-1-probe.log`, EXIT=0) — `rowCount()` is 0 with zero macros and 2 with one or two, and
   both axes are set together in every state. The committed suite on the restored tree is green too
   (`logs/test-2-clean.log`, EXIT=0). A red/green pair cannot exist for an unreachable precondition;
   forcing the Y combo to index -1 via `findChildren<QComboBox*>()` (the pattern at
   `tests/src/gui/XyPadPairTest.cpp:565-569`) would test a state the UI never produces, which is why
   no such test is committed.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses)."** The probe's seam is the command surface itself: it drives `rack.macro_add` /
   `rack.macro_set` through `ControlRegistry::invoke` and reads the real `XyPadDialog` combos and the
   real `itemlists::xyAxes()` source synchronously, in call order. No `QTest::qWait`, no timers, no
   sleeps, no second thread; macro values are set explicitly (25 %) and read back exactly (0.25).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent."** Nothing in the product changed. The siblings were checked for the same
   question and all read both combo ids through the same invariant: `padCall()` when `x == y`
   (`src/gui/XyPad.cpp:80-88`), `XyPadDialog::send()` (`src/gui/XyPad.cpp:403-411`), `syncPoint()`
   (`src/gui/XyPad.cpp:383-401`), and the list source's `rowId`/`value`/`text`/`setValue`
   (`src/gui/ItemListSurfaceSources.cpp:77-95`). No sibling can present an axis that `fillMacros()`
   did not set, and `rowCount()` at `:76` matches the invariant (both empty together, or both set).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** No product file, test file or
   data file changed: `git status --short` is empty once this report is committed, and the only path
   in the commit is `docs/qwen-fixes-2026-10/cluster-new-p8-142.md`. Nothing can load differently.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** The code-evidence table above is this answer; the load-bearing lines are
   `src/gui/XyPad.cpp:357-376` (`fillMacros()` fills both combos from one array and only re-selects
   when non-empty), `src/gui/XyPad.cpp:355-356` (both combos cleared together when empty), and
   `src/gui/ItemListSurfaceSources.cpp:76` (`rowCount()` gates on X, which is empty iff Y is empty).
   Defensively, `src/core/ControlCommandsRackMacros.cpp:470-472` refuses an empty macro id before any
   write, so even a hypothetically forced state writes nothing and records no undo step.

## Other findings

- None beyond the finding itself. Note for completeness: a hardening change (filtering an empty axis
  out of `rowCount()` plus a row-to-axis remap in `rowId`/`value`/`text`/`setValue`) would be needed
  only if a future pad change ever lets an axis be empty independently (for example a 'none' choice in
  the combos). No such choice exists today (`src/gui/XyPad.cpp:357-362` adds only real macros), and
  `XyPadDialog::send()` at `:403-411` would need the same treatment. Not done here: the state is
  unreachable through the pad UI, and the brief requires the smallest correct change.
