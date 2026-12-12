FIXED

# Cluster 5715 — several undoable mixer changes omit transaction metadata

## Verdict evidence

The finding named three handlers. On this branch they split:

- **Mixer snapshots — already fixed.** `mixer.snapshot_store`, `mixer.snapshot_recall` and
  `mixer.snapshot_remove` already return a `__transaction` payload naming `control.undo` with a
  non-empty before-state (`src/core/ControlCommandsMixerSnapshots.cpp:146-147`,
  `:167-168`, `:192-193`; fixed by cluster new-p12-22, commit `c578939019`). Their records are
  asserted by `ProjectStateTest::verifyLastUndoTransaction` (`tests/src/core/ProjectStateTest.cpp:64-74`,
  called at `:108`, `:117`, `:173`), which passed before and after this change
  (`test-1-baseline-family.log`, `test-3-green-projectstate.log`, `test-8-green2-projectstate.log`, all EXIT 0).
- **`mixer.crossfader` — still real, fixed here.** `crossfader()` recorded undo steps (a closure
  for `position` in `setCrossfaderPosition`, `src/core/ControlCommandsMixerMeters.cpp:146`, and a
  model checkpoint for `side` at `:166`) but returned no `__transaction`. The registry therefore
  synthesized its empty fallback record (`src/core/ControlRegistry.cpp:637-655`: empty `before`,
  empty `inverse`, `reversible` true only because a journal step exists), so a caller reading
  `control.transactions` could not see the previous position/side. Every sibling in the family
  (`mixer.set_many`, `mixer.set_strip`, the three snapshot commands, `mixer.rename_channel`)
  supplies the payload; crossfader was the outlier.
- **`mixer.solo_mode` — still real, fixed here.** `soloMode()` recorded the same kind of undo step
  (`addUndoStep` at `src/core/ControlCommandsMixerStrip.cpp:337`) and likewise returned no payload.

### Fix

- `src/core/ControlCommandsMixerMeters.cpp` (`crossfader`, `:151-191`): captures the previous
  position and (for a named channel) the previous side before mutating, and when the call actually
  changed either, attaches
  `transactionPayload({position[, channel, side]}, "control.undo", {}, true, "action checkpoint: …")`.
  A report-only call (no `position`, no `side`) and a same-value call attach nothing, matching the
  family's no-op contract (`changedNothing`, `src/core/ControlRegistry.cpp:336-346`, records nothing
  for them anyway) and the existing test that a report leaves the count unchanged.
- `src/core/ControlCommandsMixerStrip.cpp` (`soloMode`, `:329-356`): when the mode actually
  switches, attaches the payload with `before.mode` = the previous mode. A report and a same-mode
  call attach nothing.
- `src/core/ControlReversibilityTableDevices.cpp:284`: the `mixer.crossfader` contract row's
  mechanism now states the action-checkpoint text the handler records (its old text,
  "closure plus a model journal step", described the pre-fix shape). Class and reversibility are
  unchanged (`true_inverse`, true), so the A16 histogram is untouched; `ReversibilityContractTest`
  — which checks every row has a justification and the documented counts — passed
  (`test-5-green-contract.log`, EXIT 0). `mixer.solo_mode`'s row already stated exactly this
  mechanism (`src/core/ControlReversibilityTableMixing.cpp:78-80`), so it needed no edit.

No new command was added (the ControlCommandsSnapshot canary is untouched); no project format
changed (the `__transaction` key is stripped by the registry into `control.transactions` only,
`src/core/ControlRegistry.cpp:580` via `finishResult`); nothing here runs on the audio thread
(QJson construction on the UI thread, like every sibling handler); undo stays one honest step —
the payloads only describe the steps the handlers already recorded.

### Test-file split (file-length gate)

`tests/src/core/MixerStripTest.cpp` sat at exactly 500 code lines; the new solo-mode slot pushed
it to 538 and the gate failed (`gate-1-feature-check.log`, EXIT 1, "NEW: new file over 500 lines:
tests/src/core/MixerStripTest.cpp (538)"). The established remedy is a Parts split (as
`HardwareIoTestParts2.h`): the file's last five slots moved verbatim to the new
`tests/src/core/MixerStripTestParts2.h` as out-of-line definitions — declared in-class in
`MixerStripTest.cpp`, defined after the class closes, included once — registered in
`tests/fork-sources.txt` in the same commit, ending with a newline. No assertion was changed;
`file-length-gate.sh --check` then passed (`gate-2-filelength.log`, EXIT 0) and the full
`feature_check.py` passed (`gate-3-feature-check.log`, EXIT 0).

## Regression tests

- `MixerCrossfaderPositionTest::aMutatingCrossfaderCallRecordsItsTransaction` — moves the
  crossfader, asserts the newest record's command, non-empty `before.position` (the previous
  value), `inverse.op == control.undo`, `reversible`, and the exact mechanism; then asserts a
  report-only call adds no record.
- `MixerCrossfaderPositionTest::aCrossfaderSideCallRecordsItsTransaction` — puts channel 2 on
  side A, asserts `before.channel`/`before.side` (the previous side), inverse, reversible, mechanism.
- `MixerStripTest::aSoloModeSwitchRecordsItsTransaction` — switches exclusive → additive, asserts
  `before.mode == "exclusive"`, inverse, reversible (the mode is switched back before asserting,
  so a failure cannot cascade into the later solo tests).

All three read the records back through `control.transactions` — the stream a client sees — and
use no clocks, sleeps or races.

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5715.r1/logs/`. `ctest` always ran from
`build/tests` (a `ctest` run from the worktree root is refused by the bunny guard, EXIT 97 —
`test-1` attempt in the log folder is that refusal; the accepted runs below are from `build/tests`).

| Command | Log | EXIT |
|---|---|---:|
| `cmake --build build --target zene MixerCrossfaderPositionTest MixerStripTest ProjectStateTest -j4` (baseline) | `build-1-baseline.log` | 0 |
| `ctest -R MixerCrossfaderPositionTest --output-on-failure` (baseline family) | `test-1-baseline-family.log` | 0 |
| `cmake --build build --target MixerCrossfaderPositionTest MixerStripTest -j4` (new tests, no fix) | `build-2-red-tests.log` | 0 |
| `ctest -R MixerCrossfaderPositionTest --output-on-failure` (RED) | `test-2-red-crossfader.log` | 8 — `aMutatingCrossfaderCallRecordsItsTransaction` failed at the empty-`before` assertion; `aCrossfaderSideCallRecordsItsTransaction` failed on `before.channel` |
| `ctest -R MixerStripTest --output-on-failure` (RED) | `test-2-red-strip.log` | 8 — `aSoloModeSwitchRecordsItsTransaction` failed at the empty-`before` assertion (plus cascade failures from the mode being left additive, since fixed by restoring before asserting) |
| `cmake --build build --target zene MixerCrossfaderPositionTest MixerStripTest ProjectStateTest -j4` (with fix) | `build-3-green.log` | 0 |
| `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` / `ProjectStateTest` (GREEN) | `test-3-green-*.log` | 0 / 0 / 0 |
| `git diff -- src/core/ControlCommandsMixerMeters.cpp src/core/ControlCommandsMixerStrip.cpp src/core/ControlReversibilityTableDevices.cpp > …/fix.patch && git apply -R …/fix.patch` | — | 0 / 0 |
| `cmake --build build --target zene MixerCrossfaderPositionTest MixerStripTest -j4` (reversed) | `build-4-reversed.log` | 0 |
| `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` (reversed RED) | `test-4-reversed-red-*.log` | 8 / 8 — only the new metadata assertions fail; no cascade |
| `git apply …/fix.patch` | — | 0 |
| `cmake --build build --target zene MixerCrossfaderPositionTest MixerStripTest ProjectStateTest MixerToolsTest WideDiscreteBusTest ReversibilityContractTest -j4` (restored, wider family) | `build-5-restored.log` | 0 |
| `ctest -R` each of `MixerCrossfaderPositionTest`, `MixerStripTest`, `ProjectStateTest`, `MixerToolsTest`, `WideDiscreteBusTest`, `ReversibilityContractTest` | `test-5-green-*.log` | 0 each |
| `python3 …/feature_check.py <worktree>` (first) | `gate-1-feature-check.log` | 1 — `file-length FAIL: MixerStripTest.cpp (538)`; all other gates PASS |
| `bash tests/file-length-gate.sh --check` (after the Parts split) | `gate-2-filelength.log` | 0 |
| `cmake --build build --target MixerStripTest -j4` (split) | `build-7-strip-split2.log` | 0 |
| `ctest -R MixerStripTest` (split) | `test-6-green-strip-split.log` | 0 |
| `python3 …/feature_check.py <worktree>` (final) | `gate-3-feature-check.log` | 0 — all 8 gates PASS |
| `git diff -- <product files> > …/fix.patch && git apply -R …/fix.patch`, rebuild, `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` (final-tree RED proof) | `build-8-reversed2.log`, `test-7-reversed2-red-*.log` | diff 0, reverse 0, build 0, tests 8 / 8 |
| `git apply …/fix.patch`, rebuild, `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` / `ProjectStateTest` (final GREEN) | `build-9-restored2.log`, `test-8-green2-*.log` | apply 0, build 0, tests 0 / 0 / 0 |
| `python3 …/submit_check.py <worktree> 5715` (first) | `submit-check-1.log` | 1 — `fork-sources`/`all-sources-reproduce` FAIL (the new Parts header was missing from the derived `tests/all-sources.txt`) and `complexity` FAIL (`crossfader` at CCN 16 in the fixed handler) |
| Fix: transaction block split into `addCrossfaderTransaction` (`ControlCommandsMixerMeters.cpp`); `tests/all-sources.txt` regenerated per its header recipe (one inserted line, `MixerStripTestParts2.h`; the derived list then reproduces exactly) | `build-10-ccn-fix.log`, `test-9-green3-*.log` | build 0; `MixerCrossfaderPositionTest` 0; `MixerStripTest` 0 |
| `bash tests/complexity-gate.sh --check` | `gate-4-complexity.log` | 0 — PASS, `crossfader` no longer over target |
| `git diff be86a89e2f -- <product files> > …/fix.patch && git apply -R …/fix.patch`, rebuild, `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` (post-refactor RED proof) | `build-11-reversed3.log`, `test-10-reversed3-red-*.log` | diff 0, reverse 0, build 0, tests 8 / 8 |
| `git apply …/fix.patch`, rebuild, `ctest -R MixerCrossfaderPositionTest` / `MixerStripTest` / `ProjectStateTest` (post-refactor GREEN) | `build-12-restored3.log`, `test-11-green3-*.log` | apply 0, build 0, tests 0 / 0 / 0 |

## Self-check

- **Decision with evidence:** snapshots ALREADY-FIXED (commit `c578939019`; current code at
  `ControlCommandsMixerSnapshots.cpp:146-147,167-168,192-193`, asserted by
  `ProjectStateTest.cpp:64-74`); crossfader and solo_mode REAL until this fix (handlers at
  `ControlCommandsMixerMeters.cpp:151` / `ControlCommandsMixerStrip.cpp:329` recorded undo steps
  with no payload, leaving the registry's empty fallback at `ControlRegistry.cpp:637-655`).
- **Deterministic regression test:** three new slots (above) fail without the product change
  (EXIT 8, `test-7-reversed2-red-*.log`) and pass with it (EXIT 0, `test-8-green2-*.log`); no
  timing, sleeps or races — state is set directly and read back through `control.transactions`.
- **Fix at the cause, siblings consistent:** the payloads are returned by the two handlers that
  omitted them, in the same shape as `mixer.set_many` (`ControlCommandsMixerStrip.cpp:154-155`),
  `mixer.set_strip` (`:304-305`), the snapshot trio and `mixer.rename_channel`
  (`ControlCommandsMixerRename.cpp:86-88`); the crossfader contract row's mechanism text was
  aligned with its handler. A grep for remaining payload-less undoable mixer handlers in these
  files found none needing one: `mixer.clear_clips` is `not_mutating` by contract, and
  `monitor.control_room` / `browser.preview_output` write no journal step.
- **No collateral damage:** wire results are unchanged (`__transaction` is stripped by the
  registry before replying); saved projects are untouched; a report-only or same-value call
  records nothing, exactly as `changedNothing` already required. Local TSan does not run on this
  box (per the brief), so thread-safety is argued, not measured: both handlers run on the UI
  thread like every command handler, and the payload construction allocates only there.
- **Realtime/undo/commands:** no new command; no audio-thread allocation, lock or log (the
  crossfader values are plain atomics read on the UI thread, as before); undo remains the one
  recorded step per call, now described.
- **Registration and gates:** the one new file (`MixerStripTestParts2.h`) is in both
  `tests/fork-sources.txt` and the derived `tests/all-sources.txt` in this commit (the latter
  regenerated by its header recipe; it reproduces exactly). The first `submit_check.py` run
  (`submit-check-1.log`, EXIT 1) failed on that missing derived entry and on `crossfader`'s CCN
  (16 after the payload block was added inline); the block was split into
  `addCrossfaderTransaction` (`ControlCommandsMixerMeters.cpp:151-170`), after which
  `complexity-gate.sh --check` passes (`gate-4-complexity.log`, EXIT 0) and the final
  `feature_check.py` reports all PASS.
- **Sibling commands in the changed files (`app.*`, `arrangement.*` rows named by the check):**
  `ControlCommandsMixerMeters.cpp` registers `mixer.send_meters`, `mixer.eq_compare`,
  `monitor.control_room`, `mixer.crossfader` (fixed) and `browser.preview_output`;
  `ControlCommandsMixerStrip.cpp` registers `mixer.set_strip`, `mixer.strip_get`,
  `mixer.solo_mode` (fixed), `mixer.clear_clips` and `mixer.set_many`. None of the others records
  an undo step: the two reads and `mixer.clear_clips` write no project state
  (`RC::NotMutating` rows), `monitor.control_room` writes only preferences for what the speakers
  get (`ControlReversibilityTableDevices.cpp:283`), and `browser.preview_output` writes only a
  config preference (`:285`) — so none needs a transaction payload, and their behaviour is
  unchanged. The `app.*`/`arrangement.*` commands live in other files this change does not touch.
