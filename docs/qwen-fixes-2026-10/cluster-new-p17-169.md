FIXED

Cluster new-p17-169: MTS-ESP could report success while continuing to publish an old table.

## Verdict evidence (REAL, fixed)

Pre-fix code, seen this session at `src/core/SessionTuningMtsEsp.cpp:89-111` (historical
numbering): `setMtsMaster(true)` registered the master, set `m_masterEnabled = true`,
called `publishToMtsEsp()` ignoring its silent drop, and returned `true`. And
`publishToMtsEsp()` (`:125-139` historical) returned without publishing whenever any
entry was not `> 0.0` — the unmapped-key marker — leaving the previously published
table (or none) with clients while `mts.get_state` reported `mts_master: true`.
Every table mutation funnels through `commit()` -> `publishToMtsEsp()`
(`src/core/SessionTuning.cpp:295`; scale/keymap loaders
`src/core/SessionTuningScala.cpp:421,471`), so loading a keymap with unmapped keys
while armed hit the same silent path. `mtsEspJson()` reported only the flag, so no
surface (control `mts.get_state` or the Session Tuning menu, which keys its
"published over MTS-ESP" text and checkbox off `mts_master` at
`src/gui/SessionTuningMenu.cpp:144,175`) could tell the table was not published.

## Fix

- `src/core/SessionTuningMtsEsp.cpp:120-155` (`setMtsMaster`): arming now checks the
  current table FIRST (before the library probe, since a holed table is
  unpublishable even with libMTS.so installed) and refuses with `unmappedTableError()`
  (`:110-118`, names the unmapped count and first key), writing nothing — matching the
  existing library-absent refusal contract. After registering, the publish result is
  honoured: a commit that holed the table between check and publish brings the arm
  down and refuses instead of returning success.
- `src/core/SessionTuningMtsEsp.cpp:169-193` (`publishToMtsEsp`, now returns bool):
  a failed publish over unmapped keys deregisters the master and clears
  `m_masterEnabled`, so armed implies the current table is the published one. This
  covers every sibling caller through `commit()` (load_scale, load_keymap,
  set_tuning, set_note, reset, GUI feeds, undo replays via `setState`) with no
  per-caller changes. The internal table itself is unchanged (unmapped keys stay
  silent internally, exactly as before); only the MTS-ESP claim becomes honest.
- Reporting: `mtsEspJson()` (`:164`) and `fullState()` in
  `src/core/ControlCommandsMts.cpp` now carry `unmapped_keys` /
  `mts_unmapped_keys`, and both result schemas that carry the full state —
  `mts.get_state` (`ControlCommandsMts.cpp:384`) and `mts.master_set` (`:530`) —
  declare it. Header contracts updated in `include/SessionTuning.h` (`setMtsMaster`,
  `mtsEspJson`, `publishToMtsEsp` docs + the three new private helpers).

No new control command, no audio-thread change (all new code is control-thread
publication/state; the audio-side `noteToFreq`/`isActive` are untouched), no undo
shape change (the master flag's recorded step is unchanged; a refused arm records
no step, exactly like the library refusal).

## Regression test

`tests/src/core/SessionTuningTest.cpp`: new slot `masterSetRefusesTableWithUnmappedKeys`
(+ `holedFrequencies()` helper, 440 Hz except key 60 = 0). It writes a holed table,
then asserts: direct `setMtsMaster(true)` refuses naming "unmapped" and leaves the
flag down; `mts.master_set` refuses (`Refused`, no undo step) with the same wording;
`mts.get_state` reports `mts_unmapped_keys == 1` and `mts_master == false`; then a
whole table restores the pre-existing behaviour (library refusal here — this box has
no `/usr/local/lib/libMTS.so`; armed success where installed, including the
holed-load-while-armed auto-disarm asserted in the installed-library branch,
following the existing test's branch-on-presence pattern).

RED (test + no product change): `ctest -R SessionTuningTest` EXIT=8 —
`FAIL! SessionTuningTest::masterSetRefusesTableWithUnmappedKeys()
'error.contains(QStringLiteral("unmapped"))' returned FALSE` (pre-fix error named
only the missing library; on a libMTS.so box the pre-fix arm succeeds outright).
GREEN: EXIT=0. Whole `ctest -R SessionTuning` family (SessionTuningTest,
SessionTuningPublicationTest, SessionTuningMenuTest) EXIT=0. The 4b revert/reapply
proof (fix.patch removed -> EXIT=8, reapplied -> EXIT=0) is recorded below; logs in
the run log folder (`test-1-red.log`, `test-6-without-fix.log`, `test-7-with-fix.log`).

## Commands run (EXIT codes, unpiped)

- `cmake --build build --target SessionTuningTest -j4` (RED build) -> EXIT=0 (`build-1.log`)
- `ctest -R SessionTuningTest --output-on-failure` from `build/tests` -> EXIT=8 (`test-1-red.log`)
- `cmake --build build --target SessionTuningTest zene -j4` (GREEN build) -> EXIT=0 (`build-2.log`, `build-3.log`)
- `ctest -R SessionTuningTest --output-on-failure` -> EXIT=8 first (`test-2-green.log`,
  closed result schemas rejected the new field), then EXIT=0 after declaring
  `mts_unmapped_keys` in the two result schemas (`test-3-green.log`)
- `cmake --build build --target SessionTuningPublicationTest SessionTuningMenuTest -j4` -> EXIT=0 (`build-4.log`)
- `ctest -R SessionTuning --output-on-failure` -> EXIT=0 (`test-5-family.log`)
- 4b: `git diff -- include/SessionTuning.h src/core/SessionTuningMtsEsp.cpp src/core/ControlCommandsMts.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` -> EXIT=0;
  rebuild -> EXIT=0 (`build-5-reverted.log`); `ctest -R SessionTuningTest` -> EXIT=8 (`test-6-without-fix.log`);
  `git apply .../logs/fix.patch` -> EXIT=0; rebuild all four targets -> EXIT=0 (`build-6-restored.log`);
  `ctest -R SessionTuningTest` -> EXIT=0 (`test-7-with-fix.log`)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0 (`feature-check-1.log`): all 8 gates PASS, complexity/file-length "no new item in your files".

## Self-check

- Red/green proof: `test-6-without-fix.log` EXIT=8 vs `test-7-with-fix.log` EXIT=0,
  both from `ctest -R SessionTuningTest` in `build/tests`; the only failing slot
  without the fix is the new `masterSetRefusesTableWithUnmappedKeys`.
- Determinism: the test uses no sleeps, wall-clock reads or threads. It injects the
  holed table directly as values (440 Hz everywhere, key 60 = 0 via
  `holedFrequencies()`) through synchronous control commands and asserts on their
  immediate results and `mts.get_state` read-back.
- Verdict is FIXED (not ALREADY-FIXED / FALSE-POSITIVE), so no not-real evidence
  citation is owed; the pre-fix evidence is quoted at the top of this report.
- Sibling commands in `src/core/ControlCommandsMts.cpp`, each checked against the fix:
  `mts.get_state` — gains `mts_unmapped_keys` with its result schema updated, the
  reporting surface for the refusal/disarm; `mts.master_set` — the refused arm
  (typed `Refused`, no undo step, flag untouched, so a previously armed master
  keeps the registration and the table it actually published);
  `mts.load_scale`, `mts.load_keymap`, `mts.set_tuning`, `mts.set_note` — all end
  in `commit()` -> `publishToMtsEsp()` (`src/core/SessionTuning.cpp:295`), so a
  holed result now brings an armed master down through the one shared publish
  path, and a whole result republishes as before; `mts.set_note` cannot itself
  create a hole (it refuses frequency 0). `mts.reset` — installs the whole 12-TET
  table, so an armed master republishes it and stays armed, unchanged. Undo
  closures for table mutations replay through `setState()` -> `commit()`, so they
  inherit the same publish-or-disarm behaviour with no closure changes.
- No skip/xfail added anywhere; the installed-library assertions branch on
  `SessionTuning::mtsEspLibraryPresent()` exactly like the pre-existing
  `masterSetReportsItsOwnMtsEspState` slot, because this box has no libMTS.so
  (`ls /usr/local/lib/libMTS.so` -> No such file, EXIT=2). The RED failure here is
  the unmapped-wording assertion, which fails pre-fix in both library worlds.
- Registration: all three product files were already listed in
  `tests/fork-sources.txt` (`include/SessionTuning.h`, `src/core/ControlCommandsMts.cpp`,
  `src/core/SessionTuningMtsEsp.cpp`); no new file was added, and the
  `fork-sources` / `all-sources-reproduce` gates PASS.
- Realtime: no audio-thread code touched; `publishToMtsEsp` and helpers run only on
  the control thread (called from `commit()` and `setMtsMaster()`), same callers as
  before. No new allocation/lock/log on the render path.
- Undo/commands: no control command added or removed; `mts.master_set` args schema
  unchanged (only the result schema gained the declared `mts_unmapped_keys`).
  Refusals write nothing and record no undo step, as before.
- Collateral: on this box (no library) behaviour is identical except the refusal
  wording when the table has unmapped keys (unmapped named before the library);
  whole-table arms, disarm idempotence and the repeated-arm no-step rule are
  covered by the unchanged slots, all passing.
- GUI: no file under `src/gui` changed, so no screenshot obligation arises; the
  menu's `mts_master`-keyed checkbox/status text becomes truthful through the core
  flag. The menu's generic refusal forward-line ("Install the MTS-ESP library...")
  is still shown under a hole refusal — see Other findings.

## Other findings

- `src/gui/SessionTuningMenu.cpp:85`: the default refusal forward-line for
  `mts.master_set` always advises installing the MTS-ESP library, which is wrong
  advice for a hole refusal on a box that has the library (the box's full reason,
  naming the unmapped keys, is shown above it). Not fixed here: distinguishing the
  two refusals in the menu needs a GUI change whose armed state is unreachable on
  this box (the menu disables the master item entirely when the library is absent,
  `SessionTuningMenu.cpp:146`), so it could not be honestly screenshot-verified.
