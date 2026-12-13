FIXED

# Cluster new-p15-234: VCA menu actions use membership captured when the menu opened

`populateVcaMenu` captured the construction-time `member` bool in each entry's
`QAction::triggered` lambda and dispatched `vca.assign`/`vca.unassign` from that stale
value. If another client (the control socket, undo, a second window) changed membership
while the menu was open, clicking the entry issued the opposite operation. The fix
resolves the live group and channel when the action fires and dispatches on the current
membership.

## Evidence

| Where | What it shows |
|---|---|
| `src/gui/VcaStripView.cpp:188-191` (before) | `member` captured at construction; `run(member ? vca.unassign : vca.assign, ...)` |
| `src/gui/VcaStripView.cpp:189-200` (after) | captures only ids; resolves live group/channel at trigger time and dispatches on `nowMember` |
| `src/gui/VcaStripView.cpp:34,36` | new includes `ControlMixerSupport.h` (`resolveMixerChannel`) and `ControlVocabulary.h` (`channelIdOf`) |
| `src/core/ControlMixerSupport.cpp:50-89` | `resolveMixerChannel` resolves a `ch-<n>` id to the live `MixerChannel*` by stable id, never by stale position |
| `include/Mixer.h:806` | `Mixer::vcaGroup(int)` re-resolves the live group by its numeric id at trigger time |
| `src/gui/MixerChannelView.cpp:545` | the sole caller of `populateVcaMenu` (channel context menu) — signature unchanged |
| `src/core/ControlCommandsVcaMix.cpp:405-410,470-479` | `vca.assign` refuses an existing member and `vca.unassign` refuses a non-member, so the stale dispatch was a visible refusal / wrong no-op, not a harmless repeat |

## Commands and exit codes

All commands ran in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-234`;
test commands ran from its `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-234.r2/logs`.

| Step | Command | Exit | Log / result |
|---|---|---:|---|
| RED build (test only) | `cmake --build build --target VcaStripViewTest -j4` | 0 | `build-red-1.log` |
| RED run | `ctest -R VcaStripViewTest --output-on-failure` | 8 | `test-red-1.log`: `FAIL! ... aMemberToggleFollowsMembershipAtTriggerTime() '!group->contains(2)' returned FALSE` |
| GREEN build | `cmake --build build --target VcaStripViewTest -j4` | 0 | `build-green-1.log` |
| GREEN run | `ctest -R VcaStripViewTest --output-on-failure` | 0 | `test-green-1.log`: 100% passed |
| 4b revert product | `git diff -- src/gui/VcaStripView.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `REVERT_EXIT=0` |
| 4b rebuild (no fix) | `cmake --build build --target VcaStripViewTest -j4` | 0 | `build-red2-1.log` |
| 4b run (no fix) | `ctest -R VcaStripViewTest --output-on-failure` | 8 | `test-red2-1.log` |
| 4b reapply product | `git apply .../logs/fix.patch` | 0 | `APPLY_EXIT=0` |
| 4b rebuild (fix) | `cmake --build build --target VcaStripViewTest zene -j4` | 0 | `build-green2-1.log` |
| 4b run (fix) | `ctest -R VcaStripViewTest --output-on-failure` | 0 | `test-green2-1.log` |
| Proof shot build | `cmake --build build --target VcaStripViewTest -j4` | 0 | `build-shot-1.log` |
| Proof shot run | `VCA_MENU_PROOF_DIR=.../r2/logs ./VcaStripViewTest aMemberToggleFollowsMembershipAtTriggerTime` | 0 | `test-shot-1.log`; `vca-menu-member-toggle.png` written (sha256 `c82aa56b7f9cb2044a8196686be88ee096d0ac0a37b0c8fc41cf8993ee4b2860`) — shows the group entry checked after the trigger-time toggle assigned the channel |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py .../kads-new-p15-234` | 0 | `gates-1.log`: all PASS, `RESULT: PASS` |

## Self-check

- **Regression test fails without the fix and passes with it.** RED exit 8
  (`test-red-1.log`), GREEN exit 0 (`test-green-1.log`); the 4b revert/reapply pair
  repeats this (exit 8 `test-red2-1.log`, exit 0 `test-green2-1.log`). The test
  `aMemberToggleFollowsMembershipAtTriggerTime` in
  `tests/src/gui/VcaStripViewTest.cpp` covers both directions: menu built unassigned
  then assigned elsewhere (must unassign) and menu built assigned then unassigned
  elsewhere (must assign).
- **The test is deterministic.** Synchronous calls only: build menu, mutate membership
  directly, `trigger()`, assert. No sleeps, timers, threads or clocks.
- **The fix is at the cause and complete.** The sibling paths were checked:
  `fillMenu`'s Links actions already dispatch the toggled value at trigger time
  (`QAction::toggled` carries the new state, `VcaStripView.cpp:127`), and Put Inside
  always dispatches its fixed target — neither captures state. The sole caller
  (`MixerChannelView.cpp:545`) is unchanged. No control command was added.
- **No collateral damage.** Only the membership dispatch changed; the assign/unassign
  command arguments are byte-identical. No saved-data or project-load path was touched.
  The whole `VcaStripViewTest` binary passes (exit 0), including the pre-existing
  menu, Groups-list and Clip-menu tests. If the live channel or group has vanished by
  trigger time the action is a no-op instead of a stale dispatch (the lambda previously
  also captured only ids, so no dangling pointer was reachable before either).
- **Audio thread / undo.** The change is GUI-thread menu code only; nothing runs on the audio
  thread. Dispatch still goes through the existing `vca.assign`/`vca.unassign`
  commands, so undo stays exactly one recorded step per click.
- **GUI proof.** `vca-menu-member-toggle.png` (sha256 above) captures the actual
  `populateVcaMenu` menu widget after the test drove it: the `Keys` group entry shown
  checked, reflecting the membership the trigger-time toggle produced. Driver command
  is in the proof manifest `note`.
- **Registration / gates.** `src/gui/VcaStripView.cpp` is already listed in
  `tests/fork-sources.txt:2548`, and the test file is already registered in
  `tests/CMakeLists.txt:1833`; no registration change needed. `feature_check.py`
  exit 0, all PASS (`gates-1.log`).

## Other findings

- None. The `New VCA group` entry (`VcaStripView.cpp:195-202`) captures the channel id
  and name at construction, but it creates a new group and assigns unconditionally, so
  it has no stale-state dispatch of its own.

## Committed files

- `src/gui/VcaStripView.cpp` — resolve membership at trigger time.
- `tests/src/gui/VcaStripViewTest.cpp` — `aMemberToggleFollowsMembershipAtTriggerTime`
  plus the `VCA_MENU_PROOF_DIR` screenshot helper.
- `docs/qwen-fixes-2026-10/cluster-new-p15-234.md` (this report).
