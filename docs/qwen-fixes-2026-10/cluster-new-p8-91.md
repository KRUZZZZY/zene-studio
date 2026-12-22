FALSE-POSITIVE

# new-p8-91: `chain.save` may not be able to restore an overwritten preset

Claim: saving over an existing chain preset cannot be undone, because the
record carries only `before.previous_sha256` and a hash cannot reconstruct the
previous contents.

The undo step captures the previous preset's BYTES and writes them back. The
hash in the transaction record is an identifier of the replaced revision, not
the inverse. No product change is needed.

## Evidence (code)

- `src/core/ControlCommandsChain.cpp:125-138` - `recordStoreWrite()` registers
  ONE journal action. Its undo lambda captures `previous` (a `QByteArray`, by
  value) and calls `controlWriteFileBytes(path, previous, true, &ignored)` when
  the save replaced a file (otherwise it removes the file the save created);
  the redo lambda re-writes the captured document.
- `src/core/ControlCommandsChain.cpp:160-171` - `storeWrite()` reads the
  existing preset with `controlReadFileBytes(path, &previous, error)` BEFORE
  writing; if the file cannot be read, the save is refused and nothing is
  written. Only after a successful write does it call
  `recordStoreWrite(path, *existed, previous, bytes)`.
- `src/core/ControlReversibility.cpp:147-152` - `addUndoStep()` pushes those
  two lambdas onto the engine's own `ProjectJournal`.
- `src/core/ControlCommandsUndo.cpp:51-54` - `control.undo` is
  `ProjectJournal::undo()`: it runs the captured undo lambda. The
  `__transaction` JSON is an audit record, not the undo mechanism.
- `src/core/ControlDeviceState.cpp:265-294` - even the transaction snapshot
  carries `previous_content` and byte-exact `previous_content_base64` (bounded
  to 64 KiB) beside `previous_sha256` / `previous_truncated`, so the record does
  not contain "only the hash".
- `src/core/ControlReversibilityTableChain.cpp:74-83` - the row says the step
  "writes the revision it replaced ... back to the preset's own path"; the
  parenthetical names the hash as that revision's identifier. That wording is
  the only grain of truth in the finding; it is not a capability gap.
- Sibling path: `src/core/ControlCommandsExportPresets.cpp:109-159` implements
  the same capture/restore for the render-preset store, and
  `src/core/ControlCommandsChainEdit.cpp:313-329` captures a removed chain
  preset's bytes the same way.

## Runtime check

This build exposes no loadable chain device (`plugin.list loadable_only` is
empty, so the in-process chain fixture skips - `test-3.log`), so a temporary
in-process check (NOT committed) drove the same store-write pattern through the
sibling `export.preset_add`: create a preset, overwrite it with different
settings, `control.undo`, and compare the file bytes. It passed.

- `cmake --build build --target ControlChainPresetTest -j4` -> EXIT=0
  (`build-3.log`)
- `./build/tests/ControlChainPresetTest overwrittenPresetIsUndoneToItsPreviousBytes`
  -> EXIT=0, `PASS` (`test-4.log`)
- The temporary test was reverted (`git checkout -- tests/src/core/ControlChainPresetTest.cpp`);
  `git status --porcelain` is empty.

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-91`
  -> EXIT=0, `RESULT: PASS` (`feature-check-1.log`)

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with
   it (exit codes).* No product change exists for a false-positive verdict, so
   there is no regression test to reverse. The runtime check above ran against
   the unmodified code and passed (EXIT=0, `test-4.log`); the restore is the
   captured-bytes lambda at `ControlCommandsChain.cpp:128-137`.
2. *The test is deterministic: no wall-clock timing, sleeps or races.* The
   runtime check drove commands synchronously with fixed preset values and
   compared file bytes; it used no timing or sleeps. It was verification only
   and is not committed.
3. *The fix is at the cause and complete: every caller and sibling checked.*
   There is no fix. The sibling store writes were checked and are consistent:
   `export.preset_add` (`ControlCommandsExportPresets.cpp:136-159`) and
   `chain.remove` (`ControlCommandsChainEdit.cpp:313-329`) capture the
   replaced/removed bytes the same way.
4. *No collateral damage.* No product file changed; old projects and saved
   data load exactly as before.
5. *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows
   it.* `src/core/ControlCommandsChain.cpp:125-138` and `:160-171` (previous
   bytes captured and restored), `src/core/ControlReversibility.cpp:147-152`
   (the step is the journal action), `src/core/ControlDeviceState.cpp:265-294`
   (the snapshot also carries byte-exact previous content).

## Other findings

None.
