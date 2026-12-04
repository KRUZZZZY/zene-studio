FIXED

# cluster 4999 — the fixed command-count assertion in the telemetry-off test

## Verdict

**FIXED.** The finding is real. The line it names
(`tests/src/core/ControlRegistryTest.cpp`) carried `QCOMPARE(registry->commandCount(), 863)`
inside `telemetryCommandsAreAbsentWhenTheClientIsCompiledOut`; the registry at this tip holds
**940** commands in the release configuration, so that assertion is **938** with
`-DZENE_TELEMETRY=OFF` and the OFF build fails. The report's historical figures (line 505, "120
commands") had already been re-measured twice (Q050-156: 842/858, Q050-317.1: 863) before the 0.5.0
groups outgrew them again.

Two things were wrong, and both are fixed:

1. **The measurement was stale** (863 vs the real 938). It now lives in one place,
   `tests/src/core/ControlRegistryCommandCount.h:46`, measured, with the command that measured it.
2. **The assertion only existed where nothing runs it.** It was compiled only into the
   telemetry-OFF configuration, which no gate builds, so a command group could move the count with
   nothing failing — which is why this came back four times. The same measured constant is now
   asserted in the configuration every lane builds, by
   `ControlRegistryCommandCountTest::commandCountIsTheMeasuredSurface`
   (`tests/src/core/ControlRegistryCommandCountTest.cpp:64`).

## Evidence

- The only registration the kill switch removes:
  `src/core/ControlRegistryRegistrations.cpp:199` (`#ifdef ZENE_TELEMETRY_ENABLED`) →
  `:203` (`registerTelemetryCommands(registry)`), and that function registers exactly two ids:
  `src/core/ControlCommandsTelemetry.cpp:269` (function), `:273` (`telemetry.consent`),
  `:295` (`telemetry.status`). The OFF count is therefore live count − 2.
- Live count measured on this tree, 2026-12-04, with the release binary:
  `QT_QPA_PLATFORM=offscreen python3 tests/control-commands-snapshot.py ../zene` (run from
  `build/tests`) → **EXIT=0**, `live ids 940 command(s)`, and
  `PASS: the committed offline snapshot and this binary register the SAME 940 command id(s)`
  (log `measure-1-snapshot.log`). Nothing else in the registry is conditioned on a compile-time
  option except `LMMS_HAVE_WASM` (off here) and `LMMS_HAVE_STEM_SPLIT` (on here, its default).
- The unit test itself reports the same number: the RED run below prints
  `Actual (ControlRegistry::instance()->commandCount()): 940`
  (log `test-10-red.log`), so 940 is not just the socket's view.
- `ControlRegistryTest` in this release configuration passed **before** any change
  (`test-1-baseline.log`, EXIT=0) — the stale figure was invisible exactly where every lane works.

### The OFF configuration could not be built in this lane

`tests/telemetry-off-build.sh` needs a second, separately configured build tree. The lane's guard
refuses that, and that refusal is the only reason the OFF-slot run is not in this report:

```
$ cmake -S . -B build-off ... -DZENE_TELEMETRY=OFF ...      (configure-off-1.log)
bunny-guard: configuring is the parent's job; the lane build tree is already configured. Use 'cmake --build build --target <t>'.
CONFIGURE_EXIT=97
```

So the OFF-side value is derived, not executed: 940 measured, minus the two telemetry-gated ids
above, equals 938. The release-side value (940) is executed. I have not run a telemetry-off build
and do not claim to have.

## What changed

| File | Change |
|---|---|
| `tests/src/core/ControlRegistryCommandCount.h` | NEW. The measured constants (`kTelemetryOffCommandCount = 938`, `kTelemetryCommandCount = 2`) and the measurement record, shared by both registry tests. |
| `tests/src/core/ControlRegistryCommandCountTest.cpp` | NEW. `commandCountIsTheMeasuredSurface` — the ratchet in the configuration every lane builds (telemetry ON, stem split ON, no WASM). |
| `tests/src/core/ControlRegistryTest.cpp` | `:679` asserts `kTelemetryOffCommandCount` instead of the literal 863; stale measurement comment replaced; includes the header. 500 code lines (was 499) — the file-length ratchet forced the new slot into a companion file rather than growing this one past the limit (`gates-1.log`: `NEW: new file over 500 lines: tests/src/core/ControlRegistryTest.cpp (508)`). |
| `tests/CMakeLists.txt` | registers `src/core/ControlRegistryCommandCountTest.cpp` in `LMMS_TESTS`. |
| `tests/fork-sources.txt`, `tests/all-sources.txt` | the two new sources. |
| `tests/upstream-modifications.txt` | the `tests/CMakeLists.txt` entry, with its reason. |

No product code is touched: the registry was right, the measurement was wrong, and the fix is
where the measurement lives. No control command is added, so the `ControlCommandsSnapshot` canary
does not move (it still passes: 940 ids).

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | release configuration (telemetry ON, stem ON, no WASM): `commandCountIsTheMeasuredSurface` asserts 940 | PASS, `test-11-green.log` EXIT=0 |
| normal (OFF side) | telemetry-OFF build: the OFF slot asserts 938 | not executed here (no OFF build tree, see above); value derived 940 − 2 |
| failure | stale measurement (863): 940 ≠ 865 | FAIL, `test-10-red.log` CTEST_EXIT=8 |
| failure (OFF side) | stale measurement (863) with the kill switch off: 938 ≠ 863 | the same stale constant; the OFF slot reads it (`ControlRegistryTest.cpp:679`) |
| exhaustion | none: the count is a compile-time surface, no queue, buffer or limit is involved | n/a |
| reconfiguration | `WANT_WASM=ON` (adds `wasm.*`) and `WANT_STEM_SPLIT=OFF` (removes `stem.*`) are the other compile-time group switches; the new slot is compiled out there so a build is not failed for the option it chose, and the OFF slot keeps its previous unconditional behaviour | guarded at `ControlRegistryCommandCountTest.cpp:50`; no assertion added or removed for those configurations |
| audio thread | no product code changed; the test drives the registry on the main thread in `initTestCase` | n/a |
| platforms | `constexpr int` + QtTest only; no POSIX path, no Qt-6-only API | Windows/Qt5 builds unaffected |

## Commands and exit codes (copied from the logs; absolute paths and the log
redirections are in the log folder)

```
# measurement (build/tests)
QT_QPA_PLATFORM=offscreen python3 ../../../tests/control-commands-snapshot.py ../zene
EXIT=0     live ids 940; snapshot agrees 0 missing / 0 extra      (measure-1-snapshot.log)

# baseline in the configuration every lane builds, before any change
cmake --build build --target ControlRegistryTest -j4        BUILD_EXIT=0   (build-1.log)
ctest -R "^ControlRegistryTest$" --output-on-failure        CTEST_EXIT=0   (test-1-baseline.log)

# RED: the stale measurement (863) in place
cmake --build build --target ControlRegistryCommandCountTest -j4   BUILD_EXIT=0   (build-10-red.log)
ctest -R "^ControlRegistryCommandCountTest$" --output-on-failure   CTEST_EXIT=8   (test-10-red.log)
   FAIL!  Actual (ControlRegistry::instance()->commandCount()): 940
          Expected (expected)                                  : 865

# GREEN: the measured value (938)
cmake --build build --target ControlRegistryCommandCountTest ControlRegistryTest -j4
                                                            BUILD_EXIT=0   (build-11-green.log)
ctest -R "^ControlRegistry(CommandCount)?Test$" --output-on-failure
                                                            CTEST_EXIT=0   (test-11-green.log)

# 4b: reverse the fix, rebuild, run (must fail); re-apply, rebuild, run (must pass)
git diff -- tests/src/core/ControlRegistryCommandCount.h > .../fix.patch   GIT_DIFF_EXIT=0
git apply -R .../fix.patch                                  APPLY_REVERSE_EXIT=0
cmake --build build --target ControlRegistryCommandCountTest -j4
                                                            BUILD_EXIT=0   (build-12-red-final.log)
ctest -R "^ControlRegistryCommandCountTest$" --output-on-failure
                                                            CTEST_EXIT=8   (test-12-red-final.log)
git apply .../fix.patch                                     APPLY_FORWARD_EXIT=0
cmake --build build --target ControlRegistryCommandCountTest -j4
                                                            BUILD_EXIT=0   (build-13-green-final.log)
ctest -R "^ControlRegistryCommandCountTest$" --output-on-failure
                                                            CTEST_EXIT=0   (test-13-green-final.log)

# the whole ctest family
ctest -R "ControlRegistry" --output-on-failure   CTEST_EXIT=0, 6/6 passed  (test-14-family-final.log)

# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                            GATES_EXIT=0   (gates-4.log)
```

`fix.patch` is the one-line fix (`863` → `938`) in `tests/src/core/ControlRegistryCommandCount.h`;
the rest of the change is the regression test itself, which has to stay in place for a reversed
"product" hunk to mean anything. The full patch is in the log folder.

Gate table (`gates-4.log`; the earlier `gates-3.log` run passed the same rows before
the new test source was also registered in the whole-tree scope):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
The fix is the measured value, so the "reverted" state is the old value with the assertions intact:
`git apply -R fix.patch` (EXIT=0) → rebuild (EXIT=0) → `ctest` **EXIT=8**, `Actual 940 / Expected
865` (`test-12-red-final.log`); `git apply fix.patch` (EXIT=0) → rebuild (EXIT=0) → `ctest`
**EXIT=0** (`test-13-green-final.log`). The OFF-side value is not executed here: a telemetry-off
build tree cannot be created in this lane (the guard output is quoted above).

**The test is deterministic.** It reads one integer from the registry singleton that
`initTestCase` builds once with `Engine::init(true)` and `ControlRegistry::setReady(true)`: no clock,
no sleep, no thread, no file. Registration is static (`registerControlCommands` at
`src/core/ControlRegistry.cpp:133`), so the count cannot change between runs.

**The fix is at the cause and complete.** The stale figure had exactly two readers: the OFF
assertion (`ControlRegistryTest.cpp:679`) and its comment. Both now read the one constant in
`ControlRegistryCommandCount.h:46`, and the new slot reads the same constant, so the two
configurations cannot disagree. The comment that told future lanes to re-measure by hand is
replaced by the measurement record and the command that reproduces it.

**No collateral damage.** No product file is touched, so no project, save file or command path
changes behaviour. Nothing new runs on the audio thread. No limit or check was added that other
callers can exceed: the new assertion is compiled out in configurations that legitimately hold a
different count (`WANT_WASM=ON`, `WANT_STEM_SPLIT=OFF`), so those builds are not failed for the
option they chose. `ControlRegistryTest` stays at 500 code lines, the ratchet limit.

**ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is FIXED.

## Other findings

- `docs/KNOWN-LIMITATIONS.md:2867` still quotes the old hand-summed expression
  (`85 + 7 + 5 + 5 + 5 + 3 + 3 + 7`) as the count to re-measure. It is a stale documentation
  figure, unrelated to this defect; left alone.
- `ControlRegistryTest.cpp` sits exactly on the 500-code-line ratchet (`file-length-gate.sh`,
  code lines only). The next substantive addition there will have to split the file, as
  `8e48d6bd35` did for the WAV dither regression.
