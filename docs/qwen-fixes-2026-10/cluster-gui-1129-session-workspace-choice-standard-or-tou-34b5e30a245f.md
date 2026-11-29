FIXED

# Cluster gui-1129-session-workspace-choice-standard-or-tou-34b5e30a245f: the Workspace submenu never marks the current choice

**Verdict: FIXED (REAL).** Project tools > Customise > Theme > Workspace built its two entries as
plain, never-checkable `QAction`s, so neither choice ever carried the tick - exactly as Luna observed.
The entries now carry the tick of the workspace in force, read from the same preference
`window.appearance` writes, refreshed each time the submenu opens and after an entry runs.

The layout not changing on the click is intended, not part of this bug: the Theme submenu's own
heading says "Changes apply at the next start" (`src/gui/WorkspaceMenus.cpp:188`), and `window.appearance`
answers `applies: next_start` (`src/core/Appearance.cpp:154-159`).

## Cause and evidence (file:line)

| Where | What it showed |
| --- | --- |
| `src/gui/CommandRun.cpp:149-166` before this commit (`addCommandChoices`, the finding's `:160`) | Each entry was `sub->addAction(text)` + `setProperty("controlCommand", id)` + a `triggered` connection. No `setCheckable`, no read of the value in force: nothing could ever be ticked. |
| `src/gui/WorkspaceMenus.cpp:189` before this commit | `choices(theme, "Workspace", "window.appearance", "workspace")` - the local `choices()` helper passed no way to know the current value, so the shared helper had nothing to mark. |
| `src/gui/ControlCommandsHelp.cpp:126` | `window.appearance` answers `appearance::toJson(appearance::options())`, i.e. the value in force is a plain read the menu could have asked for. |
| `src/core/Appearance.cpp:111-121` | `appearance::options()` reads `ui/workspace` from the config ("standard" when absent), which is the value a tick has to follow. |
| `src/gui/MenuBarExtras.cpp:44-49,161-175` | The house pattern for a submenu that marks its current choice (the announcements level): checkable actions, `aboutToShow` re-read. The choice helper did not follow it; it now does. |

## The fix

| File:line | Change |
| --- | --- |
| `include/CommandForm.h:166-173` | `addCommandChoices` takes an optional `std::function<QJsonValue()> current = {}`; with it the entries are checkable and the one holding that value is ticked. Opt-in, so the other callers are untouched. |
| `src/gui/CommandRun.cpp:67-74` | New file-local `markCurrentChoice`: ticks the entry whose value equals what the reader returns and unticks the rest. |
| `src/gui/CommandRun.cpp:158-187` | Entries carry their value in `setData(value)`, are checkable when a reader is given (`:172`), re-read the tick after running (`:178`, so a refused choice leaves the tick where the value in force is) and on `aboutToShow` (`:183`), plus once when built (`:184`). |
| `src/gui/WorkspaceMenus.cpp:78-81` | The local `choices()` helper forwards the optional reader. |
| `src/gui/WorkspaceMenus.cpp:189-202` | Palette, Workspace and Accessible Mode - the three entries of the one `window.appearance` command family in that submenu - read `appearance::options()` so each says what is in force. The Workspace entry is the reported one. |

No control command was added or changed (`tools/mcp-zene-control/zene_control/commands_snapshot.json` is
untouched), nothing runs on the audio thread (GUI menu code only), and the entry still runs
`window.appearance` through the registry, so the change is the same single undo step it was
(`src/gui/ControlCommandsHelp.cpp:120-125`).

## Regression test

`tests/src/gui/TouchWorkspaceTest.cpp:231-257` (`theWorkspaceSubmenuTicksTheChoiceInForce`), with the
helper `tests/src/gui/TouchWorkspaceTest.cpp:70-80` (`tickedTexts`). It builds the real menu with
`populateCustomiseExtras`, which is what Project tools installs, and:

1. asserts the submenu ticks "touch" while this process's config says touch (the submenu is built once,
   before any click - so this alone is the bug);
2. emits the submenu's own `aboutToShow` (the signal a reopened submenu emits) and asserts the tick again;
3. triggers the real "standard" `QAction` (the person's click) and asserts the preference changed and the
   tick moved on reopen;
4. runs `control.undo` and asserts the tick follows the preference back to touch - the tick reads the
   preference, not the last click.

No sleeps, no wall-clock waits: the seam is `QMetaObject::invokeMethod(submenu, "aboutToShow")`, the same
call `src/gui/CommandPalette.cpp:81` uses, plus an injected config (`ui/workspace=touch` in
`initTestCase`) and one undo.

## Test matrix (before editing; what the change has to hold)

| Path | How it is covered |
| --- | --- |
| Normal: a submenu built once shows the choice in force when opened | new test step 1-2; `src/gui/CommandRun.cpp:181-185` |
| Normal: choosing an entry moves the tick (same registered command, one undo step) | new test step 3; `control.undo` in `src/gui/ControlCommandsHelp.cpp:123` |
| Set elsewhere (undo / socket) while the menu exists | new test step 4 |
| Refusal: a refused choice must leave the tick where the value in force is | code path `src/gui/CommandRun.cpp:178`; reasoned only, not exercised here - every workspace entry is a valid enum value and the schema is validated before the handler (`src/core/ControlRegistry.cpp:251`), so the menu cannot make this command refuse. The sibling behaviour is the announcements menu's (`src/gui/MenuBarExtras.cpp:161-175`). |
| Exhaustion / reconfiguration: config with no `ui/workspace`, unknown value, palette switched | `src/core/Appearance.cpp:118-120` maps both to "standard", so the tick lands on "standard"; a config written before this preference therefore opens with a tick on the default. Not a new limit: nothing is rejected. |
| Callers that pass no reader keep plain entries (old projects, saved data, other menus) | `action->setCheckable(current != nullptr)` (`src/gui/CommandRun.cpp:172`); `CommandFormTest::choicesOfferEveryEnumValueAndOnOffForABoolean` (unchanged) still passes |
| Audio thread | no render/play code touched; the change is menu construction and `aboutToShow`, both UI thread |
| Platforms | Qt 5-safe API only (`QVariant::toJsonValue`, `QAction::setData`, `QMetaObject::invokeMethod`), no Qt-6-only call, no `windows.h` names, no `std::filesystem` |

## Callers and siblings of `addCommandChoices` (all 14 call sites checked)

| Call site | Command / key | Ticked now? |
| --- | --- | --- |
| `src/gui/WorkspaceMenus.cpp:189` | `window.appearance` / `palette` | yes |
| `src/gui/WorkspaceMenus.cpp:193` | `window.appearance` / `workspace` | yes - the reported entry |
| `src/gui/WorkspaceMenus.cpp:201` | `window.appearance` / `accessible` | yes |
| `src/gui/WorkspaceMenus.cpp:155` | `view.crosshair` / `enabled` | no (unchanged) |
| `src/gui/WorkspaceMenus.cpp:156` | `window.stay_on_top` / `enabled` | no (unchanged) |
| `src/gui/MenuBarExtras.cpp:104-110` (7 entries) | `arrangement.set_tool`, `arrangement.modes` x5, `arrangement.navigator` | no (unchanged) |
| `src/gui/LibraryCommandMenus.cpp:207,209,216` | `link.set_enabled`, `link.set_start_stop_sync`, `link.audio_set_enabled` | no (unchanged) |

The three entries wired are one command family (`window.appearance`) in one submenu, so the Theme submenu
is not half-fixed. The remaining eleven read three unrelated sources - the arranger's live tool/mode state,
the main window's `Qt::WindowStaysOnTopHint` flag, and the Ableton Link session - and making them tick is a
behaviour change the finding did not report ("change only the buggy behaviour"), so they are left exactly
as they were; the parameter is opt-in and their code is unchanged, which `LibraryMenusTest`,
`GrooveMenuTest`, `TouchLayoutTest` and `CommandFormTest` confirm below.

## Commands and their EXIT codes

All builds from the worktree root with `-j 4`; all ctest runs from `build/tests`. Log folder:
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-workspace-choice-standard-or-tou-34b5e30a245f.r1/logs`.

| Step | Exact command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target TouchWorkspaceTest -j 4 > .../build-1.log 2>&1; echo EXIT=$?` | 0 |
| RED run (no fix, new test) | `ctest -R '^TouchWorkspaceTest$' --output-on-failure > .../test-1-red.log 2>&1; echo EXIT=$?` | 8 |
| Fix build | `cmake --build build --target TouchWorkspaceTest -j 4 > .../build-2.log 2>&1` | 0 |
| GREEN run | `ctest -R '^TouchWorkspaceTest$' --output-on-failure > .../test-2-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target CommandFormTest TouchLayoutTest TrackGripContrastTest UpdateCheckHiddenTest GrooveMenuTest LibraryMenusTest -j 4 > .../build-3-family.log 2>&1` | 0 |
| Family run | `ctest -R 'TouchWorkspaceTest\|CommandFormTest\|TouchLayoutTest\|TrackGripContrastTest\|UpdateCheckHiddenTest\|GrooveMenuTest\|LibraryMenusTest' --output-on-failure > .../test-3-family.log 2>&1` | 0 (7/7) |
| 4b: save and reverse the product patch | `git diff -- include/CommandForm.h src/gui/CommandRun.cpp src/gui/WorkspaceMenus.cpp > .../fix.patch` then `git apply -R .../fix.patch` | 0, 0 |
| 4b: rebuild reversed | `cmake --build build --target TouchWorkspaceTest -j 4 > .../build-4-reversed.log 2>&1` | 0 |
| 4b: run reversed (must fail) | `ctest -R '^TouchWorkspaceTest$' --output-on-failure > .../test-4-reversed-red.log 2>&1` | 8 |
| 4b: restore | `git apply .../fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target TouchWorkspaceTest -j 4 > .../build-5-restored.log 2>&1` | 0 |
| 4b: run restored (must pass) | `ctest -R '^TouchWorkspaceTest$' --output-on-failure > .../test-5-restored-green.log 2>&1` | 0 |
| Product binary for the GUI harness | `cmake --build build --target zene -j 4 > .../build-6-zene.log 2>&1` | 0 |
| GUI harness (real binary, control socket) | `QT_QPA_PLATFORM=offscreen python3 .../harness-workspace.py <worktree>/build/zene .../shots > .../harness-1.log 2>&1` | 0 |
| Final rebuild + run of the committed test | `cmake --build build --target TouchWorkspaceTest -j 4 > .../build-8-final.log 2>&1`; `ctest -R '^TouchWorkspaceTest$' ... > .../test-7-final.log` | 0, 0 |
| Final family run | `ctest -R '<the seven above>' --output-on-failure > .../test-8-family-final.log 2>&1` | 0 (7/7) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` | 0 |

The RED output (`.../test-1-red.log`), and the same failure with the fix reversed
(`.../test-4-reversed-red.log`):

```text
PASS   : TouchWorkspaceTest::theMenuChoosesTheWorkspaceThroughTheCommand()
FAIL!  : TouchWorkspaceTest::theWorkspaceSubmenuTicksTheChoiceInForce() Compared lists have different sizes.
   Actual   (tickedTexts(workspace)) size: 0
   Expected (QStringList{QStringLiteral("touch")}) size: 1
   Loc: [../../tests/src/gui/TouchWorkspaceTest.cpp(240)]
Totals: 8 passed, 1 failed, 0 skipped, 0 blacklisted, 707ms
```

That is the reported bug in one line: reopening the submenu, neither entry is checked (0 ticked). The two
other tests in the file (`theMenuChoosesTheWorkspaceThroughTheCommand`, `theOldTouchDensityStillMeansAccessibleMode`)
pass throughout, so nothing else changed.

## GUI proof

- `window.screenshot` of the real binary driven over the control socket, through the same registered
  command the entry runs (`harness-workspace.py`): `shots/workspace-touch.png`,
  sha256 `b70855c01bdf94592dbe51310cb2171a603ca6f97bb0e43474de48067737cddf`, and `shots/workspace-standard.png`,
  the same hash - byte-identical because the workspace applies at the next start, which is the documented
  design (`src/gui/WorkspaceMenus.cpp:188`, `src/core/Appearance.cpp:154-159`), not a defect.
- `shots/workspace-submenu.png`, sha256 `e08ac9458d7454b2ed8c07f95786b6d51a421a265f0f522e1c0777334db6f8f2`:
  the real `Theme > Workspace` submenu as drawn (120 x 50), "standard" unticked and "touch" ticked, taken
  from `QMenu::grab()` of the submenu the regression test builds. The control socket has no command that
  opens a menu (`window.screenshot` renders a top-level window; no command pops a submenu), so this is the
  closest reachable rendering of the ticked submenu; the assertions themselves are the test above.
  It was captured with a one-off extra line in the test (`log: test-6-shot.log`, EXIT=0); that line is not
  committed, and the committed test's own green runs are `test-7-final.log` and `test-8-family-final.log`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (`build-4-reversed.log`), ctest EXIT=8
  (`test-4-reversed-red.log`, `Actual size: 0 / Expected size: 1`). Restored: `git apply fix.patch` EXIT=0,
  rebuild EXIT=0 (`build-5-restored.log`), ctest EXIT=0 (`test-5-restored-green.log`). The same green was
  re-run after the final rebuild (`test-7-final.log`, EXIT=0).
- **The test is deterministic.** No sleeps or wall-clock waits: the submenu's own `aboutToShow` signal is
  invoked directly (`TouchWorkspaceTest.cpp:241,249,255`), the config value is injected in `initTestCase`
  (`ui/workspace=touch`), and the only state change is one registry command plus one `control.undo`.
- **The fix is at the cause and complete.** The cause is the shared helper never reading the value in force
  (`src/gui/CommandRun.cpp:158-187`); it now can and the Theme submenu's three `window.appearance` choices use
  it. All 14 call sites are listed above; the eleven left alone keep their previous code and behaviour
  (opt-in parameter), and the four menu tests that build these menus pass in `test-8-family-final.log`.
- **No collateral damage.** Nothing was added to a limit or check: `addCommandChoices` still disables a
  submenu with no values, still omits a value-less enum, and callers without a reader get exactly the old
  plain actions. Old configs (no `ui/workspace`) read as "standard" (`src/core/Appearance.cpp:118-120`), so
  they open with the tick on "standard" - no project or saved data is read differently, and no save path
  changed. `CommandFormTest`, `TouchLayoutTest`, `TrackGripContrastTest`, `GrooveMenuTest`, `LibraryMenusTest`
  and `UpdateCheckHiddenTest` pass unchanged.
- **Undo and commands.** The entry still runs `window.appearance` through the registry: one `setOptions` and
  one `addUndoStep` per change (`src/gui/ControlCommandsHelp.cpp:120-125`), so one honest undo step, and the
  test proves it (`control.undo` returns the workspace to touch). No control command was added or removed,
  so `commands_snapshot.json` and the `ControlCommandsSnapshot` canary are untouched.
- **Audio thread.** No file under `src/core` transport, render, mixer or play-handle code is in the diff;
  `src/gui/CommandRun.cpp` and `src/gui/WorkspaceMenus.cpp` run on the UI thread (menu build and
  `aboutToShow`), and `appearance::options()` only reads `ConfigManager`.
- **Siblings.** The sibling of the changed helper's parameter is every other `addCommandChoices` call, all
  listed and all still compiling and behaving as before (see the table above and the passing menu tests).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The code that showed the
  defect before this commit is cited above (`src/gui/CommandRun.cpp:149-166`,
  `src/gui/WorkspaceMenus.cpp:189`), and the RED run (`test-1-red.log`, EXIT=8) is the same defect observed
  on this branch, not a regression in the test.

## Other findings (not fixed here)

- The control socket has no command that opens a menu, so "screenshot the open submenu" is not reachable
  from the agent surface. A read-only `window.screenshot` of a popup would need a way to open one first.
- `shots/workspace-touch.png` and `shots/workspace-standard.png` are byte-identical: expected, because the
  workspace (and palette, and zoom) applies at the next start. A person who expects the layout to change on
  the click is reading a heading that already says so (`src/gui/WorkspaceMenus.cpp:188`).
