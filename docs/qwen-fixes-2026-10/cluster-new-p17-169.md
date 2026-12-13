FIXED

Cluster new-p17-169: MTS-ESP could report success while continuing to publish an old table.
Round 3 is a cleanup-and-prove pass over round 2 (see "Round 3" below); the product
fix itself is unchanged. Round 2 addressed the round-1 review: undo/redo of a mutation that automatically
disarmed the master, and regression coverage that exercises the armed transitions
on a host without libMTS.so via a controllable-backend seam.

## Verdict evidence (REAL, fixed)

Pre-fix code, seen in round 1 at `src/core/SessionTuningMtsEsp.cpp:89-111`
(historical numbering): `setMtsMaster(true)` registered the master, set
`m_masterEnabled = true`, called `publishToMtsEsp()` ignoring its silent drop,
and returned `true`. And `publishToMtsEsp()` (`:125-139` historical) returned
without publishing whenever any entry was not `> 0.0` — the unmapped-key marker —
leaving the previously published table (or none) with clients while
`mts.get_state` reported `mts_master: true`. Every table mutation funnels through
`commit()` -> `publishToMtsEsp()` (`src/core/SessionTuning.cpp:295`;
scale/keymap loaders `src/core/SessionTuningScala.cpp:421,471`), so loading a
keymap with unmapped keys while armed hit the same silent path.

Round-1 fix (already on this branch): arm refuses holed tables, a failed publish
brings the master down, `mts_unmapped_keys` is reported. Round-1 review gaps,
both fixed in round 2 below: (a) that auto-disarm was a publish side effect not
in the table snapshot, so undoing the holed mutation restored the table but left
the master down; (b) the regression's armed branch required a real libMTS.so,
so on this host it never ran.

## Fix

Round 1 (unchanged in round 2):

- `src/core/SessionTuningMtsEsp.cpp` (`setMtsMaster`): arming checks the current
  table FIRST (before the library probe) and refuses holed tables naming the
  unmapped count/first key, writing nothing; the publish result is honoured.
- `publishToMtsEsp()` (returns bool): a failed publish over unmapped keys
  deregisters the master and clears `m_masterEnabled`, so armed implies the
  current table is the published one — covering every `commit()` caller.
- Reporting: `unmapped_keys` / `mts_unmapped_keys` in `mtsEspJson()` /
  `fullState()`, declared in the `mts.get_state` and `mts.master_set` result
  schemas (`src/core/ControlCommandsMts.cpp`). Header contracts in
  `include/SessionTuning.h`.

Round 2:

- Undo/redo restore the master flag: `tableMutation()` in
  `src/core/ControlCommandsMts.cpp` now takes `masterBefore` (each of the five
  callers — `mts.load_scale`, `mts.load_keymap`, `mts.set_tuning` both shapes,
  `mts.set_note`, `mts.reset` — captures `mtsMasterEnabled()` beside its
  before-state) and captures `masterAfter` after the write; the undo closure
  re-applies `setMtsMaster(masterBefore)` after restoring table + Scale/Keymap
  metadata, and the redo closure re-applies `setMtsMaster(masterAfter)`.
  Undoing a holed load therefore re-arms and republishes the restored whole
  table; redoing it reproduces the disarmed state. Still ONE undo step per
  mutation (the step merely also restores the flag the mutation's publish
  side-effect changed).
- Controllable-backend test seam: in `LMMS_TESTING` builds only,
  `SessionTuning::mtsEspLibraryPresent()` (`src/core/SessionTuningMtsEsp.cpp`)
  honours the `ZENE_TEST_MTS_ESP_PRESENT` environment variable (non-empty
  forces present, `"0"` forces absent) before the cached probe. Production
  builds are untouched; the seam adds no symbol the test compiles against, so
  the test still builds and runs (and fails) against the reverted product.

No new control command, no audio-thread change (publication/state code is
control-thread only, same callers as before; `noteToFreq`/`isActive` untouched).

## Regression test

`tests/src/core/SessionTuningTest.cpp`, slot
`masterSetRefusesTableWithUnmappedKeys` (rewritten in round 2; helpers
`holedFrequencies()`, `ForcedMtsEspPresence` RAII env guard, `masterArmed()`,
`unmappedKeyCount()`). With presence forced, every transition runs on this
host — no library-present branch:
1. whole table written, `mts.master_set` arms (`mts_master == true`, 0 unmapped);
2. holed table loaded via `mts.set_tuning` -> master down, 1 unmapped;
3. `control.undo` -> whole table back AND master armed again;
4. `control.redo` -> holed table back AND master down again;
5. direct `setMtsMaster(true)` over the holed table refuses naming "unmapped".
Then reset + disarm cleanup. RED (round-2 test, round-1 product): EXIT=8 at the
seam assertion (presence not forceable). Isolated undo proof (seam kept, only
the `ControlCommandsMts.cpp` undo capture reverted): EXIT=8 at
`'masterArmed()' returned FALSE. (undoing the holed load restored the table but
not the master publication...)` — arm and holed-disarm assertions pass first, so
the armed transition genuinely executes. GREEN: EXIT=0; whole
`ctest -R SessionTuning` family EXIT=0.

## Round 3 (cleanup and prove; no product-logic change)

Product commit `3340733779`:

1. Three stale texts said the transaction's inverse was `mts.set_tuning`; commit
   `563332f84f` had already made it `control.undo` with empty args, whose replay restores
   the table, the Scale/Keymap metadata and the master flag. Corrected to say so in:
   `src/core/ControlCommandsMts.cpp` (file header: the `mts.load_scale`/`mts.set_tuning`
   rows and the A16 paragraph; and the `fullState()` comment) and
   `src/core/ControlReversibilityTableMts.cpp` (file header and the `MTS_MECHANISM()` row text).
2. `src/gui/SessionTuningMenu.cpp` `refusalWords()` (the default branch, `mts.master_set`):
   forward line is now reason-neutral, "Map every key (or reset to 12-TET) if the table has
   unmapped keys; otherwise install the MTS-ESP library, then try again." It does not match on
   the error string. The "Other findings" item from round 2 is therefore closed. (Round 3 took no
   screenshot, calling the path unreachable on this host; round 4 reaches it through the
   `ZENE_TEST_MTS_ESP_PRESENT` seam, see "Round 4".)
3. Build note: the existing configured `build/` tree was rebuilt incrementally
   (`SessionTuningTest`, `zene`, the reversibility tests); a from-scratch build directory was
   not created (a full Qt/DAW build at -j4 on a shared box). Stale-binary risk is covered by each
   run building its target first (exit 0 logged).

Isolated red/green, using patches that remove one half of the round-2 fix each
(`fix-undo-capture.patch` = remove the two `setMtsMaster(masterBefore/After, ...)` lines from the
undo/redo closures in `ControlCommandsMts.cpp`; `fix-publish-disarm.patch` = remove
`MTS_DeregisterMaster(); m_masterEnabled = false;` from the holed branch of `publishToMtsEsp()`):

- `git apply fix-undo-capture.patch` -> EXIT=0; `cmake --build build --target SessionTuningTest -j4` -> EXIT=0 (`build-r1.log`);
  `ctest -R '^SessionTuningTest$' --output-on-failure` (build/tests) -> EXIT=8 (`test-r1-undo-capture-reverted.log`):
  `masterSetRefusesTableWithUnmappedKeys() 'masterArmed()' returned FALSE. (undoing the holed load restored the table but not the master publication it had automatically disarmed)`, `SessionTuningTest.cpp(1871)`; 35 passed, 1 failed.
  `git apply -R fix-undo-capture.patch` -> EXIT=0, status clean.
- `git apply fix-publish-disarm.patch` -> EXIT=0; build `SessionTuningTest` -> EXIT=0 (`build-r2.log`);
  `ctest -R '^SessionTuningTest$' --output-on-failure` -> EXIT=8 (`test-r2-publish-disarm-reverted.log`):
  `masterSetRefusesTableWithUnmappedKeys() '!masterArmed()' returned FALSE. (mts_master still claims publication after a holed table replaced the published one)`, `SessionTuningTest.cpp(1857)`; 35 passed, 1 failed.
  `git apply -R fix-publish-disarm.patch` -> EXIT=0, status clean.
- Both restored: `cmake --build build --target SessionTuningTest zene -j4` -> EXIT=0 (`build-g2.log`);
  `ctest -R '^SessionTuningTest$' --output-on-failure` -> EXIT=0 (`test-g2-restored.log`).
- Family (after the text edits, before the reverts) `cmake --build build --target SessionTuningTest SessionTuningPublicationTest SessionTuningMenuTest ReversibilityContractTest ReversibilityRecordBoundsTest ReversibilityUndoTest ControlArmReversibilityTest -j4` -> EXIT=0 (`build-g1.log`);
  `ctest -R 'SessionTuning|^Reversibility(Contract|RecordBounds|Undo)Test$|^ControlArmReversibilityTest$'` -> EXIT=0, 7/7 passed (`test-g1.log`): ControlArmReversibilityTest, SessionTuningTest, SessionTuningPublicationTest, ReversibilityContractTest, ReversibilityRecordBoundsTest, ReversibilityUndoTest, SessionTuningMenuTest.
- Family plus the zene-driven canaries after the final restore: `ctest -R 'SessionTuning|^Reversibility(Contract|RecordBounds|Undo)Test$|^ControlArmReversibilityTest$|^ControlCommandsSnapshot$|^ControlReversibilityTranscript$'` -> EXIT=8, 8/9 passed (`test-g3-family.log`). `ControlCommandsSnapshot` PASSED (the canary did not move). `ControlReversibilityTranscript` FAILED with `section D could not run: plugin.list offered no loadable effect` and `section E could not run: plugin.list offered no 'amplifier' device` (`plugin.list` returned `loadable_count: 0, total: 11`): a plugin-environment failure in sections that do not touch `mts.*`. I did not run it on an unmodified tree, so "pre-existing on this host" is inferred from the message, not measured.

## Round 4 (GUI proof for the `src/gui/SessionTuningMenu.cpp` string change)

Round 3 was sent back for lacking a GUI-harness screenshot. The earlier claim that the refusal is
unreachable on this host was wrong: `zene` and the GUI test are built with `LMMS_TESTING`
(`build/compile_commands.json`: `LMMS_TESTING` present for `SessionTuningMtsEsp.cpp` and
`SessionTuningMenu.cpp`), so `ZENE_TEST_MTS_ESP_PRESENT=1` makes the menu offer the master entry
without libMTS.so (absent here: `/usr/local/lib/libMTS.so` missing).

- New GUI regression slot `SessionTuningMenuTest::aRefusedMasterOverUnmappedKeysSaysAReasonNeutralWayForward`
  (`tests/src/gui/SessionTuningMenuTest.cpp`). It forces library presence (RAII env guard), installs a
  table with key 60 unmapped via `mts.set_tuning`, re-reads the menu state (`aboutToShow`), asserts the
  "Publish as MTS-ESP Master" entry is enabled, TRIGGERS that real `QAction`, finds the raised
  `sessionTuningRefusal` box by the registry's exact reason, and asserts the informative line mentions
  "unmapped keys", "12-TET" and "MTS-ESP library", and that the refused arm left `mts_master` false and
  the action unchecked. `captureNotice()` gained an optional env-variable-name parameter (default
  unchanged); `SESSION_TUNING_MASTER_SHOT` names the PNG. Deterministic: synchronous `trigger()`, no
  sleeps/timers/threads; the injected values are the holed table and the forced-presence env.
- RED (only the forward-line text reverted by `fix-gui-text-revert.patch`; the test builds because it
  uses no new API): `cmake --build build --target SessionTuningMenuTest -j4` EXIT=0 (`build-1-red.log`);
  `ctest -R '^SessionTuningMenuTest$' --output-on-failure` EXIT=8 (`test-1-red.log`):
  `forward.contains("unmapped keys") returned FALSE. (Install the MTS-ESP library, then try again.)`,
  `SessionTuningMenuTest.cpp(485)`, 12 passed 1 failed.
- GREEN (patch reverted with `git apply -R`, EXIT=0): build EXIT=0 (`build-2-green.log`);
  `SESSION_TUNING_MASTER_SHOT=<logs>/master-refusal.png ctest -R '^SessionTuningMenuTest$'` EXIT=0
  (`test-2-green.log`); `ctest -R SessionTuning` EXIT=0, 3/3 (`test-3-family.log`).
- Screenshot `master-refusal.png` (sha256 `328726251babdb96fd0bb13ac8c98e4903e0de23265f6dbed86030f82edfcb95`),
  the rendered refusal `QMessageBox` grabbed by `box->grab()` in that test. I opened it: it shows the
  registry's reason ("the session tuning table has 1 unmapped key(s) (first at key 60 ...") above the new
  line "Map every key (or reset to 12-TET) if the table has unmapped keys; otherwise install the MTS-ESP
  library, then try again.". This is the GUI test's own capture seam, as used by cluster gui-1201;
  it is not the control-socket `window.screenshot` (that cannot press a menu entry: no socket command
  triggers a menu action).

## Round 2 commands run (EXIT codes, unpiped; logs in the r2 log folder)

- `cmake --build build --target SessionTuningTest -j4` (RED build) -> EXIT=0 (`build-1.log`)
- `ctest -R '^SessionTuningTest$' --output-on-failure` from `build/tests` -> EXIT=8 (`test-1-red.log`, seam assertion)
- `cmake --build build --target SessionTuningTest zene -j4` -> EXIT=0 (`build-2.log`)
- `ctest -R '^SessionTuningTest$' --output-on-failure` -> EXIT=0 (`test-2-green.log`)
- `ctest -R SessionTuning --output-on-failure` -> EXIT=0 (`test-3-family.log`)
- 4b: `git diff -- src/core/SessionTuningMtsEsp.cpp src/core/ControlCommandsMts.cpp > r2/logs/fix.patch && git apply -R r2/logs/fix.patch` -> EXIT=0;
  rebuild -> EXIT=0 (`build-3-reverted.log`); `ctest -R '^SessionTuningTest$'` -> EXIT=8 (`test-4-without-fix.log`);
  `git apply r2/logs/fix.patch` -> EXIT=0; rebuild -> EXIT=0 (`build-4-restored.log`);
  `ctest -R '^SessionTuningTest$'` -> EXIT=0 (`test-5-with-fix.log`)
- Isolated undo proof: `git diff -- src/core/ControlCommandsMts.cpp > r2/logs/fix-undo-only.patch && git apply -R ...` -> EXIT=0;
  rebuild -> EXIT=0 (`build-5-undo-reverted.log`); `ctest -R '^SessionTuningTest$'` -> EXIT=8 (`test-6-undo-reverted.log`, undo-assertion failure);
  `git apply .../fix-undo-only.patch` -> EXIT=0; rebuild all targets -> EXIT=0 (`build-6-final.log`);
  `ctest -R SessionTuning` -> EXIT=0 (`test-7-family-final.log`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0 (`feature-check-1.log`): all 8 gates PASS.

## Self-check

- Red/green proof: whole round-2 product diff reverted -> EXIT=8
  (`test-4-without-fix.log`); restored -> EXIT=0 (`test-5-with-fix.log`). Stronger
  isolation: seam kept, only the undo capture reverted -> EXIT=8 failing at the
  undo-restores-master assertion after arm/disarm assertions pass
  (`test-6-undo-reverted.log`). The only failing slot in every red run is
  `masterSetRefusesTableWithUnmappedKeys`.
- Determinism: no sleeps, wall-clock or threads. Injected values: the holed
  table (440 Hz, key 60 = 0) and the forced-presence env seam
  (`ZENE_TEST_MTS_ESP_PRESENT=1`, RAII-restored). All steps are synchronous
  control commands with immediate read-back via `mts.get_state`.
- Fix at the cause, complete: arm refusal and publish-disarm live in
  `SessionTuningMtsEsp.cpp` (the one publish path every mutation funnels
  through); undo/redo flag capture lives in the one shared `tableMutation()`
  tail. Callers checked: `commit()` (all table writers incl. GUI feeds and
  `setState` undo replays), `masterSet` command + its undo closures (unchanged,
  still restore the flag for arm/disarm steps), `mtsEspJson()`/`fullState()`
  consumers (Session Tuning menu reads `mts_master`/`mts_library`, both still
  present and now truthful).
- Sibling commands: `mts.get_state` (gains `mts_unmapped_keys`, schema declared);
  `mts.master_set` (refusal writes nothing, no undo step, as before);
  `mts.load_scale`/`mts.load_keymap`/`mts.set_tuning`/`mts.set_note`/`mts.reset`
  all pass `masterBefore` and their undo/redo now also restores the flag —
  `mts.set_note` cannot create a hole (refuses 0 Hz) and `mts.reset` installs a
  whole table, so their master flag round-trips unchanged through undo/redo.
- No collateral damage: internal table semantics unchanged (unmapped = silent
  internally, as before); whole-table arm/disarm/repeated-arm behaviour covered
  by the unchanged pre-existing slots, all passing; the env seam exists only in
  `LMMS_TESTING` builds and is inert when unset. No saved-data format changed.
- Registration: no new product file; both changed product files were already in
  `tests/fork-sources.txt`; `fork-sources`/`all-sources-reproduce` gates PASS.
- Realtime/undo/commands: nothing new on the audio thread; no command added;
  undo remains one honest step per mutation (flag restoration is inside the
  same recorded step, not a second step).
- Verdict FIXED, so the ALREADY-FIXED/FALSE-POSITIVE citation item does not apply.
- GUI: round 3 changed one string literal in `src/gui/SessionTuningMenu.cpp` (`refusalWords()`
  default branch); no behaviour or layout change. Round 4 adds the GUI regression test and the
  screenshot of the refusal box (see "Round 4").

## Other findings

- `ControlReversibilityTranscript` fails on this host for plugin availability (see Round 3); not touched here.

Delegation (round 3): Haiku ran the green build/ctest family and the red/green patch-apply/build/test sequence (I read the logs and git status myself); I made all edits, the revert patches, the report and the manifest.

Delegation (round 4): Haiku ran the red/green apply-build-test sequence and the screenshot hash; I wrote the test, read its logs, opened the PNG, and wrote the report/manifest.
