FIXED

Cluster new-p17-169: MTS-ESP could report success while continuing to publish an old table.
Round 2 addresses the round-1 review: undo/redo of a mutation that automatically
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

## Commands run (EXIT codes, unpiped; logs in the r2 log folder)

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
- GUI: no `src/gui` file changed, so no screenshot obligation; the menu's
  `mts_master`-keyed text/checkbox is now truthful via the core flag (round-1
  note on its refusal forward-line remains under Other findings).

## Other findings

- `src/gui/SessionTuningMenu.cpp:85`: the default refusal forward-line for
  `mts.master_set` always advises installing the MTS-ESP library, which is
  wrong advice for a hole refusal on a box that has the library (the full
  reason, naming unmapped keys, is shown above it). Not fixed here: the armed
  state behind that refusal is unreachable through the menu on a library-less
  box (the menu disables the master item, `SessionTuningMenu.cpp:146`), so a
  GUI change could not be honestly screenshot-verified in this environment.
