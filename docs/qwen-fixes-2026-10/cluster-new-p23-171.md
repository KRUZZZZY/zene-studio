FIXED

# cluster new-p23-171 — sends on faders can be pointed at the master

## Verdict: REAL, fixed at the cause

On the base commit `005dcb217`, `setSendsOnFaders()` accepted the master:

- `src/gui/MixerOverlays.cpp:131-137` (base): `const bool valid = returnIndex >= 0 && returnIndex < Engine::mixer()->numChannels();`
  accepted index 0 and stored the master's id, so `sendsOnFaders()` (`:121-129`) returned 0 and `apply()` (`:157-171`)
  reported a sends mode whose target was the master.
- The master is not a return, in the feature's own terms:
  - `include/MixerOverlays.h:60-62` calls the argument "the return channel (index) the faders show sends to".
  - `src/gui/MixerModeBar.cpp:223-236` (`fillFaders`) starts at channel 1, so no entry of the mode bar's Faders menu
    is checked for that target and the master is never offered.
  - `src/gui/MixerSendsBanner.cpp:97-117` (`fillPicker`) also starts at channel 1, so the banner's picker has no item
    for the target: `setCurrentIndex(findData(...))` returns -1 and the picker shows blank.
  - `src/gui/MixerOverlays.cpp:74-79` (`roleOf`) keeps the master's own strip on its level in every sends mode.

Reproduced through the agent path on the base (`logs/gui-3-prefix.log`, `window.mixer_view {"sends_on_faders": "<master id>"}`):
the reply was `sends_on_faders: "ch-1"`, `sends_on_faders_name: "Master"`, and the shell then showed a banner reading
"Sends on faders: Master", a mode-bar chip "Faders: Sends to Master", a blank "Show sends to:" picker and a Bus 1 fader
labelled "→ Master" (`logs/shots-prefix/2-master-target-turned-off.png`, sha256
`1a41f3183bc15feeda28ddc6fcd65ace3012546907ac475f4aa255953e67929d`).

The finding's mechanism is partly off: the base did flip channels that have a send to the master
(`drives` was `["send", "volume"]` — Bus 1 `send`, master `volume`), so not "every fader stays a volume fader". What is
real and reachable is the target itself: the mode the mixer reports is one no menu entry and no picker item can show,
produced by an argument the header documents as a return.

## Fix

`src/gui/MixerOverlays.cpp:131-137`: `returnIndex > 0 && returnIndex < ...` — index 0 (the master) now means the channel
faders, exactly like an index no channel has. `include/MixerOverlays.h:62` documents the rule. One condition changed, no
new function, no allocation, no lock, no command, no undo record, nothing on the audio thread (GUI-only static state read
by the mixer view).

## Callers and siblings

- The only caller of `setSendsOnFaders` is `src/gui/ControlCommandsMixerView.cpp:261` (through `window.mixer_view`);
  `sendsTargetOf` (`:93-101`) resolves the id to an index and passes it on. With the fix the command answers `ok` and
  returns the true resulting state: `sends_on_faders: ""` and every `drives: volume`. It does not refuse the master,
  unlike `selected_channels`/`pinned_channels` (`:120`, `:141`): this key has a documented neutral value
  ("Back to Volume Faders", `src/gui/MixerSendsBanner.cpp:70-74`) and `apply()` already degrades an unusable target to
  it (`src/gui/MixerOverlays.cpp:161`, "the return is gone: back to the channel faders"). The finding's own fix note asks
  for that treatment.
- Every reader of `sendsOnFaders()` guards it before use and is unchanged: `src/gui/MixerModeBar.cpp:225` and `:316`,
  `src/gui/MixerSendsBanner.cpp:80`, `src/gui/ControlCommandsMixerView.cpp:223`.
- Every GUI path passes either an empty id or a channel index >= 1 (`MixerModeBar.cpp:223-236`,
  `MixerSendsBanner.cpp:70-74` and `:97-117`), so no user-facing menu or picker changes behaviour.
- `roleOf`'s `index == 0` clause (`MixerOverlays.cpp:74-79`) stays: with a return as the target the master's own strip
  is still a level fader.

## Regression test

`tests/src/gui/MixerSendsOnFadersTest.cpp:290` `theMasterIsNotASendsTarget` (existing file for this area, existing target
`MixerSendsOnFadersTest`). It is deterministic: no timers, sleeps or races. It calls `setSendsOnFaders` directly, then
drives the real `window.mixer_view` command the banner picker and the mode bar run, calls the view's own synchronous
`syncWithMixer()` (`:324-328`) and reads the reply's `drives`; nothing waits on the half-second tick.

| Path | Case | Evidence (test run) |
| --- | --- | --- |
| Normal | a real return is the target first, so the mode is on before the master is named | PASS `test-9-reapplied-final.log` |
| Failure (the bug) | `setSendsOnFaders(0)` and `window.mixer_view sends_on_faders = <master id>` leave `sendsOnFaders() == -1`, an empty `sends_on_faders`/`sends_on_faders_name`, and every `drives == "volume"` | FAIL before the fix at `:297` (`Actual 0`, `Expected -1`), PASS after |
| Exhaustion / boundary | `setSendsOnFaders(numChannels())` still means the channel faders | PASS (same test) |
| Reconfiguration | return target → master target: banner hidden again, every channel's fader back on its `m_volumeModel`, master's included | PASS (same test) |
| Audio thread | none touched: the changed function only writes a static int from the GUI thread; no process/render code is in the diff | `git diff` names two product files |
| Supported platforms | no Qt 6-only API, no POSIX absolute path in the test; the existing portability check for this test file still passes (gates) | `logs/gates-2.log` |

## Commands and results

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-171.r1/logs` (`logs/` below), worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-171`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target MixerSendsOnFadersTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^MixerSendsOnFadersTest$' --output-on-failure > logs/test-1-red.log 2>&1` — `FAIL! theMasterIsNotASendsTarget ... Actual (mixeroverlays::sendsOnFaders()): 0 Expected (-1): -1` | 8 |
| GREEN build | `cmake --build build --target zene MixerSendsOnFadersTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^MixerSendsOnFadersTest$' --output-on-failure > logs/test-2-green.log 2>&1` — 100% tests passed out of 1 | 0 |
| Family build | `cmake --build build --target MixerModesTest MixerStripFeaturesTest MixerSelectionIdentityTest -j4 > logs/build-3-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R '^Mixer(SendsOnFaders\|Modes\|StripFeatures\|SelectionIdentity)Test$' --output-on-failure > logs/test-3-family.log 2>&1` — 4/4 passed | 0 |
| 4b patch | `git diff -- src include > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b reverted build | `cmake --build build --target zene MixerSendsOnFadersTest -j4 > logs/build-8-reverted-final.log 2>&1` | 0 |
| 4b reverted run | `cd build/tests && ctest -R '^MixerSendsOnFadersTest$' --output-on-failure > logs/test-8-reverted-final.log 2>&1` — `FAIL! ... Loc: [../../tests/src/gui/MixerSendsOnFadersTest.cpp(297)]`, `Actual 0`, `Expected (-1)` | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b reapplied build | `cmake --build build --target zene MixerSendsOnFadersTest -j4 > logs/build-9-reapplied-final.log 2>&1` | 0 |
| 4b reapplied run | `cd build/tests && ctest -R '^MixerSendsOnFadersTest$' --output-on-failure > logs/test-9-reapplied-final.log 2>&1` — 100% tests passed out of 1 | 0 |
| Family, final source | `cmake --build build --target MixerModesTest MixerStripFeaturesTest MixerSelectionIdentityTest -j4 > logs/build-6-family-final.log 2>&1` and `cd build/tests && ctest -R '^Mixer(SendsOnFaders\|Modes\|StripFeatures\|SelectionIdentity)Test$' ... > logs/test-6-family-final.log 2>&1` — 4/4 passed | 0 / 0 |
| GUI harness (fixed) | `QT_QPA_PLATFORM=offscreen PYTHONPATH=tests python3 logs/sends_master_driver.py build/zene logs/shots > logs/gui-5-final.log 2>&1` — every check held; screenshot `logs/shots/2-master-target-turned-off.png` sha256 `ecd72336c7eb772b2157c7eeb73674592d14c4d4709ee180c366d372cb4df75d` | 0 |
| GUI harness (pre-fix, for the RED state) | the same driver against the reverted binary, `logs/gui-3-prefix.log` — `naming the master leaves the channel faders (reply='ch-1')`, `and names no return (reply='Master')`, `every fader drives its channel's volume (drives=['send', 'volume'])` | 1 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1` — all eight rows PASS, RESULT: PASS | 0 |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-171 > logs/submit-1.log 2>&1` — every row PASS, `RESULT: PASS - submit` | 0 |

The GUI driver (`logs/sends_master_driver.py`) starts the real `build/zene` headless with the shared
`tests/control_socket_harness.py`, points the faders at a real return (`bus.create`), screenshots it, then names the
master through `window.mixer_view` and screenshots the state it leaves. Nothing in the driver is committed: this fix
adds no product test surface beyond the regression case.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Yes, both runs are in the table:
   reverted `test-8-reverted-final.log` EXIT=8 (`FAIL! theMasterIsNotASendsTarget ... Actual 0, Expected -1`), reapplied
   `test-9-reapplied-final.log` EXIT=0. The first RED run (`test-1-red.log`, EXIT=8) was made before the fix existed, and
   the same cycle was repeated on the final test source after a comment-only rewording.
2. **Deterministic.** No wall-clock timing, sleeps, timers or races. The test calls `mixeroverlays::setSendsOnFaders`
   directly, drives `window.mixer_view` synchronously (its handler returns the resulting state), and then calls the
   view's own `syncWithMixer()` twice (`tests/src/gui/MixerSendsOnFadersTest.cpp:324-328`), which is the seam the
   existing cases already use. The channels it names are created in `initTestCase`.
3. **Fix at the cause, every caller and sibling checked.** The cause was the `>= 0` bound in `setSendsOnFaders`
   (`src/gui/MixerOverlays.cpp:131-137`). Its one caller (`src/gui/ControlCommandsMixerView.cpp:261`), the command's
   argument check (`:93-101`), all five readers of `sendsOnFaders()` and both GUI paths are listed above; none of them
   needed a change, and the change matches the sibling rule of "an unusable index means the channel faders" that
   `apply()` already applies to a removed target (`:161`). The command's reply is the true post-state
   (`ControlResult::success(mixerViewState())`), so an agent that names the master sees the mode did not take.
4. **No collateral damage.** The state is a GUI static (`s_sendsOnFadersId`), never saved, so no project, preset or
   saved state round-trips differently. The new bound cannot reject another caller: no caller passes 0 except an agent,
   and 0 was previously the only value that produced the unrepresentable mode. Any index >= 1 (bus or plain channel,
   which `fillPicker` deliberately allows) is unchanged, as is `-1` and every out-of-range value.
5. **ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable, the verdict is FIXED.** The REAL evidence is
   `src/gui/MixerOverlays.cpp:131-137` (base accepted 0), `:74-79` (`roleOf` keeps the
   master on its level), `src/gui/MixerModeBar.cpp:223-236` and `src/gui/MixerSendsBanner.cpp:97-117` (neither offers
   the master), `include/MixerOverlays.h:60-62` (the argument is a return), plus the reproduced reply and screenshot in
   `logs/gui-3-prefix.log`.
6. **Sibling commands.** The diff touches no `ControlCommands*` or `ControlReversibilityTable` file, so the command
   surface and `commands_snapshot.json` are unchanged; the one command whose behaviour changed, `window.mixer_view`,
   keeps its schema and its reversibility class (interface state, not undoable) and its reply shape.

## Other findings

- `tests/src/gui/MixerSendsOnFadersTest.cpp` is listed in `tests/upstream-modifications.txt:5646` although it is a fork
  test file and `tests/**` is allowed by that gate anyway. Harmless ledger noise from another cluster; not touched here.
- `MixerSendsBanner::fillPicker` (`src/gui/MixerSendsBanner.cpp:97-117`) shows a blank combo box whenever the target is a
  channel it does not offer. With this fix the master can no longer reach that state; a target removed while the mode is
  on still resolves to the channel faders through `apply()`.
