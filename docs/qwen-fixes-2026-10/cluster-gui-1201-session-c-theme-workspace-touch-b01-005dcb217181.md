FALSE-POSITIVE

# Cluster gui-1201-session-c-theme-workspace-touch-b01-005dcb217181: the touch workspace applies at the next start, and its submenu already ticks the choice in force

The finding carries two claims. Each is answered here; neither leaves a defect to fix on this branch,
so this job changes no product file.

| Claim in the finding | Verdict | What decides it |
| --- | --- | --- |
| Choosing Touch must resize the mixer in the running session ("click an enabled control: no visible change") | **FALSE-POSITIVE** | The documented next-start contract (`include/Appearance.h:51-55`, `src/core/Appearance.cpp:154-159`), the submenu's own heading (`src/gui/WorkspaceMenus.cpp:188`), and the fact that the mixer is not a touch-workspace target at all (`src/gui/SessionGridView.cpp:88,126` are the only consumers) |
| "Neither Workspace choice had a visible current-selection tick. This persisted in the subsequent reopened menu." | **ALREADY-FIXED** | Commit `74105cbd47` on this branch (ancestor check EXIT=0, below), `src/gui/CommandRun.cpp:70-73,158-187`, `src/gui/WorkspaceMenus.cpp:192-194`, regression test `tests/src/gui/TouchWorkspaceTest.cpp:231` |

The second claim was the real defect Luna's sweep saw, and it was fixed on this branch before this job by
cluster `gui-1129-session-workspace-choice-standard-or-tou-34b5e30a245f`
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-workspace-choice-standard-or-tou-34b5e30a245f.md`).
This report proves that fix is present and that its regression test catches the defect, by reversing its
product hunks and re-running the test (RED) and restoring them (GREEN), because a claim of "already fixed"
without proof is sent back.

## Why the layout claim is not a defect

1. **The preference is documented, and reported, as applying from the next start.**
   `include/Appearance.h:51-55`: "'workspace' (0.5.0 L14, Q050-235): standard, or touch - the touch
   workspace holds the launcher's cells, scene buttons and stop buttons to at least touchTargetSide (44)
   Qt logical pixels at 100% zoom. [...] It is kept in ui/workspace and, like the rest, applies from the
   next start." `src/core/Appearance.cpp:154-159` is the reply every `window.appearance` call carries:
   `applies: next_start`, `restart_required: true`, `applies_note: "Saved. The interface keeps its current
   look until Zene Studio is restarted; the change applies from the next start."` The interface already
   asserts that contract elsewhere: `tests/src/gui/WorkspaceAccessTest.cpp:184` and
   `tests/control-touch-workspace.py:103` (`applies == "next_start"`).
2. **The menu says so, in the submenu the person is looking at.** `src/gui/WorkspaceMenus.cpp:188`
   (`theme->addSection(tr("Changes apply at the next start"))`) is the first line of Project tools >
   Customise > Theme, above Palette, Workspace and Accessible Mode (`:189-202`). This is theme 20's UX
   decision for every appearance choice, not an oversight of the workspace entry.
3. **The read-once is deliberate and shared.** `src/gui/shell/DesignTokens.cpp:264` reads
   `appearance::startedWith().workspace` once, exactly as `palette()` (`:202-208`) and `accessibleMode()`
   (`:245-249`) read theirs once. A live switch would leave controls that cached the old sizes mixed with
   new ones - the reason `applyTiming()` exists.
4. **The mixer is not a touch-workspace target, so the observation cannot even be produced after a
   restart.** `touchWorkspace()` has one consumer, `tapTargetSize()` (`src/gui/shell/DesignTokens.cpp:268-271`),
   and `tapTargetSize()` has two call sites, both in the clip launcher: `src/gui/SessionGridView.cpp:88`
   (the Undo Replace button) and `:126` (the cells, scene buttons and stop buttons built by `makeButton`).
   Mixer strips never call it. The workspace's intended effect - 44 px launcher targets - is what
   `TouchWorkspaceTest::launcherCellsAndSceneStopActionsReachTheTouchMinimum` asserts, and it passes
   (`test-2.log`, `test-4.log`).
5. **The click is not silent any more.** Since `74105cbd47` the tick moves to the entry just chosen, which
   is a visible change in the menu the person is using, and `window.appearance` answers
   `restart_pending: true` (`src/core/Appearance.cpp:167-172`). The sweep's first-impression heuristic
   ("an enabled control must change the view now") is exactly what the product's contract overrides.

What would "fixing" it mean? Making the workspace apply live, which changes a preference documented as
next-start in the header that declares it, breaks the reply contract asserted by two existing checks, and
would leave Palette and Accessible Mode inconsistent (they share the read-once design). That is a feature
change, not a bug fix, and the brief forbids changing behaviour outside the bug.

## The already-fixed half, in code

| Where | What it shows |
| --- | --- |
| `src/gui/CommandRun.cpp:70-73` | `markCurrentChoice` ticks the entry whose value equals what the reader returns, and unticks the rest |
| `src/gui/CommandRun.cpp:158-187` | `addCommandChoices` with a reader: `setData(value)` (`:172`), `setCheckable(current != nullptr)` (`:173`), re-read after an entry runs (`:179`), re-read on `aboutToShow` (`:184`) and once when built (`:185`) |
| `include/CommandForm.h:171-178` | The reader is opt-in (`std::function<QJsonValue()> current = {}`), so the other eleven call sites keep the old plain actions |
| `src/gui/WorkspaceMenus.cpp:192-194` | The Workspace entry passes `appearance::options().workspace`, the preference `window.appearance` writes |
| `tests/src/gui/TouchWorkspaceTest.cpp:231-257` | `theWorkspaceSubmenuTicksTheChoiceInForce`: built menu ticks the workspace in force, `aboutToShow` re-reads, the real Standard entry moves the tick, one `control.undo` moves it back |
| `git merge-base --is-ancestor 74105cbd47 HEAD` | EXIT=0 - the fix is in this branch's history, not only on another lane |

## Test matrix (what this job had to hold before it concluded)

| Path | How it is covered |
| --- | --- |
| Normal: choose Touch, then reopen the submenu | `TouchWorkspaceTest::theWorkspaceSubmenuTicksTheChoiceInForce` (real `QAction::trigger`), and `theMenuChoosesTheWorkspaceThroughTheCommand` for the saved preference |
| Normal: the launcher sizes the workspace promises | `launcherCellsAndSceneStopActionsReachTheTouchMinimum`, `aPressNearTheCellCornerLaunchesIt` (both pass in `test-4.log`) |
| Failure/refusal: a refused choice leaves the tick where the value in force is | `src/gui/CommandRun.cpp:182` re-reads after the run. Not exercised: every workspace entry is a valid enum value and arguments are schema-validated before the handler (`src/core/ControlRegistry.cpp:249-255`), so this menu cannot make the command refuse |
| Exhaustion/reconfiguration: config with no `ui/workspace`, an unknown value, undo, a config from before the preference | `src/core/Appearance.cpp:118-120` maps both to "standard", so the tick lands on Standard; the undo step is exercised by the test |
| Audio thread | Menu construction and `aboutToShow` only, on the UI thread; `appearance::options()` reads `ConfigManager`. No render, play-handle or mixer-channel code in either file |
| Supported platforms | Qt 5-safe API throughout (`QAction::setData`, `QVariant::toJsonValue`, `QMetaObject::invokeMethod`); no Qt-6-only call, no `windows.h` name, no `std::filesystem` |

## Commands and their EXIT codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-c-theme-workspace-touch-b01-005dcb217181`
(branch `bugs/qwen-gui-1201-session-c-theme-workspace-touch-b01-005dcb217181`, HEAD `697aa92bb9` when the runs
below were made). Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-c-theme-workspace-touch-b01-005dcb217181.r1/logs`
(shown as `$L`). Builds from the worktree root with `-j4`; ctest from `build/tests`.

| Step | Exact command | EXIT |
| --- | --- | --- |
| Build the two test targets | `cmake --build <worktree>/build --target TouchWorkspaceTest WorkspaceAccessTest -j4 > $L/build-1.log 2>&1; echo "EXIT=$?" >> $L/build-1.log` | 0 |
| First ctest run (binaries not built yet - the reason this row exists) | `ctest -R '^(TouchWorkspaceTest\|WorkspaceAccessTest)$' --output-on-failure > $L/test-1.log 2>&1` | 8 (`Not Run`, both) |
| GREEN baseline at HEAD | `ctest -R '^(TouchWorkspaceTest\|WorkspaceAccessTest)$' --output-on-failure > $L/test-2.log 2>&1` | 0 (2/2 passed) |
| Save the pre-existing fix's product hunks | `git diff 74105cbd47^ 74105cbd47 -- include/CommandForm.h src/gui/CommandRun.cpp src/gui/WorkspaceMenus.cpp > $L/fix.patch` | 0 (129 lines) |
| Reverse them (strict) | `git apply -R $L/fix.patch` | 1 (a context line moved in a later commit) |
| Reverse them (three-way) | `git apply -R --3way $L/fix.patch` | 0 ("Applied patch ... cleanly", all three files) |
| Rebuild reversed | `cmake --build <worktree>/build --target TouchWorkspaceTest WorkspaceAccessTest -j4 > $L/build-2.log 2>&1; echo "EXIT=$?" >> $L/build-2.log` | 0 |
| RED run (must fail) | `ctest -R '^(TouchWorkspaceTest\|WorkspaceAccessTest)$' --output-on-failure > $L/test-3.log 2>&1` | 8 |
| Restore (the fix's own content, HEAD state) | `git checkout HEAD -- include/CommandForm.h src/gui/CommandRun.cpp src/gui/WorkspaceMenus.cpp`; `git status --short` printed nothing | 0 |
| Rebuild restored | `cmake --build <worktree>/build --target TouchWorkspaceTest WorkspaceAccessTest -j4 > $L/build-3.log 2>&1; echo "EXIT=$?" >> $L/build-3.log` | 0 |
| GREEN run (must pass) | `ctest -R '^(TouchWorkspaceTest\|WorkspaceAccessTest)$' --output-on-failure > $L/test-4.log 2>&1` | 0 (2/2 passed) |
| Gates (before the report existed) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/feature-check-1.log 2>&1; echo "EXIT=$?" >> $L/feature-check-1.log` | 0 (`RESULT: PASS`, "0 changed files") |
| Commit the report | `git add docs/qwen-fixes-2026-10/cluster-gui-1201-session-c-theme-workspace-touch-b01-005dcb217181.md; git commit -F -` | 0 (commit `d642cd19d4`) |
| Gates (with the report committed) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/feature-check-2.log 2>&1; echo "EXIT=$?" >> $L/feature-check-2.log` | 0 (`RESULT: PASS`, eight PASS rows, "1 changed files") |
| Pre-submit completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-c-theme-workspace-touch-b01-005dcb217181 > $L/submit-check-1.log 2>&1; echo "EXIT=$?" >> $L/submit-check-1.log` | 0 (`RESULT: PASS - submit`, all five checks PASS) |
| Sibling test, unchanged helper (run after the first report commit) | `cmake --build <worktree>/build --target CommandFormTest -j4 > $L/build-4.log 2>&1; echo "EXIT=$?" >> $L/build-4.log` | 0 |
| Sibling run | `ctest -R '^CommandFormTest$' --output-on-failure > $L/test-5.log 2>&1` | 0 (1/1 passed) |

The RED run (`$L/test-3.log`), the only failure seen in this session:

```text
2/2 Test #644: TouchWorkspaceTest ...............***Failed    0.62 sec
FAIL!  : TouchWorkspaceTest::theWorkspaceSubmenuTicksTheChoiceInForce() Compared lists have different sizes.
   Actual   (tickedTexts(workspace)) size: 0
   Expected (QStringList{QStringLiteral("Touch")}) size: 1
   Loc: [../../tests/src/gui/TouchWorkspaceTest.cpp(240)]
Totals: 8 passed, 1 failed, 0 skipped, 0 blacklisted, 546ms
...
50% tests passed, 1 tests failed out of 2
EXIT=8
```

The GREEN run after restoring (`$L/test-4.log`):

```text
1/2 Test #393: WorkspaceAccessTest ..............   Passed    0.66 sec
2/2 Test #644: TouchWorkspaceTest ...............   Passed    0.60 sec
100% tests passed out of 2
EXIT=0
```

Note on the restore step: the reverse was applied three-way (and staged), so the forward
`git apply $L/fix.patch` is not what restored the tree; `git checkout HEAD -- <three files>` did, EXIT=0, and
`git status --short` was empty afterwards. The product code that the GREEN run tested is byte-for-byte HEAD's,
which is what this commit holds; no product file is modified by this job.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** This job's product
  change is empty (the verdict is claim-only), so the proof reverses the change that fixed the reported
  defect: `git apply -R --3way $L/fix.patch` EXIT=0, rebuild EXIT=0 (`build-2.log`), ctest EXIT=8
  (`test-3.log`: `theWorkspaceSubmenuTicksTheChoiceInForce`, `Actual size: 0 / Expected size: 1` - neither
  workspace entry ticked, the finding's observation). Restored: `git checkout HEAD -- <three files>` EXIT=0,
  rebuild EXIT=0 (`build-3.log`), ctest EXIT=0 (`test-4.log`, 2/2 passed). The same green is `test-2.log`
  at HEAD before the experiment. The strict `git apply -R` exit 1 is recorded above, not hidden.
- **The test is deterministic.** No sleeps, no wall-clock waits, no timers: the submenu's own `aboutToShow`
  signal is invoked directly (`tests/src/gui/TouchWorkspaceTest.cpp:241,249,255`), the workspace is injected
  as `ui/workspace=touch` in the test's `initTestCase`, and the only state changes are one registry command
  and one `control.undo`. Sibling tests do not share state with it (each restores what it writes).
- **The fix is at the cause and complete: every caller and sibling was checked.** The cause of the tick
  defect was the shared choice helper never reading the value in force; `addCommandChoices` now takes an
  opt-in reader (`include/CommandForm.h:171-178`) and only the Theme submenu's three `window.appearance`
  choices pass one (`src/gui/WorkspaceMenus.cpp:189-202`); the cross-hair and keep-on-top entries in the
  same file (`:155-156`) and the eleven other call sites pass nothing and build plain actions exactly as
  before. The unchanged `CommandFormTest` was built and run on this branch to confirm it: `$L/test-5.log`, 1/1 passed, EXIT=0 (`$L/build-4.log`, EXIT=0). For the layout claim, the "callers" of
  the value are `touchWorkspace()`'s only consumer `tapTargetSize()` and its two launcher call sites - all
  consistent with the next-start contract.
- **No collateral damage.** No limit or check was added or changed; no save or project path is touched. Old
  configs with no `ui/workspace` read as "standard" (`src/core/Appearance.cpp:118-120`), so they open with
  the tick on Standard and draw the launcher exactly as before. `WorkspaceAccessTest` (the `window.appearance`
  reply contract) passes in every run, including the RED one.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** FALSE-POSITIVE: `include/Appearance.h:51-55` plus
  `src/core/Appearance.cpp:154-159` (the preference and its reply both say next start), `src/gui/WorkspaceMenus.cpp:188`
  (the submenu's heading), `src/gui/shell/DesignTokens.cpp:264` and `:202-208,245-249` (deliberate read-once)
  and `src/gui/SessionGridView.cpp:88,126` (the workspace's only consumers - the launcher, not the mixer).
  ALREADY-FIXED: `git merge-base --is-ancestor 74105cbd47 HEAD` EXIT=0, the code in
  `src/gui/CommandRun.cpp:70-73,158-187` and `src/gui/WorkspaceMenus.cpp:192-194`, and the RED/GREEN run above.
- **Pre-submit check and gates.** `submit_check.py` prints `RESULT: PASS - submit`, EXIT=0
  (`$L/submit-check-1.log`), with all five checks PASS (commits on the branch, working tree clean,
  this report, tests added or changed - the claim-only closure, gates). `feature_check.py` prints
  `RESULT: PASS`, EXIT=0 (`$L/feature-check-2.log`, run with this report committed: 1 changed file,
  eight PASS rows); the earlier `$L/feature-check-1.log` (0 changed files, before the report existed)
  printed the same table.

## Other findings (not fixed here)

- The sweep observed the mixer, but the touch workspace's scope is the clip launcher's cells and stop/scene
  buttons (`src/gui/SessionGridView.cpp:88,126`). A future B01 sweep of this control should look at the
  launcher after a restart, not at mixer strips.
- The control socket has no command that opens a menu: `src/core/ControlCommandsSurface.cpp:227` emits
  `aboutToShow` only while *collecting* a tool button's menu entries, so a sweep cannot open Project tools >
  Customise > Theme > Workspace and photograph the tick. That seam is what the GUI test drives; a screenshot
  of the ticked submenu is not reachable over the socket (the prior cluster recorded the same limit).
