FALSE-POSITIVE

# Cluster new-p14-226 (Luna BUG 12): "Asset-backed instruments are omitted from the migration renderer list"

## Verdict

**FALSE-POSITIVE.** The finding names `partc::instrumentNames()`
(`tests/src/plugins/PluginPortsHarness.h:715-730`) and assumes it is the list the migration
renderer walks. It is not: the function has no caller anywhere in the tree. The two lists that
actually drive the sample-exact comparison are `migratedInstruments()`
(`tests/src/plugins/PluginPortsMigrationTest.cpp:499-533`) and `referenceInstruments()`
(`tests/src/plugins/PluginPortsMigrationReference.cpp:91-121`), and both already carry
`sf2player`, `malletsstk` and `gigplayer` under the same conditional macros. So the conditional
gaps and the render-list membership are the *same* condition, not two independent ones: when the
assets are configured the entry appears; when they are not, `unprovenGaps()` reports it. Measured
on this branch's build, `gigplayer` and `malletsstk` are in the list and are rendered on both sides
by `PluginPortsMigrationTest` (`logs/test-2.log`), with `sf2player` reported UNPROVEN because this
machine has no soundfont (`PART_C_SF2_FILE` not found at configure time).

## What the code does

| # | Claim | Location | Code |
| --- | --- | --- | --- |
| 1 | The named function is a static array of 15 names, ending at `lb302` | `tests/src/plugins/PluginPortsHarness.h:715-730` | `inline auto instrumentNames() -> const std::array<const char*, 15>&` |
| 2 | It has no caller | whole tree, fff `grep` for `instrumentNames` returns exactly one match: the definition at line 716; `grep` for `partc::instrumentNames` returns 0; `git log -S'instrumentNames'` returns only `eb55557ce9`, the commit that introduced it unused (`logs/evidence-1.log`) | — |
| 3 | The render list the test walks is `migratedInstruments()` | `tests/src/plugins/PluginPortsMigrationTest.cpp:499-533`, walked at `:2758` | `for (const auto& m : migratedInstruments())` |
| 4 | That list includes the asset-backed instruments, gated by the same CMake macro | `tests/src/plugins/PluginPortsMigrationTest.cpp:519-530` | `#ifdef PART_C_MIGRATED_sf2player` / `{"sf2player", PART_C_MIGRATED_sf2player}` / `#ifdef PART_C_MIGRATED_malletsstk` / `#ifdef PART_C_MIGRATED_gigplayer` |
| 5 | The reference renderer's list mirrors it | `tests/src/plugins/PluginPortsMigrationReference.cpp:91-121`, entries at `:111-121` | `#ifdef PART_C_REF_sf2player` / `{"sf2player", PART_C_REF_sf2player}` / `malletsstk` / `gigplayer` |
| 6 | The module (and therefore the macro) is only added when dependency AND asset exist | `tests/CMakeLists.txt:4951-4954` (fluidsynth + soundfont), `:4964-4967` (libgig + `.gig`), `:4976-4979` (STK + rawwave dir) | `if(LMMS_HAVE_FLUIDSYNTH AND PART_C_SF2_FILE)` … `list(APPEND PART_C_REFERENCE_MODULES "sf2player\|…")` |
| 7 | One source list emits both macro sets, so test and reference cannot disagree | `tests/CMakeLists.txt:5041` (`foreach(ENTRY IN LISTS PART_C_REFERENCE_MODULES)`), `:5155-5160` | `PART_C_REF_${PLUGIN_ID}=…`, `PART_C_MIGRATED_${PLUGIN_ID}=…` |
| 8 | The missing-asset state is already reported, not silent | `tests/src/plugins/PluginPortsMigrationTest.cpp:2951-2955` (`unprovenGaps()` loop); entries at `PluginPortsHarness.h:968-1000` | `qWarning() << "UNPROVEN %1: %2"` |
| 9 | A slice-8 render in the list must exist and be audible — the exact defect the finding describes would fail here | `tests/src/plugins/PluginPortsMigrationTest.cpp:6486-6548` | `QVERIFY2(render != nullptr, qPrintable(name));` … `QVERIFY2(peak > 1e-4f, …)` |

## Runtime evidence from this session

| Observation | Log | Line |
| --- | --- | --- |
| The reference renderer renders the asset-backed `gigplayer` | `logs/test-2.log` | `reference gigplayer: 32768 samples, sha256=8b84e85e…` |
| The migrated `gigplayer` is in the compared list | `logs/test-2.log` | `migratedPluginsPreserveBehaviour() gigplayer: 32768 samples … max\|delta\|=0.218` (the documented 2× rule) |
| The reference renderer renders the asset-backed `malletsstk` | `logs/test-2.log` | `reference malletsstk: 32768 samples, sha256=fa43239b…` |
| The migrated `malletsstk` is in the compared list and was rendered | `logs/test-2.log` | `migratedPluginsPreserveBehaviour() malletsstk: 32768 samples … max\|delta\|=0` (both sides silent here — the configured rawwave directory is gone, see Other findings) |
| `sf2player` alone is absent, and said so | `logs/test-2.log` | `UNPROVEN sf2player: no soundfont was found at configure time (PART_C_SF2_FILE) …` |
| The whole suite also renders them (and the audibility guard fires when the asset is gone) | `logs/test-1.log` | `FAIL! … slice8PluginsAreLiveAndExact() 'peak > 1e-4f' returned FALSE. (malletsstk rendered silence)` — this worktree's `../thirdparty/stk-rawwaves` no longer exists, so the module that was configured with an asset now reads none; see Other findings |

## Commands run and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-226.r1/logs/` (`logs/` below).

| # | Command (worktree unless noted) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target PluginPortsMigrationTest -j4` | 0 | `logs/build-1.log` (`[100%] Built target PluginPortsMigrationTest`, `EXIT=0`) |
| 2 | `cd build/tests && ctest -R PluginPortsMigration --output-on-failure` | 8 | `logs/test-1.log` — `Totals: 100 passed, 4 failed, 2 skipped`; the 4 failures are the pre-existing missing-fixture ones listed under Other findings |
| 3 | `cd build/tests && ./PluginPortsMigrationTest migratedPluginsPreserveBehaviour` | 0 | `logs/test-2.log` — `Totals: 3 passed, 0 failed, 0 skipped` |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log` — `RESULT: PASS`, 8 gates PASS |
| 5 | `git log --oneline -S'instrumentNames'` (evidence of no caller ever) | 0 | `logs/evidence-1.log` |
| 6 | `git status --porcelain` before and after the runs | 0 | `logs/evidence-1.log` — empty: the tree was clean and stayed clean, so nothing in this session's runs can have caused the four failures |

## Why there is no product change and no new regression test

The reported defect does not exist: `instrumentNames()` gates nothing, and the render list already
contains the three instruments whenever their assets are configured (rows 3-7 above, confirmed at
run time for two of them). Adding them to `instrumentNames()` would change no behaviour, and
deleting the dead function is a cleanup that cannot be proved by a red/green regression test (a
test cannot fail because an uncalled function is absent). Both belong to a decision this job does
not own, so the function is left exactly as it is and noted under Other findings.

## Self-check

- **ASK: the regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Not applicable: there is no product change to revert (the diff is this report only,
  `git status --porcelain` empty in `logs/evidence-1.log`). The guard for the reported behaviour
  already exists on the tree and passes: `PluginPortsMigrationTest::migratedPluginsPreserveBehaviour`
  EXIT=0 (`logs/test-2.log`), rendering `gigplayer` on both sides; and the negative control that
  catches a render list entry without a working asset fired in the full run
  (`slice8PluginsAreLiveAndExact`, `logs/test-1.log`), so the proof path is live, not dead.
- **ASK: the test is deterministic (seam or injected values, no wall-clock timing, sleeps or
  races).** Not applicable: I added no test. The tests run here take their inputs from
  `$<TARGET_FILE:…>` compile definitions, a vendored `.gig` and fixed frames per period; no
  sleeps or timing assertions were introduced by me.
- **ASK: the fix is at the cause and complete; every caller and sibling checked.** No fix was
  made. For completeness of the verdict I checked every reference to the named function (none -
  row 2), both sibling lists (`migratedInstruments()` row 4, `referenceInstruments()` row 5), the
  CMake block that feeds both macro sets (rows 6-7) and the code that reports the absent-asset
  case (row 8).
- **ASK: no collateral damage; old projects and saved data load as before; no limit or check that
  rejects other callers.** Nothing was changed: no product file, no test file, no CMake, no
  registration list (`git status --porcelain` empty). The only added file is this report.
- **ASK: FALSE-POSITIVE needs the code (file:line) or intended contract that shows it.** Rows 1-9:
  the render lists at `PluginPortsMigrationTest.cpp:519-530` and
  `PluginPortsMigrationReference.cpp:111-121`, the asset gating at `tests/CMakeLists.txt:4951-4954,
  4964-4967, 4976-4979`, and the runtime render of `gigplayer`/`malletsstk` in `logs/test-2.log`.

## Other findings

1. **Four pre-existing failures in `PluginPortsMigrationTest` in this worktree**, from missing
   fixtures, not from anything in this session: `malletsVoiceLimitIsEnforcedPerInstrument`,
   `malletsVoiceLimitSurvivesDeviceChange`, `slice8PluginsAreLiveAndExact` (all three because the
   configured STK rawwave directory `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/thirdparty/stk-rawwaves`
   no longer exists — the test log is full of `FileRead::open: could not open … stk-rawwaves/sinewave.raw`)
   and `nonRealtimeLadspaEffectsAreInvalid` (`SWH Decimator test fixture was not loaded`).
   `docs/qwen-fixes-2026-10/cluster-new-p10-162.md:37-40` recorded the same four names for the same
   reason. Not touched.
2. **Dead code that caused the misreading:** `tests/src/plugins/PluginPortsHarness.h:715-730`
   `instrumentNames()` has no caller, and its comment ("Canonical instrument order shared by the
   reference renderer and the test") has never been true: neither process calls it.
   Removing it (or pointing it at the real lists) would stop the next patrol from reporting it
   again; it is a cleanup, not this finding's fix, so it is left alone here.
