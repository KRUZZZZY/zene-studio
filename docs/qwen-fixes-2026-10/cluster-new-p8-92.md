FIXED

# Cluster new-p8-92: `export.preset_add` overwrite advertised an inverse that deletes instead of restoring

## Verdict: REAL (advertised-inverse half); the recorded undo step itself was already correct

The finding said `export.preset_add`'s inverse "names `before.previous_sha256` but does not state
that the replaced preset's bytes are captured", so an agent that replays the advertised inverse
after an overwrite may be unable to restore the prior preset.

Two distinct pieces:

1. **The recorded undo step already captured the bytes.** `writePresetDocument`
   (src/core/ControlCommandsExportPresets.cpp:146-157) reads `previous` via `controlReadFileBytes`
   before writing, and `recordPresetWrite` (lines 109-126) registers an undo step whose lambda
   writes `previous` back when `replaced` is true. `control.undo` therefore restored an
   overwritten preset byte-for-byte even before this fix (the Python e2e `check_apply` /
   `check_remove` in tests/control-render-presets.py exercises undo of apply/remove; the new C++
   slot below also replays the inverse successfully).

2. **The advertised inverse was wrong for overwrites.** `registerExportPresetAdd` unconditionally
   advertised `export.preset_remove` with `{name}` (was lines 316-322). For a fresh add that is
   correct; for an overwrite it is a trap: replaying it deletes the new document and loses the
   replaced revision — exactly the failure mode the finding describes. The sibling `chain.save`
   had the identical defect and was fixed in commit `975864ac1d` (cluster 3823) by branching on
   `existed`: overwrite advertises `control.undo`, fresh add advertises `chain.remove`
   (src/core/ControlCommandsChain.cpp:177-196, `storeWriteTransaction`). Its regression test
   `anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes`
   (tests/src/core/ControlChainPresetTest.cpp:685) asserts `op == "control.undo"` and replays it.
   `export.preset_add` is a sibling that was missed.

## Fix

- `src/core/ControlCommandsExportPresets.cpp` (`registerExportPresetAdd`, now lines 317-333):
  branch on `existed` exactly as `storeWriteTransaction` does — overwrite advertises
  `control.undo` with empty args; fresh add still advertises `export.preset_remove`.
- `src/core/ControlReversibilityTableExportPresets.cpp:97-100`: mechanism text now states the
  overwrite case is advertised as `control.undo` (the recorded step itself).

No product file added; both changed files are already registered (feature_check fork-sources PASS).
No control command added; no audio-thread code touched; no saved-data format change.

## Regression test

`ControlChainPresetTest::anExportPresetOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes`
(tests/src/core/ControlChainPresetTest.cpp, new slot + `#include "ControlExportPresetSupport.h"`):
adds a preset at 48000 Hz, overwrites at 44100 Hz, then reads the last `export.preset_add`
transaction's advertised inverse, verifies it names a registered command whose required args are
all present, asserts `op == "control.undo"`, replays it, and byte-compares the document against
the pre-overwrite bytes. Deterministic: no clock, sleep, thread or device dependency.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-92.r2/logs)

- RED (test only): build-1.log `cmake --build build --target ControlChainPresetTest -j4` EXIT=0;
  test-1.log `./ControlChainPresetTest anExportPresetOverwrite...` EXIT=1:
  `FAIL! ... 'op == QStringLiteral("control.undo")' returned FALSE. (the inverse is
  'export.preset_remove', not the recorded undo step that restores the bytes)`.
- GREEN: build-2.log (`--target zene ControlChainPresetTest -j4`) EXIT=0; test-2.log (slot)
  EXIT=0, Totals 3 passed.
- Full family with fix: test-3.log `ctest -R ControlChainPresetTest` EXIT=8 — 24 passed,
  4 skipped, 1 failed: the pre-existing `anOverwriteAdvertises...` chain slot failing with
  "could not create an instrument track" in this offscreen run (its siblings SKIP on the same
  condition). The new export slot PASSED in that run.
- 4b revert proof: fix.patch EXIT=0 (`git apply -R`); build-3.log EXIT=0; test-4.log
  `ctest -R ControlChainPresetTest` EXIT=8 with BOTH the new export slot FAILED
  (`export.preset_remove` advertised) and the pre-existing chain slot FAILED (same instrument
  failure) — Totals 23 passed, 2 failed. `git apply fix.patch` EXIT=0; build-4.log EXIT=0;
  test-5.log slot EXIT=0. So the new test fails without the fix and passes with it; the chain
  failure occurs with and without the fix.
- test-6.log `ctest -R "ControlChainPresetTest|ControlRenderPresets"` EXIT=8: 50% passed —
  ControlRenderPresets (e2e, incl. undo of apply/remove) passed; the only failure is the
  pre-existing chain instrument-availability failure above.
- gate-1.log: `feature_check.py` EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## Self-check

- "Is the verdict backed by evidence?" Yes — RED test-1.log shows the advertised inverse is
  `export.preset_remove` on overwrite; code at ControlCommandsExportPresets.cpp:109-157 shows the
  recorded step captures `previous` bytes, so the defect is the advertised inverse, matching the
  finding's "may not be able to restore".
- "Deterministic test, fails without / passes with?" Yes — test-1.log EXIT=1 pre-fix,
  test-2/test-5.log EXIT=0 post-fix; 4b revert test-4.log shows the slot FAILED with the fix
  reverted. No sleeps/timing/races; the preset store is isolated via `ConfigManager::setWorkingDir`
  in `initTestCase`.
- "Cause and completeness — siblings checked?" `chain.save` already branches (commit 3823);
  `export.preset_remove`'s inverse (`export.preset_add` with the document's values, lines 484-496)
  is genuinely replayable and rebuilds the document, so it is unchanged. No other caller of
  `writePresetDocument`/`recordPresetWrite` exists (fff multi_grep: single call site).
- "Collateral?" Fresh-add behaviour unchanged (still advertises `preset_remove`). No schema,
  file-format or command changes. The pre-existing `ControlChainPresetTest` chain-slot failure in
  this environment is unrelated and also occurs with the fix reverted (test-4.log).
- "Gates?" feature_check.py RESULT: PASS, EXIT=0 (gate-1.log). submit_check.py (submit-1.log)
  EXIT=0, RESULT: PASS - submit, no FAILs.
- "Sibling commands in the changed file?" ControlCommandsExportPresets.cpp registers
  export.preset_list (read-only; unchanged), export.preset_add (fixed here), export.preset_apply
  (advertises itself with the previous name/settings — replayable and correct; unchanged),
  export.preset_remove (advertises export.preset_add with the removed document's values plus a
  note — genuinely replayable; unchanged). export.get_settings, export.set_dither,
  export.set_loudness_report and export.set_src_quality live in other files and are not touched
  by this change; none writes a preset document, so none shares the overwritten-bytes pattern
  fixed here. The chain.save sibling (ControlCommandsChain.cpp) already branches the same way
  (commit 975864ac1d) and was used as the model.

## Other findings

- None.
