FALSE-POSITIVE

# Cluster gui-1202-session-workspace-choice-standard-or-tou-6df5d524a1d5: Touch workspace applies at the next start, by documented contract

No product file changes. This is the same observation as cluster
`gui-1201-session-c-theme-workspace-touch-b01-005dcb217181`
(`docs/qwen-fixes-2026-10/cluster-gui-1201-session-c-theme-workspace-touch-b01-005dcb217181.md`, FALSE-POSITIVE /
ALREADY-FIXED), re-checked here against the code on this branch.

What the sweep saw: choosing Touch ticked Touch, and the window "appeared unchanged". Both halves match the
specified behaviour: the tick moves at once (the real defect, fixed earlier), and the layout does not change until
the next start.

## Evidence (file:line, read this session)

1. The contract is declared where the option lives. `include/Appearance.h:51-56`: the workspace "is kept in
   ui/workspace and, like the rest, applies from the next start. Each applies from the next start."
2. Every `window.appearance` reply says so. `src/core/Appearance.cpp:154-159` (`applyTiming`) returns
   `applies: next_start`, `restart_required: true` and an `applies_note`; `src/core/Appearance.cpp:167-176` adds
   `restart_pending` measured against `startedWith()`.
3. The menu says so in the submenu being used. `src/gui/WorkspaceMenus.cpp:215`:
   `theme->addSection(tr("Changes apply at the next start"))`, directly above Palette, Workspace and Accessible Mode
   (`:216-229`). The finding's own text quotes this ("The submenu labels these choices as applying at the next start").
4. The read-once is shared by every appearance option, not a workspace slip. `src/gui/shell/DesignTokens.cpp:206`
   (palette), `:247` (accessible mode) and `:264` (touch workspace) all read `appearance::startedWith()` once.
5. Existing checks assert the contract: `tests/src/gui/WorkspaceAccessTest.cpp:184` (`applies == next_start`) and
   `tests/control-touch-workspace.py:103` (`applies == "next_start"`, `restart_required`). A live switch would mean
   editing those, which this job may not do.
6. The only consumers of the touch size are the clip launcher: `tapTargetSize()` is called at
   `src/gui/SessionGridView.cpp:88` and `:126`, nothing else under `src/`. The main window outside the launcher never
   changes with this option, restart or not.
7. The tick the sweep did see is the earlier fix (cluster
   `gui-1129-session-workspace-choice-standard-or-tou-34b5e30a245f`, commit `74105cbd47`, an ancestor of this
   branch: `git merge-base --is-ancestor 74105cbd47 HEAD` EXIT=0). Its regression test passes below.

Making the workspace apply live would be a feature change. It would contradict the header contract and two existing
checks, and would make Workspace behave differently from Palette and Accessible Mode, which share the read-once
design. That decision belongs to the owner; I did not make it. If the owner wants live switching, it needs its own
job (re-layout of controls that cached `tapTargetSize()` at construction, updated `applyTiming`, and revised tests).

## Commands and results (logs in the run's log folder)

| Command | Result |
| --- | --- |
| `cmake --build build --target zene TouchWorkspaceTest WorkspaceAccessTest -j4 > build-1.log 2>&1` | EXIT=0 |
| `cd build/tests && ctest -R '^(TouchWorkspaceTest\|WorkspaceAccessTest)$' --output-on-failure > test-1.log 2>&1` | EXIT=0, 2/2 passed |
| `cd build/tests && ctest -R '^ControlTouchWorkspace$' --output-on-failure > test-2.log 2>&1` | EXIT=0, 1/1 passed (socket-level: `next_start`, `restart_required`, value persisted across a real restart) |
| `python3 .../qwen/feature_check.py <worktree> > gates-1.log 2>&1` | EXIT=0, RESULT: PASS (8 of 8 gates PASS) |

No red/green run: nothing was changed, so there is no fix to reverse. No GUI change, so no screenshot.

## Self-check

- Verdict backed by code and contract: items 1-6 above, each read this session.
- Red/green with the product change reverted: not applicable, no product change exists (FALSE-POSITIVE).
- Determinism: no new test; the cited existing tests use the in-process command registry and a real-restart socket
  transcript, no sleeps added.
- Fix complete / siblings: no fix. Siblings checked for the contract: palette (`DesignTokens.cpp:206`), accessible
  mode (`:247`), workspace (`:264`) all read `startedWith()` once.
- Collateral damage: none possible, nothing changed; saved configs load as before.
- Intended contract for FALSE-POSITIVE: `include/Appearance.h:55-56`, `src/core/Appearance.cpp:154-159`,
  `src/gui/WorkspaceMenus.cpp:215`.
- Regression test: not applicable to FALSE-POSITIVE; the existing tests in the table already pin the contract and
  pass.
- Skips added to any test: none (no test changed).
- New functions / CCN: none. No product or test file edited.
- Registration (`tests/fork-sources.txt`, `tests/upstream-modifications.txt`): nothing to register, no source file
  added or changed.
- Realtime / undo / control commands: untouched; no command added.

## Other findings

- None.

Delegation: none. Haiku and DeepSeek were both unavailable this session (rate-limited / stalled), so I ran the
builds, tests and searches myself.
