FIXED

Cluster new-p21-22: "plugin.move clamps with an invalid range on an empty chain" (`src/core/ControlCommandsDeviceCopy.cpp`).

## Verdict

REAL, in the shape the finding names and with one more consequence than it claims. `plugin.move` clamps the
requested slot against **the chain the call names**, but the device was resolved by
`resolveControlEffect()`, which also finds a device on **another chain of the same channel** (the MX-102 fallback,
`src/core/ControlDeviceSupport.cpp:292-294`). When the named chain does not hold that device, `effects.size() - 1` is
`-1` for an empty chain - `std::clamp` with `hi < lo` is undefined behaviour ([alg.clamp]: "Requires:
`!(hi < lo)`") - and `from` is `effects.size()`, an out-of-range slot. Measured on the pre-fix code: the call
answered **`position: -1`**, moved nothing and **recorded one undo step**. The fix refuses the call when the device is
not in the chain the call names, so the clamp is only ever reached with `effects.size() >= 1`.

## Evidence (file:line, base `e7d694fc0`)

The claim, at this branch's base:
- `src/core/ControlCommandsDeviceCopy.cpp:450` `ControlResult pluginMove(const QJsonObject& args)`.
- `:455` `Effect* effect = resolveControlEffect(target, args.value("plugin").toString(), &error);`
- `:457` `const std::vector<Effect*>& effects = target.chain->effects();`
- `:458` `const int from = static_cast<int>(std::find(effects.begin(), effects.end(), effect) - effects.begin());`
- `:459` `const int to = std::clamp(args.value("position").toInt(), 0, static_cast<int>(effects.size()) - 1);`
  (the line the finding calls 451; it has moved since the patrol).

Why the named chain can be empty (or not hold the device) while `effect` is not null:
- `src/core/ControlDeviceSupport.cpp:287-291` searches `target.chain->effects()` first;
- `:292-294` `// 0.5.0 L10 (MX-102): a mixer channel's rack chains are its too ...` then
  `if (Effect* onRack = rackChainEffect(target, id)) { return onRack; }` - `rackChainEffect`
  (`ControlDeviceSupport.cpp:308` onwards) walks `channel->m_rack.chain(c)` for c >= 1 and the channel's
  post-fader inserts, so the returned device can live outside `target.chain`.
- `rackChainEffect` only applies when `target.kind == "channel"` and `target.chain` is the channel's own
  `m_fxChain` (`ControlDeviceSupport.cpp:~310`), which on a fresh or cleaned channel is empty.

Consequence, from the code and then measured:
- `reslot()` (base `:436-448`) re-resolves the chain and refuses out-of-range slots: `:442`
  `if (from < 0 || from >= count || to < 0 || to >= count) { return false; }` - so `:464 reslot(chain, from, to)`
  moved nothing while `:465 addUndoStep(...)` recorded a step and `:466 Engine::getSong()->setModified()` dirtied the
  song. `test-14.log` (fix reverted) shows the measured shape: `it answered position -1 and left 1 undo step(s)
  behind`.

## Fix (`src/core/ControlCommandsDeviceCopy.cpp:449-472` on this branch)

`pluginMove` now looks for the device in the chain the call names and refuses with `InvalidArgs` when it is not
there, before the clamp:

```
460	const std::vector<Effect*>& effects = target.chain->effects();
461	const auto at = std::find(effects.begin(), effects.end(), effect);
462	// A device on another chain of the same channel is found by its id too (MX-102), but the move
463	// happens in the chain the call names ('chain' selects it): one that is not in that chain has no
464	// slot here, and the last slot of an empty chain (-1) is not a range to clamp a position into.
465	if (at == effects.end())
466	{
467		return ControlResult::failure(ControlErrorKind::InvalidArgs,
468			QStringLiteral("%1 is on another chain of %2: name that chain with 'chain' (this chain carries %3)")
469				.arg(pluginId, target.id).arg(effects.size()));
470	}
471	const int from = static_cast<int>(at - effects.begin());
472	const int to = std::clamp(..., 0, static_cast<int>(effects.size()) - 1);   // now effects.size() >= 1
```

Why a refusal and not "move it where it lives": the move is recorded as `{target, chain, from, to}` JSON and
re-resolved on undo/redo (`reslot()`, `destinationResolver()`); a rack chain is addressable through `'chain'` and the
post-fader inserts through their own `ins-` target, so the honest answer for a call that named the wrong chain is a
typed refusal that says which argument to add - not a silent move in a chain the caller did not name. The GUI already
names the chain (see below), so no caller loses a working path.

## Regression test

`tests/src/core/ClipEffectsTest.cpp` - `aMoveRefusesADeviceOnAnotherChain()` (declared after the file's other
`plugin.move` cases). It builds the situation directly: a new mixer channel (its own chain empty), one parallel rack
chain, two devices on it, then `plugin.move` for the first device **without** `'chain'`.

What it asserts, in order:
1. the call is refused, and the failure message carries the measured shape (`position` it answered, undo steps it
   left) - `InvalidArgs`;
2. `control.undo_depth` is unchanged: a refusal records no step;
3. the parallel chain's order and size are unchanged;
4. the same call **with** `'chain'` named moves the device (`from 0` to `1`), and one `control.undo` puts it back;
5. the channel is handed back as found (devices removed, chain removed through `Rack::removeChain`).

Why it is not in `DeviceCopyTest.cpp`, the area's own file: that file is at 495 code lines at the base and the
file-length ratchet fails a change that takes a file over 500 (`build/feature-check/file-length.log`, gate 7:
`REGRESSION: new file over 500 lines: tests/src/core/DeviceCopyTest.cpp (542)` in `gates-1.log`). The test was moved
to `ClipEffectsTest.cpp` (408 code lines at base), which already drives `plugin.move` three times
(`:261`, `:352`, `:419` on this branch) and whose fixture stops audio processing. The split is the same remedy the
folder's own comment records for `DeviceOrganiserTest.cpp` ("split out to keep both files under the file-length
ratchet", `tests/CMakeLists.txt:938-940`).

Determinism: no clock, sleep, timer or thread. The seam is the live `ControlRegistry` and the mixer's own
`Rack::addChain()/removeChain()`; the undo evidence is `control.undo_depth`'s `depth`, an engine counter, read
before and after the call. The two devices are `MoveTestEffect`, a pass-through `Effect` constructed in the test with
a private descriptor, so no loadable module is needed and nothing is timing-dependent.

## Commands run (all output in the LOG FOLDER `logs/`, all cwd = the worktree unless noted)

| # | Command | Log | EXIT | Result |
|---|---|---|---|---|
| 1 | `cmake --build build --target DeviceCopyTest -j4` (test first written there) | `build-1.log` | 0 | built |
| 2 | `cd build/tests && ctest -R DeviceCopyTest --output-on-failure` | `test-1.log` | 8 | RED: `FAIL! : ...aMoveRefusesADeviceOnAnotherChain() '!refused.ok' returned FALSE` |
| 3 | `cmake --build build --target DeviceCopyTest zene -j4` (fix applied) | `build-2.log` | 0 | built |
| 4 | `cd build/tests && ctest -R DeviceCopyTest --output-on-failure` | `test-2.log` | 8 | the new test failed on **its own** cleanup assertion (line 441) - a test bug, diagnosed next |
| 5 | `cd build/tests && ./DeviceCopyTest aMoveRefusesADeviceOnAnotherChain -v2` | `test-3.log` | 1 | `Actual (rack.chainCount()): 2`, `Expected (chainsBefore): 1` - the test's `control.undo` of `rack.add_chain` does not remove the chain; the test was reworked to add and remove the chain through the mixer API instead |
| 6 | `cmake --build build --target DeviceCopyTest -j4` then `ctest -R DeviceCopyTest` | `build-3.log`, `test-4.log` | 0, 0 | GREEN: 1/1 passed |
| 7 | `cd build/tests && ./DeviceCopyTest aMoveRefusesADeviceOnAnotherChain aDeviceMovesWithinItsChain` | `test-5.log` | 0 | `PASS` for both |
| 8 | `git diff -- src/core/ControlCommandsDeviceCopy.cpp > .../fix.patch` | - | 0 | patch written |
| 9 | `git apply -R .../fix.patch` | - | 0 | product change reverted |
| 10 | `cmake --build build --target DeviceCopyTest -j4` then `./DeviceCopyTest aMoveRefusesADeviceOnAnotherChain` | `build-4.log`, `test-6.log` | 0, **1** | 4b RED: `FAIL! ... '!refused.ok' returned FALSE` |
| 11 | `git apply .../fix.patch` then build + run | `build-5.log`, `test-7.log` | 0, 0, 0 | 4b GREEN: `PASS` |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | **1** | `FAIL file-length NEW: new file over 500 lines: tests/src/core/DeviceCopyTest.cpp (542)` - the test was moved to `ClipEffectsTest.cpp` |
| 13 | `cmake --build build --target DeviceCopyTest ClipEffectsTest ReversibilityUndoDeviceTest -j4` | `build-6.log` | 0 | built |
| 14 | `cd build/tests && ctest -R "DeviceCopyTest\|ClipEffectsTest\|ReversibilityUndoDeviceTest" --output-on-failure` | `test-8.log` | 0 | 3/3 passed |
| 15 | `cmake --build build --target ClipEffectsTest -j4` then `./ClipEffectsTest aMoveRefusesADeviceOnAnotherChain` | `build-7.log`, `test-9.log` | 0, 0 | GREEN at the test's final home |
| 16 | `git diff -- src/core/ControlCommandsDeviceCopy.cpp > fix.patch` / `git apply -R fix.patch` | - | 0, 0 | reverted for 4b |
| 17 | build + `./ClipEffectsTest aMoveRefusesADeviceOnAnotherChain` | `build-8.log`, `test-10.log` | 0, **1** | 4b RED at the final home: `FAIL! ... (line 290)` |
| 18 | `git apply fix.patch` + build + run | `build-9.log`, `test-11.log` | 0, 0, 0 | 4b GREEN |
| 19 | `cd build/tests && ctest -R "ClipEffectsTest\|DeviceCopyTest\|ReversibilityUndoDeviceTest"` | `test-12.log` | 0 | 3/3 passed |
| 20 | `feature_check.py <worktree>` | `gates-2.log` | 0 | 8 of 8 PASS |
| 21 | `cmake --build build --target ClipEffectsTest -j4` + run (failure message now names position and step count) | `build-10.log`, `test-13.log` | 0, 0 | GREEN |
| 22 | `git diff -- src/core/... > fix.patch` / `git apply -R fix.patch` / build / run | `build-11.log`, `test-14.log` | 0, 0, 0, **1** | 4b RED, measured: `it answered position -1 and left 1 undo step(s) behind` |
| 23 | `git apply fix.patch` / build (`ClipEffectsTest zene`) / run / `ctest -R` family | `build-12.log`, `test-15.log`, `test-16.log` | 0, 0, 0, 0 | 4b GREEN; `100% tests passed out of 3` |
| 24 | `feature_check.py <worktree>` (final tree) | `gates-3.log` | 0 | `RESULT: PASS`, 8 of 8 |

`fix.patch` in the log folder is the product diff only (no test hunks), and it equals
`git diff -- src/core/ControlCommandsDeviceCopy.cpp` at the end of the run (checked with `diff`, exit 0).

## Callers and siblings checked

- `reslot()` (`:436-448`): already guards both slots; unchanged. With the fix it is now only ever called with slots
  inside the named chain.
- `pluginMove`'s own two paths: the "already there" early return (`:474`) and the move plus one undo step
  (`:475-479`) are untouched.
- `plugin.copy` / `chain.copy` / `plugin.ab` (same file): none clamps against `effects.size() - 1`.
  `pluginCopy` passes `position` to `recreateDevices`, and the placement helper `placeEffect`
  (`src/core/ControlDevicePlacement.cpp:64-73`) returns `-1` when the device is not in the chain *before* it computes
  `size() - 1`, so the same defect cannot occur there.
- GUI callers of `plugin.move`: `src/gui/shell/DeviceActionMenu.cpp:79-93` builds its address with
  `deviceAddress()` -> `chainAddress()` (`src/gui/EffectDeviceMenu.cpp:175-192`), which returns
  `{target: ch-<n>, chain: c}` for a rack chain - so Move Left / Move Right always names the chain that holds the
  device and never takes the new refusal. `src/gui/ClipEffectsDialog.cpp:261,276` and
  `src/gui/PatcherCanvas.cpp:270-281` address a target whose chain is the one resolved (`clip-<n>`, and
  `resolveControlTarget` with no `'chain'`), so their devices are in `target.chain`.
- `tests/src/gui/DevicePanelTest.cpp:1422` asserts the card's Move Right is `plugin.move`, and the test above covers
  the command's own contract; the GUI test was not changed.

## Realtime, undo and registration

- No audio-thread code is touched: `pluginMove` runs on the control thread, and the added code is one `std::find`
  over the chain's vector plus error construction on the refusal path. No allocation, lock, wait, I/O or signal is
  added to `EffectChain::processAudioBuffer` or any render path. Read from the diff, not measured with TSan (local
  TSan does not run on this box).
- Undo stays one honest step: a real move records exactly one step (test step 4 above), and a refused call records
  none (test step 2, measured on the pre-fix code as "1 undo step" and 0 after the fix).
- No control command was added and the commands snapshot is untouched, so the `ControlCommandsSnapshot` canary does
  not move. Both changed files (`src/core/ControlCommandsDeviceCopy.cpp`, `tests/src/core/ClipEffectsTest.cpp`) were
  already listed in `tests/fork-sources.txt`, so no registration list changed; the registration gates pass
  (`gates-3.log`).

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
`git apply -R fix.patch` (EXIT 0) then `cmake --build ... --target ClipEffectsTest` (EXIT 0) then
`./ClipEffectsTest aMoveRefusesADeviceOnAnotherChain` -> **EXIT 1**, `FAIL! ... it answered position -1 and left 1
undo step(s) behind` (`test-14.log`). `git apply fix.patch` (EXIT 0), rebuild (EXIT 0), same run -> **EXIT 0**,
`PASS` (`test-15.log`). The same pair was run at the test's first home before the move (`test-6.log` EXIT 1,
`test-7.log` EXIT 0).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No clock, sleep, timer, thread or retry. The seam is the live `ControlRegistry` plus the mixer API the test drives
directly (`Mixer::createChannel`, `Rack::addChain/removeChain`, `EffectChain::appendEffect/removeEffect`); the undo
evidence is `control.undo_depth`'s integer `depth`, an engine counter read before and after the call; the devices are
constructed in the test (`MoveTestEffect`), not loaded from a module, so no plugin scan or cache state is involved.
The failure message reports those counters, which is how the RED run is read.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.** See "Callers and siblings checked": `reslot` (guarded already), `pluginCopy`/`chainCopy`/`plugin.ab`
(no `size()-1` clamp; `placeEffect` returns early for a device not in the chain), the three GUI callers (all name the
chain that holds the device), and `resolveControlEffect`'s MX-102 fallback, which is the reason the defect was
reachable and is left as it is - the refusal is in the mover, not in the resolver, so `plugin.unload`/`plugin.bypass`
keep finding a rack device by its id (`aParallelChainsDeviceIsAddressedOnTheChannel` still passes, `test-16.log`).

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers that legitimately exceed it.** No data format, schema or save/load path was touched - the diff
is one function's control-flow plus a test. The refusal is keyed on the device not being in the chain the call names;
every caller that names the chain it moves in (all GUI paths, and the "already there" path) behaves exactly as
before, which is what `aDeviceMovesWithinItsChain` (moves and clamps at the end of a chain) and `ClipEffectsTest`'s
three `plugin.move` cases show, all passing in `test-16.log`. Nothing widened: `reslot` still validates slots itself.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.** Not applicable - the verdict is FIXED, and the pre-fix behaviour was reproduced (position -1, one undo step,
no move) before any change was made.

**? Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it is
not affected): `chain.apply`, `chain.bypass_all`, `chain.clean`, `chain.copy`, `chain.get_state`, `chain.list`,
`chain.receive`, `chain.remove`, `chain.rename`, `chain.save`.** The file also registers `plugin.copy`, `plugin.ab`
and `plugin.move`; the check lists the `chain.*` set because it caps the list. None of them moves a device by slot:
`chain.copy` copies a whole chain (`copyToEach` + `recreateDevices`, which appends), `chain.clean` removes bypassed
devices, `chain.receive`/`chain.apply` create devices, and the `chain.*` getters/serialisers only read. The only
slot arithmetic in this file is `plugin.move`'s clamp (fixed) and `reslot()` (already range-guarded). The
`plugin.*` family that shares `resolveControlEffect` (`plugin.bypass`, `plugin.unload`, `plugin.param_set`,
`plugin.param_get`) reaches a rack device through `effect->effectChain()`
(`src/core/ControlCommandsPlugin.cpp:365`), so it never needed the chain the call named and is unaffected.

## Other findings

- `control.undo` of `rack.add_chain` did not remove the chain on a mixer channel created by
  `Mixer::createChannel()` in the test fixture (`test-3.log`: `Actual 2, Expected 1` after a successful undo). The
  undo closure resolves the rack through `resolveRack(channelIdText, ...)` and then calls `Rack::removeChain`;
  the command itself resolved the same text through `resolveRackChannel`. Not investigated further and not fixed
  here (outside this cluster); the regression test avoids depending on it by adding and removing the chain through
  the mixer API.
- Not changed, though visible in the same run: `DeviceCopyTest::theGateAndModulationDevicesWork` skips on this
  build ("this build has no gate module"); pre-existing, not mine.
