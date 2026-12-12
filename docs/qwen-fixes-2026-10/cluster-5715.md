FIXED

# Cluster 5715 — several undoable mixer changes omit transaction metadata

## Verdict evidence

The finding named three handlers. On this branch they split:

- **Mixer snapshots — already fixed.** `mixer.snapshot_store`, `mixer.snapshot_recall` and
  `mixer.snapshot_remove` already return a `__transaction` payload naming `control.undo` with a
  non-empty before-state (`src/core/ControlCommandsMixerSnapshots.cpp:146-147`,
  `:167-168`, `:192-193`; fixed by cluster new-p12-22, commit `c578939019`, an ancestor of
  HEAD). Their records are asserted by `ProjectStateTest::verifyLastUndoTransaction`
  (`tests/src/core/ProjectStateTest.cpp:64-74`, called at `:108`, `:117`, `:173` before this
  round, renumbered by the added slot in this round), which passed before and after the fix.
- **`mixer.crossfader` — real, fixed in round 1.** `crossfader()` recorded undo steps (a closure
  for `position` in `setCrossfaderPosition`, `src/core/ControlCommandsMixerMeters.cpp:146`, and a
  model checkpoint for `side`) but returned no `__transaction`, so the registry synthesized its
  empty fallback record and a caller reading `control.transactions` could not see the previous
  position/side. `addCrossfaderTransaction` (`ControlCommandsMixerMeters.cpp:151-171`, called at
  `:198`) now attaches `transactionPayload({position[, channel, side]}, "control.undo", {}, true,
  "action checkpoint: …")` when the call actually changed the position and/or the side.
- **`mixer.solo_mode` — real, fixed in round 1.** `soloMode()`
  (`src/core/ControlCommandsMixerStrip.cpp:329-355`) recorded an undo step and returned no
  payload; a mode switch now attaches the payload with `before.mode` = the previous mode and the
  same mechanism text. `src/core/ControlReversibilityTableDevices.cpp:284`'s crossfader contract
  row mechanism was aligned with its handler (class and reversibility unchanged).

No new command was added (the ControlCommandsSnapshot canary is untouched); no project format
changed (the `__transaction` key is stripped by the registry into `control.transactions` only);
nothing here runs on the audio thread; undo stays one honest step — the payloads only describe
the steps the handlers already recorded. A report-only or same-value call records nothing,
matching the family's no-op contract.

## Round 2: test relocation (product code unchanged)

Round 1 was sent back by the external diagnostic check: the `MixerStripTestParts2.h` split it
introduced was not accepted. Per that instruction, in this round the Parts split is reversed
while the product fix is kept byte-for-byte:

- `tests/src/core/MixerStripTest.cpp` restored from base `be86a89e2f`: `git diff be86a89e2f --
  tests/src/core/MixerStripTest.cpp` is 0 bytes, so the five moved slots are back verbatim and
  nothing is lost; the `#include "MixerStripTestParts2.h"` is gone with the split.
- `tests/src/core/MixerStripTestParts2.h` deleted, together with its lines in
  `tests/fork-sources.txt` and `tests/all-sources.txt`.
- Only the new solo-mode transaction slot moved, into `tests/src/core/ProjectStateTest.cpp`
  (`aSoloModeSwitchRecordsItsTransaction`, `:183`), which already has `run()` and
  `verifyLastUndoTransaction` (`:64-74`) — the same home the snapshot trio's transaction
  assertions use (the p21-93 precedent). It asserts `before.mode == "exclusive"`, the
  `control.undo` inverse, reversibility (via the helper) and the exact mechanism text, and puts
  the mode back before asserting the details so a failure cannot cascade.

## Regression tests

- `MixerCrossfaderPositionTest::aMutatingCrossfaderCallRecordsItsTransaction` — before-state,
  inverse, reversible, mechanism; a report-only call adds no record.
- `MixerCrossfaderPositionTest::aCrossfaderSideCallRecordsItsTransaction` — before channel/side.
- `ProjectStateTest::aSoloModeSwitchRecordsItsTransaction` — `before.mode`, inverse, reversible,
  mechanism (moved here in round 2 from `MixerStripTest`).

All read the records back through `control.transactions`; no clocks, sleeps or races.

## Commands and exit codes (round 2 logs in `5715.r2/logs/`)

| Command | Log | EXIT |
|---|---|---:|
| `git show be86a89e2f:tests/src/core/MixerStripTest.cpp > tests/src/core/MixerStripTest.cpp` + `git diff be86a89e2f -- tests/src/core/MixerStripTest.cpp \| wc -c` | — | 0 (diff 0 bytes) |
| `cmake --build build --target zene MixerCrossfaderPositionTest MixerStripTest ProjectStateTest -j4` (relocated slot, fix in) | `build-1-green.log` | 0 |
| `ctest -R ProjectStateTest` / `MixerStripTest` / `MixerCrossfaderPositionTest` (GREEN, from `build/tests`) | `test-1-green-*.log` | 0 / 0 / 0 |
| `git diff be86a89e2f -- <3 product files> > fix.patch && git apply -R fix.patch`, rebuild | `build-2-reversed.log` | diff 0, reverse 0, build 0 |
| `ctest -R ProjectStateTest` / `MixerCrossfaderPositionTest` (RED) / `MixerStripTest` (base file) | `test-2-red-*.log` | 8 / 8 / 0 — only the new metadata assertions fail in ProjectStateTest (empty `before` at `ProjectStateTest.cpp:72`, `before.mode` at `:192`) |
| `git apply fix.patch`, rebuild, `ctest -R` the three families (GREEN) | `build-3-restored.log`, `test-3-green-*.log` | apply 0, build 0, tests 0 / 0 / 0 |
| `python3 …/feature_check.py <worktree>` (before committing the deletion) | `gate-1-feature-check.log` | 1 — `fork-sources`/`all-sources-reproduce` still derive `MixerStripTestParts2.h` from the committed round-1 diff while the deletion is uncommitted |
| `python3 …/feature_check.py <worktree>` (after commit `df20322f0a`) | `gate-2-feature-check.log` | 0 — all 8 gates PASS (6 changed files vs base) |
| `python3 …/submit_check.py <worktree> 5715` (after commit) | `submit-check-1.log` | 0 — `RESULT: PASS - submit`, working tree clean |

Round 1's RED/GREEN proofs and wider family runs (MixerToolsTest, WideDiscreteBusTest,
ReversibilityContractTest) are in the `5715.r1/logs/` folder and unchanged by this round, which
touches no product code.

## Self-check

- **Decision with evidence:** snapshots ALREADY-FIXED (commit `c578939019`; current code at
  `ControlCommandsMixerSnapshots.cpp:146-147,167-168,192-193`, asserted by
  `ProjectStateTest.cpp:64-74`); crossfader and solo_mode REAL until the round-1 fix (handlers
  recorded undo steps with no payload, leaving the registry's empty fallback).
- **Deterministic regression test:** the relocated slot fails without the product change
  (EXIT 8, `test-2-red-projectstate.log` — only that slot fails) and passes with it (EXIT 0,
  `test-3-green-projectstate.log`); no timing, sleeps or races — state is set directly and read
  back through `control.transactions`.
- **Fix at the cause, siblings consistent:** product code is unchanged in round 2
  (`git diff be86a89e2f -- src/core/` is exactly the round-1 diff: the two handlers plus the
  crossfader contract row). The payloads match `mixer.set_many`
  (`ControlCommandsMixerStrip.cpp:154-155`), `mixer.set_strip` (`:304-305`), the snapshot trio
  and `mixer.rename_channel`. No payload-less undoable mixer handler remains needing one:
  `mixer.clear_clips` is not-mutating by contract, and `monitor.control_room` /
  `browser.preview_output` write no journal step.
- **No collateral damage:** `__transaction` is stripped by the registry before replying; saved
  projects are untouched; a report-only or same-value call records nothing. The restored
  `MixerStripTest.cpp` is byte-identical to base (0-byte diff) and passes against both product
  states (EXIT 0 in `test-2-red-strip-base.log` and `test-3-green-strip.log`), so the reversal
  loses nothing. Local TSan does not run on this box, so thread-safety is argued: both handlers
  run on the UI thread like every command handler.
- **Realtime/undo/commands:** no new command; no audio-thread allocation, lock or log; undo
  remains the one recorded step per call, now described.
- **Registration and gates:** no new file this round — `MixerStripTestParts2.h` and its two
  manifest lines are deleted, restoring both lists to their base content
  (`git diff be86a89e2f -- tests/fork-sources.txt tests/all-sources.txt` is empty). The first
  round-2 `feature_check.py` run (EXIT 1, `gate-1-feature-check.log`) still derived the deleted
  header from the committed round-1 diff because the deletion was uncommitted; the commits
  carrying this round put the deletion into that same diff.
- **Sibling commands in the changed files:** `ControlCommandsMixerMeters.cpp` registers
  `mixer.send_meters`, `mixer.eq_compare`, `monitor.control_room`, `mixer.crossfader` (fixed)
  and `browser.preview_output`; `ControlCommandsMixerStrip.cpp` registers `mixer.set_strip`,
  `mixer.strip_get`, `mixer.solo_mode` (fixed), `mixer.clear_clips` and `mixer.set_many`. None
  of the others records an undo step, so none needs a transaction payload, and their behaviour
  is unchanged. The `app.*`/`arrangement.*` commands named by the check live in other files
  this change does not touch.
- **External check result:** round 1 was sent back by the external diagnostic check, which
  instructed exactly this relocation (reverse the Parts split, byte-identical
  `MixerStripTest.cpp`, solo-mode slot into `ProjectStateTest.cpp`, product code unchanged);
  that instruction is implemented above and re-verified with fresh RED/GREEN runs in
  `5715.r2/logs/`. Post-commit external checks on this round: `feature_check.py` EXIT 0, all
  8 gates PASS (`gate-2-feature-check.log`); `submit_check.py … 5715` EXIT 0,
  `RESULT: PASS - submit` (`submit-check-1.log`).
