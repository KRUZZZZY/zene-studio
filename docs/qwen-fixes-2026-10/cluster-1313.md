FIXED

1313: FIXED

## Evidence

The finding had two parts. The behavioural part — a `plugin.ab` store recorded no undo step, so undo
skipped past it and left the stored settings in the slot — was already fixed on this branch, and the
row-description part was not. Both are pinned down below.

Behaviour (already on this branch):

- `src/core/ControlCommandsDeviceCopy.cpp:421-433`: the `store` branch of `pluginAb` captures
  `const AbSlots before = pair`, calls `storeSlot`, sets `pair.onB`, and — only when
  `!sameAbSlots(before, pair)` — records one undo step:
  `addUndoStep([recorded, before]() { restoreSlots(recorded, before); },
  [recorded, after = pair]() { restoreSlots(recorded, after); })`.
  `restoreSlots` (`:342-349`) finds the device again via `findRecorded` (chain, slot, plugin name)
  and rebinds the slot owner with `claimAbSlots`, so the step also works after the device was
  unloaded and recreated.
- `recallState` (`:365-375`) records the same shape for recall/toggle: settings document plus
  `slotsBefore`/`slotsAfter`, so a toggle's store-into-current-slot is undone by the same step.
- Landed by commit `223cd64ed9` ("fix(devices): plugin.ab store changed the slots without an undo
  step", with `DeviceCopyTest::aStoredSlotIsUndone`) and refined by `0dcbe31b0f` (recorded-device
  resolver instead of the stale numeric id) and `693d574b76`/`b170c75593` (no step for an unchanged
  store). `git log --oneline -- src/core/ControlCommandsDeviceCopy.cpp` shows all three on this branch.
- RED proof that the existing test catches the original bug: with the store branch's `addUndoStep`
  temporarily removed (and `restoreSlots`/`sameAbSlots` marked `[[maybe_unused]]` so `-Werror` allows
  the temporary build — the same workaround cluster-new-p16-9 recorded), `DeviceCopyTest
  aStoredSlotIsUndone` failed exactly as the finding describes: undo left `has_a` true. Restored with
  `git checkout -- src/core/ControlCommandsDeviceCopy.cpp`.

Row description (fixed here):

- `src/core/ControlReversibilityTableDevices.cpp:45-48` previously said only "the recorded undo step
  puts the device's previous settings document back". That describes recall/toggle, not a store,
  whose step puts the previous A/B slots back. The row now reads: "action checkpoint: the recorded
  undo step puts the device's previous settings document back for a recall or toggle, and the previous
  A/B slots back for a store". The class (`TrueInverse`) and `reversible: true` were already correct
  once the code above landed; only the mechanism text lagged it.
- Regression test `DeviceAbUndoTest::theAbRowDescribesTheStoreInverse`
  (`tests/src/core/DeviceAbUndoTest.cpp:282-296`) looks the row up in `ReversibilityTable` and asserts
  it is reversible and that its mechanism mentions both the settings document and the slots. It lives
  in `DeviceAbUndoTest.cpp` because `DeviceCopyTest.cpp` is at the 500-line file-length gate (the same
  reason that companion file was created in `0dcbe31b0f`); an first placement there failed the gate
  at 505 lines (see `logs/gates-1.log`).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/1313.r1/logs/`.

- Behaviour RED (temporary removal of the store undo step, then restored):
  - `cmake --build build --target DeviceCopyTest -j4` — EXIT=2 (`build-2-red-temporary-revert.log`,
    unused-helper `-Werror` as expected), then EXIT=0 after the temporary `[[maybe_unused]]` marks
    (`build-3-red-temporary-revert.log`).
  - `./DeviceCopyTest aStoredSlotIsUndone` (from `build/tests`) — EXIT=1 (`test-2-red-temporary-revert.log`):
    `FAIL! '!after.value("has_a").toBool()' returned FALSE` at `DeviceCopyTest.cpp(305)`.
  - `git checkout -- src/core/ControlCommandsDeviceCopy.cpp` — EXIT=0.
- Row-text RED/GREEN (procedure 4b, product file `src/core/ControlReversibilityTableDevices.cpp`):
  - `cmake --build build --target DeviceAbUndoTest -j4` — EXIT=0 (`build-8-green-abundo.log`);
    `./DeviceAbUndoTest theAbRowDescribesTheStoreInverse` — EXIT=0 (`test-8-green-row2.log`).
  - `git diff -- src/core/ControlReversibilityTableDevices.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` — EXIT=0;
    rebuild — EXIT=0 (`build-9-red-row2.log`);
    `./DeviceAbUndoTest theAbRowDescribesTheStoreInverse` — EXIT=1 (`test-9-red-row2.log`):
    `FAIL! 'row->mechanism.contains(QStringLiteral("slot"))' returned FALSE`.
  - `git apply .../logs/fix.patch` — EXIT=0; rebuild — EXIT=0 (`build-10-green-final2.log`);
    `./DeviceAbUndoTest theAbRowDescribesTheStoreInverse` — EXIT=0 (family run below).
- Family GREEN:
  `ctest -R 'DeviceCopyTest|DeviceAbUndoTest|ReversibilityContractTest|ReversibilityUndoDeviceTest' --output-on-failure`
  from `build/tests` — EXIT=0, 4/4 passed (`test-10-green-family2.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` —
  first run EXIT=1 on file-length only (test first placed in `DeviceCopyTest.cpp`, 505 lines;
  `gates-1.log`), final run EXIT=0, all eight gates PASS (`gates-2.log`).

## Self-check

- Regression test fails without the product change, passes with it: the row test
  `DeviceAbUndoTest::theAbRowDescribesTheStoreInverse` exited 1 with the row patch reverse-applied
  (`test-9-red-row2.log`) and 0 with it applied (`test-8-green-row2.log`, family in
  `test-10-green-family2.log`). The behavioural half was proven the same way against the pre-existing
  branch code: removing the store undo step made `DeviceCopyTest::aStoredSlotIsUndone` exit 1
  (`test-2-red-temporary-revert.log`); the branch code as-is passes the whole family (EXIT=0).
- Deterministic: both tests drive commands in explicit order on a loaded effect
  (`DeviceAbUndoTest` helpers) or read the static contract table; no wall-clock, sleeps or races.
  The row test needs no engine device at all.
- Fix at the cause, siblings checked: the only product change is the `plugin.ab` row's mechanism text
  in `ControlReversibilityTableDevices.cpp`. Its siblings in that file (plugin.copy, chain.copy,
  plugin.organise, plugin.replace, plugin.slice_*, plugin.prefer_format, …) are untouched and their
  rows already describe their own steps; `ReversibilityContractTest` (every row names a registered
  command and vice versa) passed. The `plugin.ab` siblings in
  `ControlCommandsDeviceCopy.cpp` (recall, toggle, get) were audited in code, not changed:
  recall/toggle go through `recallState`'s recorded step (`:365-375`), an unchanged store records no
  step (`sameAbSlots` guard, `:426`), and `get` mutates nothing. No command was added, removed or
  re-registered, so `commands_snapshot.json` does not move (the mechanism string does not appear in
  it; verified by reading the `plugin.ab` entry).
- No collateral damage: no project/save format, schema or handler behaviour changed — one descriptive
  string in the reversibility table. Old projects load exactly as before; `ReversibilityContractTest`
  and `ReversibilityUndoDeviceTest` passed (EXIT=0, `test-10-green-family2.log`).
- Audio thread / undo honesty: the change is a string literal in a static table; nothing was added to
  any render/process path, and no new undo step exists — the row now describes the step the handlers
  already recorded. Undo stays one honest step per `plugin.ab` call, as `aStoredSlotIsUndone` and
  `DeviceAbUndoTest` already proved.
- Sibling rows named by the submit check (`app.about`, `app.ask`, `app.help`, `app.online_help`,
  `app.task_cancel`, `app.tasks`, `app.tour`, `app.tours`, `app.update_check_get`,
  `app.update_check_run`, `app.update_check_set`, `app.version`, `app.whats_new`,
  `arrangement.fit_tracks`, `arrangement.get_state`, and the rest of the table): only the `plugin.ab`
  row's mechanism string changed in `ControlReversibilityTableDevices.cpp`; every other row is
  byte-identical (`git diff` shows one hunk), so none of those commands is affected.
- ALREADY-FIXED half, with the code that shows it: the behavioural fix cited above
  (`ControlCommandsDeviceCopy.cpp:421-433`, commit `223cd64ed9` plus `0dcbe31b0f` refinement) — see
  Evidence. The remaining defect was the row text, fixed here.

## Other findings

- The handler description registered in `ControlCommandsDeviceCopy.cpp:586-589` still says "a recall
  or toggle is one undo step", omitting that a changed store is one too. Left unchanged here: that
  text is captured in `tools/mcp-zene-control/zene_control/commands_snapshot.json`, and this job is a
  bug fix that should not move the snapshot canary. Worth a follow-up if the snapshot is regenerated
  for another reason.
