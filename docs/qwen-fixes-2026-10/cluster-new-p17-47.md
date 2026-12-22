FIXED

# new-p17-47: Qt 5 JSON integer conversion can silently change large values

## Verdict evidence

REAL, now fixed. `include/DeprecationHelper.h:106-120` (`jsonInteger()`, Qt 5 branch) validated only
wholeness and the 2^63 range, then cast the double back to `qint64`. Qt 5 stores every JSON number as a
`double`, so a parsed `9007199254740993` arrives as `9007199254740992.0` and was returned unchanged —
an altered integer handed back as if it were the parsed one. The in-tree precedent for the exact bound
is `src/gui/CommandMetadata.cpp:264-265` (`MaxExactWhole = 9007199254740992.0; // 2^53`, strict `<`).

Fix at the cause: the Qt 5 branch now also rejects `std::abs(number) >= 9007199254740992.0`
(`include/DeprecationHelper.h:119`), returning the caller's default — the same conservative treatment
`CommandMetadata.cpp:265` uses for whole-number formatting. The Qt 6 branch is untouched: it delegates
to `QJsonValue::toInteger`, which can hold programmatic `qint64` values above 2^53 exactly, so bounding
it would break legitimate callers. The parity comment at `include/DeprecationHelper.h:104-109` now states
the deliberate tightening instead of claiming exact parity.

## Callers / siblings checked

All `jsonInteger()` call sites read frames, bytes or milliseconds far below 2^53 and already handle the
default sentinel: `src/gui/BrowserResults.cpp:108-110` (default 0, sentinels `sizeBytes < 0` /
`modifiedMs <= 0`), `tests/src/core/ScriptClockTest.cpp:409,416` (default -1),
`tests/src/core/ControlSuccessPathsTest.cpp:308` (default 0), `src/core/ControlCommandsRecordTools.cpp:114`.
No saved-project XML path, undo path or realtime-thread path goes through this helper; the change adds no
allocation, lock or log on any thread and therefore cannot affect the audio thread or undo step count.

## Regression test

Extended the existing harness `tests/Qt5JsonIntegerCheck.py` (registered `tests/CMakeLists.txt:11185-11188`)
with a fourth, runtime layer: it compiles, links and runs a small Qt 5 program
(`pkg-config Qt5Core`) that parses JSON text via `QJsonDocument::fromJson` and asserts
`jsonInteger(value, -1)`: `9007199254740993` -> -1, `-9007199254740993` -> -1 (both were
9007199254740992 / -9007199254740992 before the fix), `9007199254740991` -> exact, `42` -> 42,
`0` -> 0, `1.5` -> -1, `9223372036854775808` -> -1, constructed `2^63` double -> -1. Deterministic:
no wall clock, sleeps or races; JSON parse rounding is IEEE-deterministic.

## Commands and exit codes (logs in .../logs)

| step | command | EXIT |
|---|---|---|
| RED (direct script, before fix) | `python3 tests/Qt5JsonIntegerCheck.py` | 1 (`red-1.log`: returns 9007199254740992) |
| GREEN (direct script, after fix) | `python3 tests/Qt5JsonIntegerCheck.py` | 0 (`green-1.log`) |
| Rebuild `zene` + `ScriptClockTest` | `cmake --build build --target zene ScriptClockTest -j4` | 0 (`green-build.log`) |
| Proof RED (fix reverted, rebuilt) | `git apply -R fix.patch && cmake --build build --target ScriptClockTest -j4 && ctest -R '^Qt5JsonIntegerCheck$'` | 8 (`red-ctest2.log`) |
| Proof GREEN (fix re-applied, rebuilt) | `git apply fix.patch && ctest -R '^(Qt5JsonIntegerCheck\|ScriptClockTest)$'` | 0 (`green-ctest.log`) |
| Gates | `python3 .../feature_check.py <worktree>` | 0, all PASS (`feature-check.log`) |

## Self-check

`submit_check.py ... new-p17-47` printed `RESULT: PASS - submit` (exit 0, `submit-check-1.log`) with no
FAIL and five ASK items, answered here with evidence:

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." —
  `git apply -R fix.patch`, rebuilt `ScriptClockTest`, `ctest -R '^Qt5JsonIntegerCheck$'` exited 8:
  the runtime probe returned 9007199254740992 for `9007199254740993` and -9007199254740992 for
  `-9007199254740993` (`red-ctest2.log` lines 5-6). After `git apply fix.patch` and rebuilding
  `zene` + `ScriptClockTest`, `ctest -R '^(Qt5JsonIntegerCheck|ScriptClockTest)$'` exited 0, 2/2
  passed (`green-ctest.log`).
- "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses)." — There is no timing, sleep or concurrency anywhere in the new layer. The seam is
  injected literal JSON text parsed by `QJsonDocument::fromJson` (`{"v":9007199254740993}`, …) plus one
  constructed `QJsonValue(9223372036854775808.0)`; IEEE round-to-nearest makes the Qt 5 double parse of
  those literals identical on every run and platform.
- "The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent." — The cause is the Qt 5 branch's missing exact-integer bound
  (`include/DeprecationHelper.h:119`); now `|number| >= 2^53` returns the default, matching the
  `std::abs(number) < 9007199254740992.0` bound in `src/gui/CommandMetadata.cpp:264-265`. Every
  `jsonInteger()` caller was re-checked (section above): `BrowserResults.cpp:108-110`,
  `ScriptClockTest.cpp:409,416`, `ControlSuccessPathsTest.cpp:308`,
  `ControlCommandsRecordTools.cpp:114` — all read frames/bytes/ms far below 2^53 and already treat the
  returned default (0 or -1) as "unknown/absent". The Qt 6 branch still delegates to
  `QJsonValue::toInteger`, so exact programmatic `qint64` values above 2^53 keep working there.
- "No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it." — Saved projects are XML; this helper
  only reads JSON command/state payloads, whose integer fields (frames, bytes, ms) are orders of
  magnitude below 2^53, so nothing previously loadable changes meaning. Values at/above 2^53 arriving
  over JSON on Qt 5 were never exactly representable — the previous behaviour returned a silently
  altered number, which is the defect; returning the caller-supplied default is the intended
  conservative outcome and is exactly what those callers already handle. On Qt 6 nothing changed at all.
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it." — Not applicable: the verdict is FIXED (first line of this report). The pre-fix code
  at `include/DeprecationHelper.h:111-118` (wholeness + 2^63 range only) is the evidence the bug was
  real; see `red-1.log` and `red-ctest2.log`.

## Other findings

None.
