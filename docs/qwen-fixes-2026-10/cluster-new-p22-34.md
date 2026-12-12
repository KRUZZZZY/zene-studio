FIXED

# Cluster new-p22-34: crossfader position accepts NaN through clamp

`mixer.crossfader` stored a NaN `position` as the crossfader's position, because `std::clamp` returns
its value unchanged when neither comparison is true and both are false for NaN. A non-finite position
is now refused with `invalid_args` before the clamp; a finite one, inside or beyond the travel,
clamps exactly as before.

## Evidence: the defect was real

| Claim | Evidence |
|---|---|
| The clamp cannot reject a NaN | Before the change, `src/core/ControlCommandsMixerMeters.cpp:143` was `const auto after = static_cast<float>(std::clamp(args.value("position").toDouble(), -1.0, 1.0));`. `std::clamp(v, lo, hi)` returns `v` when `!(v < lo)` and `!(hi < v)`; for NaN both are true, so it returned NaN. |
| NaN reached the store unchecked | `include/MixerOptions.h:65`: `void setCrossfader(float position) { m_crossfader.store(std::clamp(position, -1.f, 1.f), ...); }` - the same clamp, so the NaN was stored, not clamped. |
| The args schema cannot stop it | The command declares `{position, numberProperty()}` (`src/core/ControlCommandsMixerMeters.cpp:238`), i.e. `type: number` with no `minimum`/`maximum`. `src/core/ControlSchema.cpp:49` accepts any double as a number, and `checkRange` (`:84-86`, `:88-100`) compares with `<`/`>`, which are false for NaN - so a NaN passes validation and the handler was the only guard. |
| The handler is where a QJsonValue double arrives | `src/core/ControlRegistry.cpp:255` validates and then runs the handler; `QJsonValue` holds a non-finite double in memory, so an in-process caller (a menu, a script bridge, a test) can hand the handler a NaN even though a JSON document cannot spell one. |
| Project loading was already guarded, the command was not | `src/core/MixerOptions.cpp:81-83` (cluster new-p10-252) refuses a non-finite stored value on load and keeps `loadingNanCrossfaderUsesCentre` green; the command was the remaining way in. |

RED before the fix (test first written in `tests/src/core/MixerToolsTest.cpp`, log `test-1.log`,
EXIT=8):

```
FAIL!  : MixerToolsTest::aNanCrossfaderPositionIsRefused() '!refused.ok' returned FALSE. ()
   Loc: [../../tests/src/core/MixerToolsTest.cpp(618)]
FAIL!  : MixerToolsTest::anInfiniteCrossfaderPositionIsRefused() '!refused.ok' returned FALSE. ()
   Loc: [../../tests/src/core/MixerToolsTest.cpp(637)]
Totals: 29 passed, 2 failed, 0 skipped, 0 blacklisted, 546ms
```

## The fix

`src/core/ControlCommandsMixerMeters.cpp:129-148` - a new helper, `setCrossfaderPosition(args, before)`:

- `:136` a call without `position` is still a report and changes nothing;
- `:138-143` `!std::isfinite(requested)` is refused with `InvalidArgs` **before** the clamp, so neither a
  NaN nor an infinity is stored (the finding's "validate finite and range before clamping");
- `:144-146` a finite request is clamped to the travel and set with its one undo step, as before.

The handler (`src/core/ControlCommandsMixerMeters.cpp:151-174`) now calls that helper and returns its
failure *before* it touches a channel's side (`:162-163`), so a refused call changes nothing at all. The
helper carries the branch instead of the handler so the handler's CCN stays at its measured 10 (the
complexity ratchet keys `crossfader@src/core/ControlCommandsMixerMeters.cpp`; it has no baseline entry,
so any rise would have been a regression). No control command was added, so `ControlCommandsSnapshot`
is unchanged.

## The regression test

`tests/src/core/MixerCrossfaderPositionTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt` and `tests/all-sources.txt`):

| Case | Path covered |
|---|---|
| `aNanCrossfaderPositionIsRefused` | failure path: NaN refused with `invalid_args`, the position it found is kept, `std::isfinite` holds, and `control.transactions`' count is unchanged (a refusal is no undo step) |
| `anInfiniteCrossfaderPositionIsRefused` | failure path: `+inf` and `-inf` refused, and a `side` sent with the refused position is not applied (the refusal precedes the side) |
| `aFiniteCrossfaderPositionBeyondTheTravelStillClamps` | normal path and no-collateral path: `3.5` -> `1.0`, `-3.5` -> `-1.0`, a call with no `position` still only reports |

Exhaustion and reconfiguration paths: not applicable - the handler owns no bounded resource, runs on the
UI thread (`ControlRegistry::runOnUiThread`) and reads no project state, so there is nothing to exhaust
and no reload path to reconfigure. Audio-thread constraints: nothing here runs per period; the change is
in a command handler, allocates only the failure message on the invalid path, takes no lock and logs
nothing. Supported-platform build requirements: `std::isfinite` (`<cmath>`, already included at
`src/core/ControlCommandsMixerMeters.cpp:25`) and `QJsonValue(double)`, both Qt 5 and Qt 6, MSVC and GCC.

Why the test moved out of `MixerToolsTest.cpp`: the file-length gate refused the growth
(`feature-check-1.log`: `NEW: new file over 500 lines: tests/src/core/MixerToolsTest.cpp (551)`), so
`MixerToolsTest.cpp` is back to its base content and the regression lives in its own registered file,
still covered by the same `ctest` family run.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-34.r1/logs`; every command ended in
`; rc=$?; echo EXIT=$rc; exit $rc` and the EXIT below is the one it printed.

| # | Command (run from the worktree unless it says otherwise) | Exit | Log |
|---|---|---:|---|
| 1 | `cmake --build build -j4 --target zene MixerToolsTest > .../build-1.log 2>&1` | 0 | build-1.log |
| 2 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure > .../test-1.log 2>&1` | 8 | test-1.log - the two new cases FAIL, as required |
| 3 | `cmake --build build -j4 --target zene MixerToolsTest > .../build-2.log 2>&1` | 0 | build-2.log |
| 4 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure > .../test-2.log 2>&1` | 0 | test-2.log |
| 5 | `cd build/tests && ctest -R '^MixerToolsTest$' -V > .../test-3-verbose.log 2>&1` | 0 | test-3-verbose.log: 31 passed, 0 failed, the three new slots PASS |
| 6 | `cd build/tests && ctest -R '^(MixerToolsTest\|WideDiscreteBusTest\|MixerMaskingReportTest\|MixerStripTest\|ReversibilityContractTest\|ControlRegistryTest\|ControlResultSchemaTest)$' --output-on-failure > .../test-4-family.log 2>&1` | 8 | test-4-family.log: `MixerToolsTest` passed; the other six are registered but **not built in this tree** (`Not Run`, no executable) |
| 7 | `cmake --build build -j4 --target WideDiscreteBusTest ReversibilityContractTest > .../build-3-family.log 2>&1` | 0 | build-3-family.log |
| 8 | `cd build/tests && ctest -R '^(MixerToolsTest\|WideDiscreteBusTest\|ReversibilityContractTest)$' --output-on-failure > .../test-5-family.log 2>&1` | 0 | test-5-family.log: 3/3 passed |
| 9 | `git diff -- src/core/ControlCommandsMixerMeters.cpp > .../fix.patch` | 0 (`WRITE_EXIT`) | fix.patch |
| 10 | `git apply -R .../fix.patch` | 0 (`REVERSE_EXIT`) | product fix removed |
| 11 | `cmake --build build -j4 --target zene MixerToolsTest > .../build-4-reversal.log 2>&1` | 0 | build-4-reversal.log |
| 12 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure > .../test-6-reversal-red.log 2>&1` | 8 | test-6-reversal-red.log - the same two cases FAIL without the fix |
| 13 | `git apply .../fix.patch` | 0 (`REAPPLY_EXIT`) | product fix restored |
| 14 | `cmake --build build -j4 --target zene MixerToolsTest > .../build-5-restore.log 2>&1` | 0 | build-5-restore.log |
| 15 | `cd build/tests && ctest -R '^MixerToolsTest$' --output-on-failure > .../test-7-reversal-green.log 2>&1` | 0 | test-7-reversal-green.log |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-1.log 2>&1` | 1 | feature-check-1.log: only `file-length` FAIL (MixerToolsTest.cpp 551 code lines) - the test moved out |
| 17 | `git apply -R .../fix.patch` (final artifact, product fix off) | 0 (`REVERSE_EXIT`) | - |
| 18 | `cmake --build build -j4 --target zene MixerCrossfaderPositionTest > .../build-6-newtest-red.log 2>&1` | 2 | build-6-newtest-red.log: `No rule to make target` - CMake regenerated its makefiles inside this build after the new `tests/CMakeLists.txt` entry; the target exists from the next run |
| 19 | `cmake --build build -j4 --target zene MixerCrossfaderPositionTest > .../build-7-newtest-red.log 2>&1` | 0 | build-7-newtest-red.log |
| 20 | `cd build/tests && ctest -R '^MixerCrossfaderPositionTest$' --output-on-failure > .../test-8-newtest-red.log 2>&1` | 8 | test-8-newtest-red.log: `2 failed`, 3 passed - the new file's RED |
| 21 | `git apply .../fix.patch` | 0 (`REAPPLY_EXIT`) | - |
| 22 | `cmake --build build -j4 --target zene MixerCrossfaderPositionTest > .../build-8-newtest-green.log 2>&1` | 0 | build-8-newtest-green.log |
| 23 | `cd build/tests && ctest -R '^(MixerCrossfaderPositionTest\|MixerToolsTest\|WideDiscreteBusTest\|ReversibilityContractTest)$' -V > .../test-9-green-family.log 2>&1` | 0 | test-9-green-family.log: 4/4 executables, `100% tests passed`; the three new slots PASS |

The RED of the final artifact is #20 (`EXIT=8`), produced by reversing only the product file (#17) and
rebuilding (#19); its GREEN is #23 (`EXIT=0`) after restoring the fix (#21) and rebuilding (#22). The
first RED (#2, `EXIT=8`) is the same two assertions failing before the fix was ever written, when the
regression still lived in `MixerToolsTest.cpp`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-2.log 2>&1`
- EXIT=0, and the table it printed:

```
feature-check kads-new-p22-34 (base 3f0657056, 6 changed files; logs in .../build/feature-check)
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

The first gate run of this session (`feature-check-1.log`, EXIT=1) failed only on `file-length`
(`NEW: new file over 500 lines: tests/src/core/MixerToolsTest.cpp (551)`); that is why the regression
moved to its own file (row 16 above). The gate was not weakened or re-anchored.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-34`
- `submit-1.log` reported the three pre-commit items (no commit yet, dirty tree, tests uncommitted) and
  five ASK items;
- `submit-2.log`, after the fix commit: every check PASS, `RESULT: PASS - submit`, with a sixth ASK about
  the sibling commands of the changed file;
- `submit-3.log`, after that answer was added (this commit): every check PASS, `RESULT: PASS - submit`,
  EXIT=0, and none of the ASK items left unanswered below.

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Rows 17-23: fix reverted (`REVERSE_EXIT=0`), rebuilt (`build-7-newtest-red.log`, EXIT=0),
`ctest -R '^MixerCrossfaderPositionTest$'` -> **EXIT=8**, `2 failed` in `test-8-newtest-red.log`
(`FAIL! : aNanCrossfaderPositionIsRefused() '!refused.ok' returned FALSE`,
`FAIL! : anInfiniteCrossfaderPositionIsRefused() '!refused.ok' returned FALSE`). Fix restored
(`REAPPLY_EXIT=0`), rebuilt (`build-8-newtest-green.log`, EXIT=0), same ctest -> **EXIT=0**, all three
cases PASS in `test-9-green-family.log` (`357: PASS : ...aNanCrossfaderPositionIsRefused()` etc.).

**? The test is deterministic: no wall-clock timing, sleeps or races.**
The seam is the command surface: `ControlRegistry::instance()->invoke("mixer.crossfader", args)` with a
non-finite `double` injected directly into a `QJsonValue` - no clock, no sleep, no second thread.
`initTestCase` calls `Engine::audioEngine()->audioDev()->stopProcessing()` and the assertions read
`MixerOptions::instance().crossfader()` and `control.transactions`' `count` synchronously in the same
thread. No `QSKIP`, `QEXPECT_FAIL`, `xfail` or skip of any kind is used.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked.**
Every path into the store: (a) the command, now guarded
(`src/core/ControlCommandsMixerMeters.cpp:138-143`); (b) project load, already guarded
(`src/core/MixerOptions.cpp:81-83`, unchanged, `loadingNanCrossfaderUsesCentre` passes); (c) the public
inline setter `include/MixerOptions.h:65`, whose own `std::clamp` still passes a NaN - it has no caller
left that can supply one, and hardening it is listed under Other findings because it is a header change
outside this finding. The only product caller of the command is the GUI entry
`src/gui/shell/ShellMenuEntries.cpp:131` (sends `position: 0.0`, finite). The other test that drives the
command, `tests/src/core/WideDiscreteBusTest.cpp:473-507` (positions -0.5, 0.5, 1.0), passes, as does
`ReversibilityContractTest` (the `mixer.crossfader` reversibility row) - `test-9-green-family.log`, 4/4.
One undo step is preserved: `MixerToolsTest::theCrossfaderFadesItsSidesOnly` and
`settingCrossfaderPositionAndSideUsesOneUndoStep` pass (31 passed, 0 failed in `test-9`), and a refused
call records no step (`aNanCrossfaderPositionIsRefused` compares `control.transactions`' count). No
control command was added, so `ControlCommandsSnapshot` does not move. The sibling NaN clamp in
`monitor.control_room` is reported, not changed.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers that legitimately exceed it.**
`MixerOptions::load`'s path is untouched, so a saved project loads exactly as before
(`loadingNanCrossfaderUsesCentre` passes). The added check refuses only values that are not numbers;
a finite position beyond the travel still clamps to its end - `3.5 -> 1.0` and `-3.5 -> -1.0` asserted in
`aFiniteCrossfaderPositionBeyondTheTravelStillClamps` (PASS) - and a call with no `position` is still a
read-only report (`report.result.position == -1.0`). One intended narrowing beyond NaN, stated: `+/-inf`
is now refused instead of being clamped to an end of travel; no caller sends it
(`ShellMenuEntries.cpp:131` sends 0.0; load sanitises; the existing crossfader test uses finite values),
and an infinity was never a position the fader travel could express. Nothing on the audio path changed:
this is a UI-thread command handler, no per-period code, no allocation, lock or log added except the
failure message built on the invalid path only.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.**
Not applicable - the verdict is FIXED, and "Evidence: the defect was real" above gives the code
(`include/MixerOptions.h:65`, the pre-fix `src/core/ControlCommandsMixerMeters.cpp:143`,
`src/core/ControlSchema.cpp:49,84-100`) plus the RED runs (`test-1.log`, `test-8-newtest-red.log`) that
show the NaN was stored.

**? Sibling commands in the command files you changed - confirm each is consistent with your fix.**
Only one command file changed, `src/core/ControlCommandsMixerMeters.cpp`, and it registers five commands:

- `mixer.crossfader` (`:235`) - the command fixed here; its three cases pass in `test-9-green-family.log`.
- `mixer.send_meters` (read only, `:218`) - takes `channel` only and writes nothing; no position and
  no clamp, so it cannot carry a NaN into a store. Unaffected.
- `mixer.eq_compare` (read only, `:222`) - `points` goes through `toInt` and `std::clamp(..., 2, 128)`,
  so a non-finite double becomes 0 and is clamped to 2; nothing is stored. Unaffected
  (`sendMetersAndEqCompare` passes).
- `monitor.control_room` (`:228`) - clamps `trim_db` and `dim_db` with the same `std::clamp`, so it is
  the same defect class; `controlroom::setState` sanitises non-finite values before the audio path reads
  them, which is why `theControlRoomSurvivesAnOutOfRangeState` passes. It is listed under Other findings
  and was not changed here (it is a different command, outside this finding's scope).
- `browser.preview_output` (`:240`) - takes `channel` (a string id) and stores a channel index; no
  float position and no clamp. Unaffected. The other `browser.*` verbs the check lists
  (`browser.browse`, `browser.peaks_start`, ...) are registered in `src/core/ControlCommandsBrowser.cpp`,
  which this change does not touch.

## Other findings

1. `include/MixerOptions.h:65` - `MixerOptions::setCrossfader` clamps with the same `std::clamp`, so a
   direct C++ caller could still store a NaN and the getter would return it to the mixer maths. The
   command now refuses non-finite input and project loading already refuses it
   (`src/core/MixerOptions.cpp:81-83`), so no shipped path can reach it; hardening the inline setter is a
   header change with a wider rebuild and belongs to its own unit.
2. `src/core/ControlCommandsMixerMeters.cpp:205-207` - `monitor.control_room` clamps `trim_db` and
   `dim_db` with the same `std::clamp`, so a NaN there also passes through the clamp; the module's
   `controlroom::setState` sanitises non-finite values before they reach the audio path, which is why
   `theControlRoomSurvivesAnOutOfRangeState` is green. Same defect class, different command - not changed
   here.
