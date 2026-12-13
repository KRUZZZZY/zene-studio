FIXED

# Cluster new-p15-234: VCA menu actions use membership captured when the menu opened

`populateVcaMenu` captured the construction-time `member` bool in each entry's
`QAction::triggered` lambda and dispatched `vca.assign`/`vca.unassign` from that stale
value. If another client (the control socket, undo, a second window) changed membership
while the menu was open, clicking the entry issued the opposite operation. The fix
resolves the live group and channel when the action fires (`liveMembershipState`) and
dispatches on the current membership; the resolution and entry wiring live in
file-local helpers so `populateVcaMenu` itself stays a thin orchestrator within the
complexity target.

## Evidence

| Where | What it shows |
|---|---|
| `src/gui/VcaStripView.cpp:187-191` (base `7c6da9819d`) | `member` captured at construction; `run(member ? vca.unassign : vca.assign, ...)` |
| `src/gui/VcaStripView.cpp:187-197` | `liveMembershipState` resolves the live group (`vcaGroup(id)`) and channel (`resolveMixerChannel`) by stable id at trigger time; −1 when an endpoint is gone |
| `src/gui/VcaStripView.cpp:201-215` | `addVcaToggleEntry` captures only ids; the triggered lambda calls `liveMembershipState` and dispatches assign/unassign on the result |
| `src/gui/VcaStripView.cpp:218-228` | `addNewVcaGroupEntry` (the "New VCA group" entry) extracted unchanged in behaviour |
| `src/gui/VcaStripView.cpp:232-246` | `populateVcaMenu` is now a thin loop over the helpers — no new function over the complexity target (gate PASS below) |
| `src/gui/VcaStripView.cpp:34` | only new include is `ControlMixerSupport.h` (`resolveMixerChannel`); the unused `ControlVocabulary.h` include was dropped |
| `src/core/ControlMixerSupport.cpp:50-89` | `resolveMixerChannel` resolves a `ch-<n>` id to the live `MixerChannel*` by stable id, never by stale position |
| `include/Mixer.h:806` | `Mixer::vcaGroup(int)` re-resolves the live group by its numeric id at trigger time |
| `src/gui/MixerChannelView.cpp:545` | the sole caller of `populateVcaMenu` (channel context menu) — signature unchanged |
| `src/core/ControlCommandsVcaMix.cpp:405-410,470-479` | `vca.assign` refuses an existing member and `vca.unassign` refuses a non-member, so the stale dispatch failed visibly instead of toggling |

## Commands and exit codes

All commands ran in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-234`;
test commands ran from its `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-234.r3/logs`.

| Step | Command | Exit | Log / result |
|---|---|---:|---|
| GREEN build | `cmake --build build --target VcaStripViewTest zene -j4` | 0 | `build-green-1.log` |
| GREEN run | `ctest -R VcaStripViewTest --output-on-failure` | 0 | `test-green-1.log` |
| 4b revert product | `git diff 7c6da9819d -- src/gui/VcaStripView.cpp > .../r3/logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `DIFF_EXIT=0`, `REVERT_EXIT=0` |
| 4b rebuild (no fix) | `cmake --build build --target VcaStripViewTest -j4` | 0 | `build-red-1.log` |
| 4b run (no fix) | `ctest -R VcaStripViewTest --output-on-failure` | 8 | `test-red-1.log` |
| 4b reapply product | `git apply .../logs/fix.patch` | 0 | `APPLY_EXIT=0` |
| 4b rebuild (fix) | `cmake --build build --target VcaStripViewTest zene -j4` | 0 | `build-green2-1.log` |
| Proof shot run | `VCA_MENU_PROOF_DIR=<worktree root> ./VcaStripViewTest aMemberToggleFollowsMembershipAtTriggerTime` | 0 | `test-shot-1.log`; `vca-menu-member-toggle.png` written at the worktree root (sha256 `c82aa56b7f9cb2044a8196686be88ee096d0ac0a37b0c8fc41cf8993ee4b2860`) — opened and checked: the `Keys` group entry shown checked, plus "New VCA group" |
| Full test after refactor | `ctest -R VcaStripViewTest --output-on-failure` | 0 | `test-green3-1.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py .../kads-new-p15-234` | 0 | `gates-3.log`: all PASS including complexity (`no new item in your files`) and no-upstream-regression, `RESULT: PASS` |
| Gate 6 declaration | append `vca-menu-member-toggle.png` entry to `tests/upstream-modifications.txt` | 0 | the proof PNG is a new file, not inherited code; without the declaration Gate 6 flagged it `VIOLATION: undeclared change` (`gates-2.log` exit 1); with it declared, `gates-3.log` exit 0 |

## Self-check

- **Regression test fails without the fix and passes with it.** With the product diff
  against base `7c6da9819d` reverse-applied, `ctest` exits 8 (`test-red-1.log`); with
  it applied, exit 0 (`test-green-1.log`, `test-green3-1.log`). The test
  `aMemberToggleFollowsMembershipAtTriggerTime` in
  `tests/src/gui/VcaStripViewTest.cpp` covers both stale directions: menu built
  unassigned then assigned elsewhere (must unassign) and menu built assigned then
  unassigned elsewhere (must assign).
- **The test is deterministic.** Synchronous calls only: build menu, mutate membership
  directly, `trigger()`, assert. No sleeps, timers, threads or clocks; the interactive
  change is injected by calling `addMember`/`removeMember` between construction and
  trigger.
- **The fix is at the cause and complete.** Sibling paths in the same file were
  checked: `fillMenu`'s Links actions dispatch the toggled value carried by
  `QAction::toggled` (`VcaStripView.cpp:129`), and Put Inside always dispatches its
  fixed target (`:140`) — neither captures state. The "New VCA group" entry assigns
  unconditionally, so it has no stale dispatch. The sole caller
  (`MixerChannelView.cpp:545`) is unchanged; the signature is unchanged; no control
  command was added. The trigger-time resolution and entry wiring were extracted into
  `liveMembershipState`/`addVcaToggleEntry`/`addNewVcaGroupEntry` file-local helpers
  (`VcaStripView.cpp:169-230`) so no function exceeds the complexity target; the gate
  reports `complexity: no new item in your files`.
- **No collateral damage.** Only the membership dispatch changed; the
  assign/unassign command arguments are byte-identical. No saved-data or project-load
  path was touched. The whole `VcaStripViewTest` binary passes (exit 0), including the
  pre-existing menu, Groups-list and Clip-menu tests. If the live channel or group has
  vanished by trigger time the action is a no-op (`liveMembershipState` −1) instead of
  a stale dispatch; the previous code also captured only ids, so no dangling pointer
  was reachable before either.
- **Audio thread / undo.** The change is GUI-thread menu code only; nothing runs on
  the audio thread. Dispatch still goes through the existing `vca.assign`/
  `vca.unassign` commands, so undo stays exactly one recorded step per click.
- **GUI proof.** `vca-menu-member-toggle.png` at the worktree root (sha256 above)
  captures the actual `populateVcaMenu` menu widget after the test drove it: the
  `Keys` group entry shown checked, reflecting the membership the trigger-time toggle
  produced. It was opened and inspected this session. Driver command is in the proof
  manifest `note`.
- **Registration / gates.** `src/gui/VcaStripView.cpp` is already listed in
  `tests/fork-sources.txt:2548`, and the test file is already registered in
  `tests/CMakeLists.txt:1833`. The proof PNG `vca-menu-member-toggle.png` is a new
  file and is declared in `tests/upstream-modifications.txt` (last line, with
  reason); Gate 6 flagged it undeclared (`gates-2.log`, exit 1) and passes once
  declared (`gates-3.log`, exit 0). `tests/complexity-baseline.tsv` was not touched.
  `feature_check.py` exit 0, all PASS (`gates-3.log`).

## Other findings

- None.

## Committed files

- `src/gui/VcaStripView.cpp` — resolve membership at trigger time, via file-local helpers.
- `tests/src/gui/VcaStripViewTest.cpp` — `aMemberToggleFollowsMembershipAtTriggerTime`
  plus the `VCA_MENU_PROOF_DIR` screenshot helper.
- `vca-menu-member-toggle.png` — proof screenshot of the driven menu (declared in
  `tests/upstream-modifications.txt`).
- `tests/upstream-modifications.txt` — Gate 6 declaration for the proof PNG.
- `docs/qwen-fixes-2026-10/cluster-new-p15-234.md` (this report).
