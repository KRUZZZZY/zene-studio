ALREADY-FIXED

# Cluster gui-1202-menu-navigate-fit-selection — "Port: Fit Selection hides its empty-selection refusal in a visible agent session"

## Verdict: ALREADY-FIXED on this branch — the notice gate is the gui-1201 fix, and this unit pins the Fit Selection entry with a regression test

The command side was never wrong: with nothing selected, Navigate > Fit Selection
(`src/gui/MenuBarExtras.cpp:81`, `arrangement.zoom {fit: selection}`) refuses with a typed
`ControlErrorKind::Refused` and the message `nothing to fit: the selection is empty`
(`src/gui/ControlCommandsArrangerView.cpp:101-103` and `:195-198`). The notice was hidden by one gate, in
`CommandRun::announce`: it returned before creating its `TextFloat` whenever
`ControlRegistry::instance()->isHeadless()` was true, and `isHeadless()` is true for **every** agent
instance (`m_headless = isUnattendedRun()`, `src/core/ControlRegistry.cpp:124`), including the patrol's
`--control-socket` run that has a visible window.

That gate is the defect cluster `gui-1201-menu-navigate-zoom-back` fixed, and the fix is on this branch:

- `src/gui/CommandRun.cpp:108-117` now reads
  `if (!ControlRegistry::instance()->isDisplayAvailable() || getGUI() == nullptr || (result.ok && !call.showResult))`
  (`:114`), while `logHeadlessRefusal` (`:59-65`) still writes the agent's `qWarning`.
- `isDisplayAvailable()` is `m_displayAvailable = hasDisplay()` (`src/core/ControlRegistry.cpp:125`), the
  display question alone (`include/ControlRegistry.h:180-183`), which stays true in an agent instance on a
  real display — exactly the finding's session.
- `git merge-base --is-ancestor 0a5665552e HEAD` → EXIT=0: commit `0a5665552e` ("fix(cluster
  gui-1201-menu-navigate-zoom-back): float a menu command's refusal notice when a display can show it, so
  Navigate > Zoom Back says why it refused in an agent run with a visible window; regression in
  ArrangerZoomBoundTest") is in this branch's history. `src/gui/CommandRun.cpp` sha256
  `b487cabee8a0ba7ab641f48565572676410469587e6897713859b4e70e2375ef` is the fixed file, unchanged by this
  unit.

`announce()` is the one place a menu command's result becomes a float: `runCommand`
(`src/gui/CommandRun.cpp:140-142`) calls `invoke` then `announce`, and every Navigate entry — Fit Selection
included — is built by `addCommandAction` (`:152-161`), whose lambda calls `runCommand`
(`src/gui/MenuBarExtras.cpp:69-100`). So the gui-1201 rule covers this finding's entry with no second
change; `ControlRegistry::invoke` hands the refusal through unchanged
(`src/core/ControlRegistry.cpp:238,240-298`).

This is the decision `docs/qwen-fixes-2026-10/cluster-gui-1114-menu-navigate-fit-selection.md:145-150`
deferred ("a separate cross-cutting decision … not this finding"), made by gui-1201. The command's own
behaviour (typed refusal, zoom untouched) is unchanged by that fix and by this unit.

## What this unit changes

No product file. One regression case, in the existing test file for the zoom command family, so the Fit
Selection entry can never silently go back to hiding its refusal:

- `tests/src/gui/ArrangerZoomBoundTest.cpp:225-235`
  `fitSelectionWithNothingSelectedFloatsItsRefusalInAVisibleAgentRun()` — `AgentOnADisplay` (the same
  injected session gui-1201's cases use: `setHeadless(true)` + `setDisplayAvailable(true)`, `:119-136`),
  the real `Navigate > Fit Selection` `QAction::trigger()` through `triggerNavigate` (`:140-147`, which
  reads the `TextFloat` top-level windows through `floated()`, `:69-78`), and asserts the floated text
  contains `nothing to fit` **and** that the zoom model did not move (a refusal writes nothing).
- `tests/src/gui/ArrangerZoomBoundTest.cpp:107-115` `requireNothingSelected()` — asserts the precondition
  through the seam the command itself reads (`arrangerzoom::selectionSpan`,
  `src/gui/ArrangerZoom.cpp:115-125`), so a case that ran after a range or clip was selected fails loudly
  instead of testing a different state.

The normal-session path for the same entry is already guarded:
`tests/src/gui/GrooveMenuTest.cpp:334-350` triggers the same `Fit Selection` action in a person's session
and requires exactly one `TextFloat` inside the main window; it still passes (row 6 below).

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal (a person at a display) | `GrooveMenuTest::aMessageOverTheMainWindowLandsInsideIt` drives the same Navigate entry and requires the float | `tests/src/gui/GrooveMenuTest.cpp:334-350` |
| failure (the finding) | empty selection in a visible agent run must float `nothing to fit: the selection is empty` | `ArrangerZoomBoundTest.cpp:225` |
| exhaustion | the fresh arrangement has nothing to fit: `requireNothingSelected` asserts `selectionSpan` false rather than assuming it (`ArrangerZoom.cpp:84-96` leaves `begin=INT32_MAX, end=0`) | `ArrangerZoomBoundTest.cpp:110-115` |
| reconfiguration | `AgentOnADisplay` restores headless and display on every exit; the no-display sibling `aRefusalWithoutADisplayFloatsNothing` (`ArrangerZoomBoundTest.cpp:199-220`) still floats nothing | `ArrangerZoomBoundTest.cpp:119-136` |
| audio thread | nothing on this path runs there: it is GUI-thread menu code, and a refusal writes no model, no undo and no journal row | — |
| supported platforms | Qt Widgets `QAction`/`QMenu`/`QWidget` only, no Qt-6-only API, runs on the offscreen platform (the test ran there) | — |

## RED / GREEN proof

The product change this test guards is the already-committed gui-1201 hunk, so the proof reverses exactly
that hunk and nothing else (`logs/prefix-gate-CommandRun.patch`, generated with
`git show 0a5665552e -- src/gui/CommandRun.cpp`, reverse-applied with `git apply -R`):

| Step | Result |
| --- | --- |
| with the gate reversed, `ctest -R '^ArrangerZoomBoundTest$'` | **EXIT=8**, `FAIL! : …fitSelectionWithNothingSelectedFloatsItsRefusalInAVisibleAgentRun() 'shown.contains(QStringLiteral("nothing to fit"))' returned FALSE. (a visible agent run floated '')` at `ArrangerZoomBoundTest.cpp(233)`; the two gui-1201 cases fail the same way |
| with the gate restored, the same command | **EXIT=0**, 100 % passed |

`src/gui/CommandRun.cpp` was restored byte for byte (sha256 back to
`b487cabee8a0ba7ab641f48565572676410469587e6897713859b4e70e2375ef`) and `git status` shows only the test
file before the commit.

## Commands run in this session and their exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-menu-navigate-fit-selection-b02-e7d694fc07a6-port.r2/logs`.
Every number below is copied from those logs.

| # | Command (worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ArrangerZoomBoundTest` (with the new case, product unchanged) | 0 | `build-01-test-target.log` (`BUILD_EXIT=0`) |
| 2 | `cd build/tests && ./ArrangerZoomBoundTest fitSelectionWithNothingSelectedFloatsItsRefusalInAVisibleAgentRun` | 0 | `test-02-new-case-fixed-tree.log` (`CASE_EXIT=0`, `PASS`, with `arrangement.zoom refused: nothing to fit: the selection is empty` in the log) |
| 3 | `git show 0a5665552e -- src/gui/CommandRun.cpp > logs/prefix-gate-CommandRun.patch` | 0 | (patch, 26 lines) |
| 4 | `git apply -R --check logs/prefix-gate-CommandRun.patch` | 0 | — |
| 5 | `bash logs/red-green.sh` (steps 6-11 in one script) | 0 | `red-green-03.log` (`SCRIPT_EXIT=0`) |
| 6 | ↳ `git apply -R logs/prefix-gate-CommandRun.patch` (pre-fix gate in the tree) | 0 | `red-green-03.log` (`PATCH_REVERT_EXIT=0`) |
| 7 | ↳ `cmake --build build --target ArrangerZoomBoundTest` (pre-fix gate) | 0 | `red-green-03.log` (`REVERTED_BUILD_EXIT=0`) |
| 8 | ↳ `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` (pre-fix gate) | **8** | `red-green-03.log` (`REVERTED_CTEST_EXIT=8`, 3 failed) |
| 9 | ↳ `git apply logs/prefix-gate-CommandRun.patch` (fix restored) | 0 | `red-green-03.log` (`RESTORE_EXIT=0`) |
| 10 | ↳ `cmake --build build --target ArrangerZoomBoundTest` (restored) | 0 | `red-green-03.log` (`RESTORED_BUILD_EXIT=0`) |
| 11 | ↳ `cd build/tests && ctest -R '^ArrangerZoomBoundTest$' --output-on-failure` (restored) | 0 | `red-green-03.log` (`RESTORED_CTEST_EXIT=0`) |
| 12 | `cmake --build build --target zene GrooveMenuTest ArrangerTimelineTest` | 0 | `build-04-family-targets.log` (`BUILD_EXIT=0`) |
| 13 | `cd build/tests && ctest -R '^(ArrangerZoomBoundTest\|GrooveMenuTest\|ArrangerTimelineTest)$' --output-on-failure` | 0 (3/3) | `test-05-family.log` (`CTEST_EXIT=0`) |
| 14 | `cd build/tests && ./GrooveMenuTest aMessageOverTheMainWindowLandsInsideIt` (the normal-session Fit Selection slot) | 0 | `test-06-groove-fit-notice-slot.log` (`SLOT_EXIT=0`) |
| 15 | `python3 logs/gui-fit-selection.py build/zene tests logs` (first attempt: the notice rendered, but the second OCR assertion demanded the exact phrase and OCR read "selection s empty") | 1 | `gui-07-harness.log` (`GUI_EXIT=1`) |
| 16 | same, with the OCR check relaxed to the words `nothing to fit` / `selection` / `empty` | 0 | `gui-08-harness-pass.log` (`GUI_EXIT=0`) |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before this report existed; 1 changed file) | 0, every row PASS | `gates-02-feature-check-preliminary.log` (`FEATURE_CHECK_EXIT=0`) |
| 18 | `git merge-base --is-ancestor 0a5665552e HEAD` | 0 | (shown above) |

## GUI evidence: the real item, clicked in the finding's session

`logs/gui-fit-selection.py` starts `build/zene` with `--control-socket` on a private Xvnc display `:97`
(`QT_QPA_PLATFORM=xcb`) — an agent instance (nobody answers a dialog) with a visible window — and drives
the **menu item**, not the control command:

1. `window.screenshot {window: "main"}` before anything (`gui-fit-selection-before.png`);
2. a real XTEST left click on the menu bar's **Navigate** word (located by reading the product's own
   screenshot with tesseract); the screen grab `gui-fit-selection-menu-open.png` shows the open Navigate
   menu with **Fit Selection** in it (I opened it: Fit Song / Fit Loop / **Fit Selection** / Fit Tracks);
3. a real XTEST click on **Fit Selection**; after the menu closes the screen grab
   `gui-fit-selection-notice-screen.png` shows the notice *Zoom — nothing to fit: the selection is empty*
   at the lower left (I opened this image: the title bar "Zoom" and the line "nothing to fit: the
   selection is empty"), and the driver asserts the OCR letters contain `nothingtofit`, `selection` and
   `empty`;
4. `window.screenshot {window: "main"}` after the click (`gui-fit-selection-after.png`), then
   `control.quit`.

| Image | sha256 |
| --- | --- |
| `gui-fit-selection-before.png` | `824fb2e566c1bc3683be1ace7c1e1913c354c7b733ac21175d34b6a1cb376035` |
| `gui-fit-selection-menu-open.png` (Navigate open, Fit Selection entry) | `faf4818a8f830a860db356e4c85ba6c6d4165333ba92171d66a174d94bf39fbf` |
| `gui-fit-selection-notice-screen.png` (the refusal notice, the fix in use) | `0d4fff07aec788ccd43102749a77b5b80d4d7105e21bb34c9bcd0b58bc5de80e` |
| `gui-fit-selection-after.png` | `01677c370e0f83539cc6b4fd7a5c080ab96d8e542d12afbe441ed0f94b59c815` |

The first run (`gui-07-harness.log`) is kept: its image already showed the notice; only the phrase check
was too strict. The repeat is clean (`gui-08-harness-pass.log`, `GUI_EXIT=0`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** The
  product change is the gui-1201 gate already on the branch; reversing its `src/gui/CommandRun.cpp` hunk
  makes the new case fail: `REVERTED_CTEST_EXIT=8`, `FAIL! :
  ArrangerZoomBoundTest::fitSelectionWithNothingSelectedFloatsItsRefusalInAVisibleAgentRun()
  'shown.contains(QStringLiteral("nothing to fit"))' returned FALSE. (a visible agent run floated '')`
  (`red-green-03.log`); restored it passes: `RESTORED_CTEST_EXIT=0` (same log), and the case alone passed
  before the reversal too (`test-02-new-case-fixed-tree.log`, `CASE_EXIT=0`). The tree was restored to
  sha256 `b487cabee8…` and rebuilt (`RESTORED_BUILD_EXIT=0`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the real entry point:
  `QAction::trigger()` on the `Fit Selection` action `installNavigateMenu` built, and `announce()` creates
  the `TextFloat` before returning, so the case reads the floats synchronously after
  `QCoreApplication::processEvents()` — no `QTest::qWait`, no `QTRY_*`, no timers, no threads. The session
  is injected, not waited for: `setHeadless(true)` / `setDisplayAvailable(true)` via `AgentOnADisplay`, and
  the empty-selection precondition is asserted through `arrangerzoom::selectionSpan`. The only sleeps are
  in the external Python GUI driver, which is not a test.
- **The fix is at the cause and complete: every caller and sibling checked.** `announce()` has one caller
  (`runCommand`, `src/gui/CommandRun.cpp:141`); every menu entry reaches it through `addCommandAction`
  (`:152-161`/`addCommandChoices` `:163-190`) and `installNavigateMenu`
  (`src/gui/MenuBarExtras.cpp:65-100`). The siblings are the same command and the same walk: Fit Song and
  Fit Loop take the other `fitRange` branches and still succeed; the refusal path is shared by Zoom
  Back/Forward/Toggle, already covered by gui-1201's cases in the same file; `fit_tracks` is a different
  command and untouched. `ControlRegistry::invoke` returns the refusal unchanged
  (`src/core/ControlRegistry.cpp:238,240-298`). The flag setters and both flags are unchanged
  (`include/ControlRegistry.h:176-183`).
- **No collateral damage: old projects and saved data still load as before, and no limit or check was
  added.** No product file, save format, project file, undo record, command, schema or limit changed in
  this unit. The test adds a read-only assertion (`selectionSpan`) and triggers an existing menu action; a
  refused fit writes nothing, so the zoom model and the undo stack are untouched (asserted: `QCOMPARE`
  of the zoom value). The no-display path keeps floating nothing (`aRefusalWithoutADisplayFloatsNothing`,
  still PASS in `test-05-family.log`), and `HelpAccessTest`-style log-only behaviour is unchanged.
- **ALREADY-FIXED: the code (file:line) that shows it.** The hiding gate was
  `src/gui/CommandRun.cpp:114` with `isHeadless()`; it now asks `isDisplayAvailable()`
  (`src/core/ControlRegistry.cpp:125`, `include/ControlRegistry.h:180-183`), and the fix commit
  `0a5665552e` is an ancestor of HEAD (`git merge-base --is-ancestor` EXIT=0). The refusal it must show is
  `src/gui/ControlCommandsArrangerView.cpp:101-103,195-198`, reached from
  `src/gui/MenuBarExtras.cpp:81`; the real app floated it (`gui-fit-selection-notice-screen.png`,
  sha256 `0d4fff07…`).
- **Realtime, undo and commands.** The changed lines are a test file only. `announce()` is GUI-thread menu
  code; nothing here runs per audio period, allocates, locks, waits or logs on the audio thread. A refused
  fit records no undo step; no control command, schema or description was added or edited, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- **Registration and gates.** `tests/src/gui/ArrangerZoomBoundTest.cpp` is an existing file already in
  `tests/fork-sources.txt`; no file was added, so no list needed an edit. `feature_check.py`:
  fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS (`gates-02-feature-check-preliminary.log`, `FEATURE_CHECK_EXIT=0`;
  rerun after this report as `gates-09-feature-check-final.log`).
- **GUI entry point.** No `src/gui` file changed. The harness above still drives the real Navigate > Fit
  Selection item with XTEST in the finding's session and captures the notice (row 16, images and their
  sha256 above).
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1202-menu-navigate-fit-selection-b02-e7d694fc07a6-port` → `RESULT: PASS - submit`, `SUBMIT_EXIT=0`
  (`submit-11-check.log`): commits on the branch, working tree clean, report, tests added or changed and
  gates all PASS, no FAIL. The five ASK items are answered by the five bullets above.

## Files committed

- `tests/src/gui/ArrangerZoomBoundTest.cpp` (the regression case and its precondition helper)
- `docs/qwen-fixes-2026-10/cluster-gui-1202-menu-navigate-fit-selection-b02-e7d694fc07a6-port.md` (this report)

No product file: the defect's cause is already fixed on this branch by `0a5665552e`.

## Other findings

- The notice is titled **Zoom** (the command's name), not **Fit Selection** (the menu entry's). The refusal
  is readable, so it is outside this finding, but a title that names the entry the person clicked would be
  a separate, small UI change.
- `docs/qwen-fixes-2026-10/cluster-gui-1114-menu-navigate-fit-selection.md` closed this symptom as
  FALSE-POSITIVE (correctly, for the command) and named the notice suppression as a cross-cutting decision.
  With `0a5665552e` in the tree that decision is now real for every menu entry, including success notices
  (`showResult`), not only refusals.
