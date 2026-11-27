FIXED

# Cluster new-p16-38 - a non-finite tuner reference poisoned pitch readings

## Verdict evidence (REAL)

- Pre-fix handler, `src/core/ControlCommandsTuner.cpp:135-153` (the finding's historical `:137`): it read
  `reference_hz` (`:136`) and checked only `reference < MinReference || reference > MaxReference`. Both
  comparisons are false for NaN, so the handler called `setTuner(args)`, whose first statement stores the raw
  value: `g_reference = args.value(QStringLiteral("reference_hz")).toDouble()` (`src/core/ControlCommandsTuner.cpp:94`).
  `g_reference` is the pitch every reading is measured against (`reading()`, `src/core/ControlCommandsTuner.cpp:72`).
- Nothing upstream rejects it: `ControlRegistry::dispatch` validates the argument schema before the handler
  (`src/core/ControlRegistry.cpp:255`), and the schema's `"number"` type matches any double, NaN included:
  `src/core/ControlSchema.cpp:49` is `if (type == QLatin1String("number")) { return value.isDouble(); }`.
- Observed this session, test only with the product change reverted: `CustomAccessTest::aNonFiniteTunerReferenceIsRefused`
  failed at `tests/src/core/CustomAccessTestParts1.h:409` with
  `FAIL!  : CustomAccessTest::aNonFiniteTunerReferenceIsRefused() '!alone.ok' returned FALSE. (a NaN reference was accepted as the tuner's reference)`,
  EXIT=1 (`logs/test-red-slot-2.log` and `logs/test-red-after-reverse-1.log`). The call succeeded, so NaN reached
  `g_reference`.
- Consequence: `stateJson()` (`src/core/ControlCommandsTuner.cpp:86-90`) then answered a non-finite `reference_hz`,
  and `reading()` (`:72-75`) divided by it, so `key`, `note` and `cents` were
  invalid. The value is session-wide and only `tuner.set` can replace it, so later calls that omit `reference_hz`
  kept the poisoned reference.

## Fix

`src/core/ControlCommandsTuner.cpp:137-148`: the handler refuses a non-finite reference with a typed
`ControlErrorKind::InvalidArgs` before it calls `setTuner()`, so no tuner state changes. The existing bounds check
stays where it was and is unchanged (`:149-152`). This is the same shape as the two earlier NaN fixes in the command
surface: `src/core/ControlCommandsNoteTransform.cpp:169-180` (`readNumber`, `note.velocity_scale`) and
`src/core/ControlCommandsNoteRandom.cpp:208-220` (`note.randomize` jitter).

No new command (the snapshot canary is untouched), `tuner.set` stays `NotMutating`
(`src/core/ControlReversibilityTableW3Custom.cpp:122`), and no audio-thread code changed.

## Regression test

`tests/src/core/CustomAccessTestParts1.h:398-442` `CustomAccessTest::aNonFiniteTunerReferenceIsRefused`, declared at
`tests/src/core/CustomAccessTest.cpp:186`, in the existing tuner area beside `theTunerReadsANote`. It injects
`std::nan("0")` as `reference_hz` through `ControlRegistry::invoke` - deterministic, no sleeps, no timing, no
threads - and asserts:

1. `tuner.set` with a NaN reference answers `!ok` with `InvalidArgs`;
2. `tuner.get_state` still reports a finite `reference_hz` of 440 (the value before the refused call);
3. a refused call that also carries `source: "master"` changes nothing: the source stays `"input"`;
4. after the refusals, a 440 Hz tone on the input still reads `A4` with finite `cents` (the reading the finding said
   would be invalid);
5. the bounds themselves stay accepted: 400 and 480 are still success (no collateral rejection).

## Test matrix

| Path | Exercised by | Result |
| --- | --- | --- |
| Normal | `theTunerReadsANote` (A4 at 440, 432 shifts the cents, 300 refused) and points 4-5 of the new test | PASS (`test-green-family-3.log`, EXIT 0) |
| Failure | NaN alone, and NaN together with a `source` change: typed `InvalidArgs`, state untouched | PASS (new test) |
| Exhaustion | Not applicable: `reference_hz` is one scalar, no resource is acquired | - |
| Reconfiguration | refused `source`+NaN leaves `source` at `"input"`; an accepted `tuner.set` still resets the tap | PASS (new test) |
| Audio thread | the handler runs on the UI thread (`ControlRegistry::runOnUiThread`); `g_reference` is read only by `stateJson()`/`reading()`, both called from the two handlers. The audio thread's tuner path is `TunerTap` (`src/core/AudioEngine.cpp:1208`), which never reads `g_reference`. The added branch only compares a double: no allocation, no lock, no log | verified by reading the file; no RT test needed |
| Platform | `std::isfinite` is `std::`/<cmath> (already included, `src/core/ControlCommandsTuner.cpp:32`), C++11 and available on MSVC and Qt 5/6; no Qt-6-only API added (`QString::arg(double)` exists in Qt 5) | reason only, not built on MSVC |
| Registration | all three touched files are already fork-NEW entries: `tests/fork-sources.txt:1942` (`src/core/ControlCommandsTuner.cpp`), `:780` (`CustomAccessTestParts1.h`), `:2822` (`CustomAccessTest.cpp`) | `fork-sources-gate.sh` EXIT 0 |

## Commands run and their exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-38.r1/logs/`.

| # | Command (worktree root unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target CustomAccessTest -j4` (RED tree: test added, no fix) | 0 | `build-red-1.log` |
| 2 | `cd build/tests && ./CustomAccessTest aNonFiniteTunerReferenceIsRefused` | 1 | `test-red-slot-2.log` |
| 3 | `cmake --build build --target zene CustomAccessTest -j4` (with the fix) | 0 | `build-green-1.log` |
| 4 | `cd build/tests && ./CustomAccessTest aNonFiniteTunerReferenceIsRefused` | 0 | `test-green-slot-1.log` |
| 5 | `cd build/tests && ctest -R CustomAccessTest --output-on-failure` | 0 | `test-green-family-1.log` |
| 6 | `git diff -- src/core/ControlCommandsTuner.cpp > logs/fix.patch` | 0 | `fix.patch` |
| 7 | `git apply -R logs/fix.patch` (revert the product change) | 0 | - |
| 8 | `cmake --build build --target zene CustomAccessTest -j4` | 0 | `build-red-2.log` |
| 9 | `cd build/tests && ./CustomAccessTest aNonFiniteTunerReferenceIsRefused` (must FAIL) | 1 | `test-red-after-reverse-1.log` |
| 10 | `git apply logs/fix.patch` (restore the fix) | 0 | - |
| 11 | `cmake --build build --target zene CustomAccessTest -j4` | 0 | `build-green-2.log` |
| 12 | `cd build/tests && ./CustomAccessTest aNonFiniteTunerReferenceIsRefused` (must PASS) | 0 | `test-green-after-reapply-1.log` |
| 13 | `cmake --build build --target TunerTapTest ControlRegistryTest ControlNoteScaleVerbsTest -j4` | 0 | `build-neighbours-1.log` |
| 14 | `cd build/tests && ctest -R 'CustomAccessTest\|TunerTapTest\|ControlRegistryTest\|ControlNoteScaleVerbsTest' --output-on-failure` (4/4 tests passed) | 0 | `test-green-family-3.log` |

Rows 1-2 are the RED proof, rows 8-9 the reverse-patch proof (the same assertion at
`tests/src/core/CustomAccessTestParts1.h:409` fails), rows 10-12 the restore proof. An earlier family run
(`test-green-family-2.log`, EXIT=8) is not a result: its neighbours had not been built yet and ctest reported them
"Not Run", which is why rows 13-14 build and run them.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` did not run: EXIT=1
(`gates-1.log`). Its own baseline warm-up `git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree
checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2` is refused by this session's bunny-guard
(`bunny-guard: ... is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`, exit status 97), so no PASS/FAIL
table exists and the gate-baselines cache for this base (23cd3568d9, which is also HEAD: the base and HEAD are the
same commit, the branch has no commits before this one) was never written. I did not work around the guard or write
the cache by hand.

Instead I ran the eight commands the script runs, from the worktree, each with its own log and exit code:

| Gate | Command | EXIT | Log |
| --- | --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| check-namespace | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| complexity | `bash tests/complexity-gate.sh --check` | 2 first, then 0 | `gate-complexity.log`, `gate-complexity-2.log` |
| file-length | `bash tests/file-length-gate.sh --check` | 0 | `gate-file-length.log` |

The first complexity run could not run: `complexity-gate: lizard is not installed - run: pip install lizard`
(EXIT=2, `gate-complexity.log`). I installed lizard into an isolated venv inside this run's scratch
(`.../new-p16-38.r1/tmp/lizardvenv`, not in the repo and not in the shared environment) and reran with that venv on
PATH: EXIT=0, `PASS (check mode: no regressions; baseline not written)`, and no REGRESSION line names
`src/core/ControlCommandsTuner.cpp` or the two test files (`gate-complexity-2.log`). file-length: EXIT=0,
`PASS (check mode: no regressions; baseline not written)`. The base comparison the script performs could not be
reproduced; for these two gates it can only turn a row red on an item in a file I changed, and neither gate lists
an item in any of my three files.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: rebuild EXIT=0
  (`build-red-2.log`), test EXIT=1 (`test-red-after-reverse-1.log`) failing at
  `tests/src/core/CustomAccessTestParts1.h:409` on `'!alone.ok' returned FALSE`. Restored: rebuild EXIT=0
  (`build-green-2.log`), test EXIT=0 (`test-green-after-reapply-1.log`). The pre-fix RED run (before the fix ever
  existed) is `test-red-slot-2.log`, also EXIT=1.
- **Deterministic.** The test drives `ControlRegistry::invoke` with fixed values and injects
  `std::nan("0")` as the single non-finite input; it pushes a fixed 440 Hz tone into the existing `TunerTap` test
  seam and reads it back. No sleeps, no wall-clock timing, no threads; the only tolerance is the existing
  `< 15.0` cents check in the neighbouring `theTunerReadsANote`, which my assertions do not rely on (I assert
  finiteness and the note name).
- **Fix at the cause and complete.** `setTuner()` (`src/core/ControlCommandsTuner.cpp:92-101`) has exactly one
  caller, the `tuner.set` handler (`:153`), and `g_reference` has exactly one writer, that same line `:94`; with the
  handler refusing non-finite values the invariant is restored at the only place the value can enter. Siblings in
  the same file: `tuner.get_state` (registered `src/core/ControlCommandsTuner.cpp:157-167`) takes no arguments, so it
  has no numeric argument to validate; it is the reader that used to be poisoned, and point 4 of the test now proves
  it reads finite data after a refused call. Other command files in the same family were not touched.
- **No collateral damage.** Nothing saved or loaded changes: `tuner.set` is documented session state and is not
  persisted (`src/core/ControlCommandsTuner.cpp:25-29,130-132`). The new check rejects only non-finite values; the
  bounds 400 and 480 are still accepted and 300 is still refused by the unchanged range check, all proven in the new
  test and in `theTunerReadsANote`. No other caller passes `reference_hz`: the GUI tuner window sends only `source`
  (`src/gui/WorkspaceWindows.cpp:238,250`), so no legitimate caller is rejected.
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable, the verdict is FIXED, and the code cites above show the
  pre-fix behaviour was reachable.
- **Sibling commands in the changed command file:** the `tuner` group has exactly two commands,
  `tuner.get_state` and `tuner.set` (`tools/mcp-zene-control/zene_control/commands_snapshot.json:35911,35939`).
  `tuner.get_state` takes no arguments and is unaffected; `tuner.set` is the one fixed. No other command in
  `src/core/ControlCommandsTuner.cpp`.
- **Gates row cannot pass in this session.** `feature_check.py` EXIT=1 because its baseline checkout is refused by
  bunny-guard (output quoted under Gates); every one of the eight gate commands it runs passes when run directly
  (table above). This is the same environment refusal other lanes recorded, e.g.
  `docs/qwen-fixes-2026-10/cluster-2951.md` "Gates". Unverified by the aggregator: nothing beyond that table.
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  new-p16-38` EXIT=1 (`submit-1.log`): PASS `commits on the branch`, PASS `working tree clean`, PASS
  `report docs/qwen-fixes-2026-10/cluster-new-p16-38.md`, PASS `tests added or changed`; the only FAIL is
  `gates (feature_check.py)`, for the bunny-guard refusal quoted under Gates, which I cannot repair from inside the
  lane without editing a gate or working around the guard. Every ASK item it prints is answered in this section with
  the log it cites.

## Other findings

- The shared root cause is `src/core/ControlSchema.cpp:49`: the `"number"` type accepts any `QJsonValue::isDouble()`
  value, NaN included, and `checkRange` (`:84-100`) compares with `<`/`>`, so no schema range rejects NaN. Several
  sibling fixes handle their own handlers individually (`ControlCommandsNoteRandom.cpp:208-220`,
  `note.velocity_scale`); a schema-level non-finite rule would be a wider design change and is not made here.
- `tuner.get_state`'s `resultSchema` is `objectProperty()` with no property types
  (`src/core/ControlCommandsTuner.cpp:133-134`), so it never could have flagged a non-finite `reference_hz`. With
  the handler refusing non-finite references that reply is now unreachable through the command surface; tightening
  the result schema is out of scope for this fix.
