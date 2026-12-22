FALSE-POSITIVE

# new-p17-40 - Accessibility hit targets do not follow mode changes

## Verdict
FALSE-POSITIVE (scout verdict verified on this branch). Accessible mode is
intentionally process-lifetime state captured once at startup; it is not
live-toggleable. `window.appearance` writes the preference for the next start,
where every widget is recreated and Polish applies the target. Within one
process `tokens::accessibleMode()` never changes, so the Polish-only,
grow-only sizing in `ControlCues` cannot go stale, and there is no mode change
to restore from when it is later disabled - disabling also applies from the
next start. No product code changed.

## Evidence (verified in this worktree, branch bugs/qwen-new-p17-40)
- `include/Appearance.h:101-105` - the contract: "each one - the zoom, the
  palette, accessible mode ... is read when the interface starts and applies
  from the next start (a live switch would leave controls that cached the old
  colours mixed with new ones)".
- `include/Appearance.h:56-58` - only the workspace "applies AT ONCE... The
  others apply from the next start"; `:112-114` documents `startedWith()` as
  "captured the first time anything asks ... and unchanged after".
- `src/core/Appearance.cpp:194-198` - `startedWith()` is
  `static const Options started = options(); // read once, like the palette`.
- `src/core/Appearance.cpp:187-192` - `applyTiming()` returns
  `{applies: next_start, restart_required: true}`.
- `src/core/Appearance.cpp:154-171` - `setOptions()` writes `ui/density` to
  config and calls `notifyWorkspaceListeners()` only when the workspace
  changed; it never touches `startedWith()` or any accessible listener.
- `src/gui/shell/DesignTokens.cpp:245-249` - `accessibleMode()` is
  `static const bool on = appearance::startedWith().accessible; // read once`;
  there is no setter, so the value cannot change in-process.
- `src/gui/shell/DesignTokens.cpp:202-208` - `palette()` is likewise a
  function-local static from `startedWith()`, `:449-453` builds the stylesheet
  from `accessibleMode()`/palette once per call site - a live accessible switch
  would break palette/stylesheet consistency too.
- `src/gui/widgets/ControlCues.cpp:79-85,190-198` - `CueFilter::eventFilter`
  handles only `QEvent::Polish`/`ToolTip`; `prepare()` calls `applyTarget()` on
  Polish; `:178-188` `applyTarget()` early-outs on `!tokens::accessibleMode()`
  and otherwise only grows via `std::max(...)` per side, storing no original
  constraint. With a process-frozen mode the grow-only max is correct: at next
  start widgets are recreated fresh, so there is no previously-enlarged
  constraint to restore.
- `src/gui/ControlCommandsHelp.cpp:121-135` - the sole runtime writer
  (`appearanceCommand`, `window.appearance`) calls `appearance::setOptions()`
  and, unless only the workspace changed, `noticeAppliesNextStart()`; undo/redo
  replay the same `setOptions` (one honest undo step, unchanged).
- Siblings checked, all frozen-mode consumers consistent with next-start (no
  live path to follow):
  - `src/gui/widgets/Knob.cpp:177-179` - `updateFixedSize()` uses
    `tokens::accessibleMode() ? tokens::targetSize() : 0`.
  - `src/gui/clips/ClipView.cpp:185,336` - fixed height / minimum width from
    `tokens::accessibleMode()` at construction/`updateSize`.
  - `src/gui/noteeditor/NoteCanvas.cpp:77,117,216` - `minimumTarget()` and
    row-height/spacing from `tokens::accessibleMode()`.
  - Contrast (the live path ControlCues deliberately does not use):
    `src/gui/shell/DesignTokens.cpp:262-266` `touchWorkspace()` reads
    `appearance::options()` each call, and `src/gui/SessionGridView.cpp:129-130`
    re-sizes via `addWorkspaceListener`/`applyTapTargets()` - the workspace is
    the one preference defined to apply at once (`include/Appearance.h:106-111`).
- `src/core/ControlCommandsSettingsPresets.cpp:108` - `ui/density` is the
  settings surface for the same preference; it is config, read at startup.

## Tests run (existing cover, executed here)
Build (test binaries were not built yet in this tree; the first ctest run was
"Not Run" - EXIT=8 in `test-1.log` - rebuilt, see `build-1.log`):
```
cmake --build build --target WorkspaceAccessTest KnobKeyboardTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R 'WorkspaceAccessTest|KnobKeyboardTest' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?
EXIT=0   (3/3 passed: WorkspaceAccessTest, KnobKeyboardTest, KnobAccessibleTargetSizingTest)
```
- `tests/src/gui/WorkspaceAccessTest.cpp:181-197`
  `everyThemeReplySaysWhenItApplies` asserts `applies=next_start`,
  `restart_required=true`, `restart_pending` flips only after a change and the
  drawn mode/notice is unchanged in-process.
- `tests/src/gui/WorkspaceAccessTest.cpp:273-287`
  `accessibleModeIsAnAppearanceField` asserts `window.appearance
  accessible=true` flips `appearance::options().accessible` (the saved
  preference) while the drawn palette still follows the chosen one in-process;
  undo restores the preference in one step.
- `tests/src/gui/KnobKeyboardTest.cpp:1111-1160`
  `accessibleTargetSurvivesKnobSizingReset` (fresh process with
  `ZENE_TEST_ACCESSIBLE=1` via `KnobAccessibleTargetSizingTest`,
  `tests/CMakeLists.txt:5043-5045`; config written in `initTestCase`,
  `KnobKeyboardTest.cpp:251-261` before tokens capture the startup appearance)
  asserts a polished, layout-held knob reaches `>= tokens::targetSize()` (44)
  and keeps it across fixed-size resets - i.e. at next start, where widgets are
  recreated, Polish does apply the accessible target. That is the exact
  behaviour the finding claims is missing; it is covered and passing.

No new regression test was added: for a FALSE-POSITIVE verdict the procedure's
RED/GREEN step does not apply (there is no product change to revert), and a
deterministic in-process test of the alleged bug is impossible by design - the
mode is a function-local static with no seam, and the correct live behaviour
("unchanged in this run, `next_start`/`restart_pending` reported, 44px only in a
fresh accessible process") is exactly what the existing tests above assert.
Adding a test that merely re-asserts the contract would prove nothing about
ControlCues.

## Commands and exit codes
- `cmake --build build --target WorkspaceAccessTest KnobKeyboardTest -j4` ->
  `.../logs/build-1.log`, EXIT=0
- `ctest -R 'WorkspaceAccessTest|KnobKeyboardTest'` (first run, binaries absent)
  -> `.../logs/test-1.log`, EXIT=8 (Not Run - missing executables, not a test
  failure)
- `ctest -R 'WorkspaceAccessTest|KnobKeyboardTest'` (after build) ->
  `.../logs/test-2.log`, EXIT=0, 3/3 passed
- `python3 .../feature_check.py <worktree>` -> `.../logs/feature-check-1.log`,
  EXIT=0, RESULT: PASS (0 changed files before this report)

## Self-check
- The regression test FAILS with your product change reverted and PASSES with
  it (exit codes). - N/A: verdict FALSE-POSITIVE, zero product change (no file
  under src/ or include/ touched). The reverse-patch RED proof has nothing to
  revert. Behavioural cover instead: `WorkspaceAccessTest` +
  `KnobAccessibleTargetSizingTest` pass (EXIT=0, `test-2.log`); if a live
  accessible mode were (incorrectly) introduced into `ControlCues` only, these
  tests would still pass because the palette/stylesheet/Knob/ClipView/NoteCanvas
  consumers would contradict it - that incoherence is the evidence.
- The test is deterministic: no wall-clock timing, sleeps or races (name the
  seam or injected values it uses). - The cited tests are deterministic:
  `KnobAccessibleTargetSizingTest` injects `ZENE_TEST_ACCESSIBLE=1` and writes
  `ui/density=accessible` in `initTestCase` before the static capture
  (`KnobKeyboardTest.cpp:251-261`); `WorkspaceAccessTest` drives
  `window.appearance` synchronously through the registry. No sleeps (only
  QtTest's `QTRY_VERIFY` polling for Polish delivery, already in the tree),
  no wall-clock, no race: the frozen static is the seam.
- The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent. - No fix; every sibling named in
  the finding/scout brief was read and is consistent with next-start semantics:
  `Knob::updateFixedSize` (`src/gui/widgets/Knob.cpp:177-179`), `ClipView`
  (`src/gui/clips/ClipView.cpp:185,336`), `NoteCanvas`
  (`src/gui/noteeditor/NoteCanvas.cpp:77,117,216`), `palette()` and
  `applicationStyleSheet()` (`src/gui/shell/DesignTokens.cpp:202-208,449-453`),
  and the live contrast `touchWorkspace()`/SessionGrid behaviour
  (`DesignTokens.cpp:262-266`, `SessionGridView.cpp:129-130`). A ControlCues-only
  listener would leave all of them stale and is explicitly not done.
- No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately
  exceed it. - No code, config-format, saved-data or limit change of any kind.
  `git status` was clean before this report (verified in-session); the only
  change in this commit is this report file.
- If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
  the intended contract that shows it. - FALSE-POSITIVE: intended contract
  `include/Appearance.h:101-105` (next-start, with the stated reason) and
  `:112-114`; implementation `src/core/Appearance.cpp:194-198` (read once),
  `src/gui/shell/DesignTokens.cpp:245-249` (no setter), and
  `src/gui/widgets/ControlCues.cpp:178-188` (grow-only max is sound when the
  mode is process-frozen and widgets are recreated at next start). Supporting
  runtime behaviour: `src/gui/ControlCommandsHelp.cpp:129-132` (setOptions +
  notice unless workspace-only change) and
  `src/core/Appearance.cpp:187-192` (`next_start`/`restart_required: true`).

## Other findings
None. (The grow-only `std::max` in `applyTarget` would only become a defect if
accessible mode were ever redesigned to be live; that redesign would first need
a live value source, per-widget original-constraint storage, and a consistent
update of the palette, stylesheet, Knob, ClipView and NoteCanvas consumers -
out of scope for this finding, noted here only as the condition under which
this verdict should be revisited.)
