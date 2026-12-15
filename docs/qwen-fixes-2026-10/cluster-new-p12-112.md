FIXED

# Cluster new-p12-112: phase-distance helpers return the wrong endpoint

## Finding and decision

The finding names two sites. One is REAL and fixed here; the other is already
fixed on this branch.

1. `src/core/LinkPhaseLock.cpp:46` (pre-fix) — `PhaseLock::signedDistance()` used
   `a - b - period * std::floor((a - b) / period + 0.5)`, which returns
   `-period/2` for an exact positive half-period. Its own contract, one line
   above the declaration, is `(-period/2, period/2]`
   (`include/LinkPhaseLock.h:104`), and the interval's positive boundary is a
   value inside it, so the implementation contradicted the documented tie
   convention. **REAL.**
   - Consumer: `src/core/AbletonLinkBridge.cpp:275` builds the report's
     `phaseErrorBeats` from this helper; `src/core/ControlCommandsLink.cpp:156`
     publishes it as `phase_error_beats`. Its contract is stated at
     `include/LinkSync.h:162` ("session phase minus engine phase, wrapped to
     (-quantum/2, quantum/2]"). At an exact half quantum the sign was the
     opposite of what the contract says.
2. `src/core/LinkSync.cpp:103` (historical) — `LinkSyncEngine::signedPhaseDifference()`
   is already fixed on this branch: `src/core/LinkSync.cpp:104-113` uses
   `a - b - period * std::ceil((a - b) / period - 0.5)` with the comment "which
   preserves the positive half-period tie in (-period/2, period/2]", and
   `tests/src/core/ControlLinkCommandsTest.cpp:420-424`
   (`exactHalfQuantumErrorsUseThePositiveBoundary`) pins `+2` and `-2` with a
   period of 4 to `+2`. That change came with cluster new-p10-212
   (`docs/qwen-fixes-2026-10/cluster-new-p10-212.md`), which reported that
   "the historical `LinkPhaseLock.cpp` named in the finding is absent from this
   worktree". It is not absent: it is the other site, and it still had the old
   formula. **ALREADY-FIXED for `LinkSync.cpp`; the remaining site is the fix
   below.**

## Change

`src/core/LinkPhaseLock.cpp:43-51` — the same rule as the already-fixed sibling,
so the two report paths cannot disagree at the tie:

```cpp
return a - b - period * std::ceil((a - b) / period - 0.5);
```

The non-positive-period passthrough (`period` not > 0 returns `a - b`) is
unchanged. No header change, so no header rebuild beyond the library and the
test that already includes it (both rebuilt below). `nextPhaseMatch()` is a
different contract (the first beat at or after `fromBeat`), and `wrapPhase()`
(`src/core/LinkSync.cpp:78`) is the unsigned phase in `[0, period)`; neither was
touched.

Regression test: `tests/src/core/LinkPhaseLockTest.cpp:139-155`
(`exactHalfPeriodDistancesUseThePositiveBoundary`) and
`tests/src/core/LinkPhaseLockTest.cpp:157-167`
(`distancesEitherSideOfTheTieAreUnchanged`, the collateral-damage guard: values
either side of the tie and the degenerate periods still return what they did).

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | off-tie distances, both signs | `phaseHelpers()` (existing) and `distancesEitherSideOfTheTieAreUnchanged()` |
| failure (the bug) | exact half-period, period 4: `+2` and `-2` → `+2`; one period up `6 - 0` → `+2`; tie inside the range `1 - (-1)` → `+2` | `exactHalfPeriodDistancesUseThePositiveBoundary()` |
| reconfiguration | a different quantum (period 2): `+1` and `-1` → `+1`; a period that cannot be a period (0, -4) is passed through unchanged | both new slots |
| exhaustion | not applicable: pure `double` arithmetic, no resource, no buffer, no allocation | — |
| audio thread | `std::ceil` on two doubles only: no allocation, no lock, no wait, no logging. The follower's period is measured by `theFollowerPeriodDoesNotAllocate()`, which still reports `allocations=0 over 64 periods` (log `test-1-red.log`) | `tests/src/core/LinkPhaseLockTest.cpp` |
| platforms | `std::ceil` from `<cmath>`, already included; no Qt or platform API added, so the Qt 5 / MSVC CI build sees the same code | `src/core/LinkPhaseLock.cpp` |

## Evidence: exact commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-112.r1/logs`.
`$L` is that directory below; the commands were run in the worktree root, the
ctest ones in `build/tests` as the rules require.

| Step | Command | EXIT | Result |
|---|---|---:|---|
| build the test before any change | `cmake --build build --target LinkPhaseLockTest -- -j4 > $L/build-1.log 2>&1; rc=$?; echo EXIT=$rc` | 0 | built |
| baseline run | `ctest -R '^LinkPhaseLockTest$' --output-on-failure > $L/test-0-baseline.log 2>&1` | 0 | 1/1 passed |
| RED build (test added, product unchanged) | `cmake --build build --target LinkPhaseLockTest -- -j4 > $L/build-2-red.log 2>&1` | 0 | built |
| **RED** | `ctest -R '^LinkPhaseLockTest$' --output-on-failure > $L/test-1-red.log 2>&1` | **8** | `FAIL!  : LinkPhaseLockTest::exactHalfPeriodDistancesUseThePositiveBoundary() ... Actual (PhaseLock::signedDistance(2.0, 0.0, 4.0)): -2 ... Expected (2.0): 2 ... Loc: [../../tests/src/core/LinkPhaseLockTest.cpp(149)]`, totals 17 passed / 1 failed |
| GREEN build (fix + `zene`) | `cmake --build build --target zene LinkPhaseLockTest -- -j4 > $L/build-3-green.log 2>&1` | 0 | built |
| GREEN | `ctest -R '^LinkPhaseLockTest$' --output-on-failure > $L/test-2-green.log 2>&1` | 0 | 1/1 passed |
| family build (`ControlLinkCommandsTest`, the sibling helper's test) | `cmake --build build --target ControlLinkCommandsTest -- -j4 > $L/build-4-family.log 2>&1` | 0 | built |
| family run | `ctest -R '^(LinkPhaseLockTest\|ControlLinkCommandsTest)$' --output-on-failure > $L/test-3-family-green.log 2>&1` | 0 | 2/2 passed (#89, #703) |
| negative control: revert the product change | `git diff -- src/core/LinkPhaseLock.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 | patch reversed |
| rebuild reverted code | `cmake --build build --target zene LinkPhaseLockTest -- -j4 > $L/build-5-reverted.log 2>&1` | 0 | built |
| **negative-control RED** | `ctest -R '^LinkPhaseLockTest$' --output-on-failure > $L/test-4-red-after-revert.log 2>&1` | **8** | the same assertion fails: `signedDistance(2.0, 0.0, 4.0)` → `-2` |
| restore the fix | `git apply $L/fix.patch` | 0 | restored |
| rebuild restored code | `cmake --build build --target zene LinkPhaseLockTest -- -j4 > $L/build-6-restored.log 2>&1` | 0 | built |
| GREEN after the negative control | `ctest -R '^(LinkPhaseLockTest\|ControlLinkCommandsTest)$' --output-on-failure > $L/test-5-green-restored.log 2>&1` | 0 | 2/2 passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1; rc=$?; echo EXIT=$rc` | 0 | `RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS |

The negative-control RED and the restore were both rebuilt and rerun, so the
test is proven to depend on the product change and on nothing else.

## Registration, realtime, undo, data

- Registration: no new product file and no inherited file changed. Both files
  (`src/core/LinkPhaseLock.cpp`, `tests/src/core/LinkPhaseLockTest.cpp`) are
  already in `tests/fork-sources.txt` (lines 2154 and 2928) and in
  `tests/all-sources.txt`; `tests/CMakeLists.txt:1894` already registers the
  test. Nothing to add, and `fork-sources` / `all-sources-reproduce` PASS.
- Realtime: the changed function is arithmetic on two doubles; `std::ceil` does
  not allocate, lock, wait or log. The follower's per-period allocation test in
  the same binary still measures 0.
- Undo and commands: no control command, schema or transaction is touched, so
  the ControlCommandsSnapshot canary is unchanged.
- Saved data: no file format, project element or persistence path is involved;
  old projects load exactly as before.

## Self-check

Answers to the five ASK items of `submit_check.py`.

1. **"The regression test FAILS with your product change reverted and PASSES
   with it (exit codes)."** Proven both ways. Test written first, product code
   untouched: `test-1-red.log`, EXIT=8, `FAIL! :
   exactHalfPeriodDistancesUseThePositiveBoundary() ... Actual
   (PhaseLock::signedDistance(2.0, 0.0, 4.0)): -2 ... Expected (2.0): 2`. Fix in
   place: `test-2-green.log`, EXIT=0, 1/1. Then the explicit revert cycle:
   `git diff -- src/core/LinkPhaseLock.cpp > $L/fix.patch && git apply -R
   $L/fix.patch` EXIT=0, rebuild `build-5-reverted.log` EXIT=0,
   `test-4-red-after-revert.log` EXIT=8 (same assertion), `git apply
   $L/fix.patch` EXIT=0, rebuild `build-6-restored.log` EXIT=0,
   `test-5-green-restored.log` EXIT=0, 2/2.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name
   the seam or injected values it uses)."** Both new slots use literal values
   only: `signedDistance(2.0, 0.0, 4.0)`, `(-2.0, 0.0, 4.0)`, `(6.0, 0.0, 4.0)`,
   `(1.0, -1.0, 4.0)`, `(1.0, 0.0, 2.0)`, `(-1.0, 0.0, 2.0)`, `(1.5, 0.0, 4.0)`,
   `(-1.5, 0.0, 4.0)`, `(2.5, 0.0, 4.0)`, `(3.0, 1.0, 0.0)`, `(3.0, 1.0, -4.0)`.
   No seam is needed and none is used: no clock, no sleep, no thread, no
   network, no engine and no GUI in either slot. That is why they were put in
   `LinkPhaseLockTest`, which is a `QTEST_GUILESS_MAIN` binary.
3. **"The fix is at the cause and complete: every caller and sibling of what
   you changed was checked and stays consistent."** The cause is the wrap
   formula at `src/core/LinkPhaseLock.cpp:46`. Callers: exactly one,
   `src/core/AbletonLinkBridge.cpp:275` (`link::PhaseLock::signedDistance`, no
   other reference in the tree), surfaced at
   `src/core/ControlCommandsLink.cpp:156`. Siblings: the same family's other
   report helper, `LinkSyncEngine::signedPhaseDifference`
   (`src/core/LinkSync.cpp:104-113`), is already on `ceil(x - 0.5)` and is
   pinned by `tests/src/core/ControlLinkCommandsTest.cpp:420-424`; both report
   paths now return the same value for the same tie. `PhaseLock::nextPhaseMatch`
   (first beat at or after `fromBeat`) and `LinkSync.cpp:78` `wrapPhase`
   (`[0, period)`) have different contracts and were left alone. `#include
   <cmath>` was already there; no header declaration changed.
4. **"No collateral damage: old projects and saved data still load as before,
   and any limit or check you added does not hit other callers that legitimately
   exceed it."** No limit or check was added; only the tie endpoint moved. No
   file format, project element, schema, command or transaction is touched, so
   old projects and saved data are unaffected by construction, and
   `ControlCommandsSnapshot` (the command-surface canary) is not changed.
   Behaviour at every non-tie input is pinned unchanged by
   `distancesEitherSideOfTheTieAreUnchanged()` and by the existing
   `phaseHelpers()`, both green in `test-5-green-restored.log`.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
   or the intended contract that shows it."** The cluster verdict is FIXED, but
   the finding names a second site and that one is ALREADY-FIXED on this branch:
   `src/core/LinkSync.cpp:110-112` already computes
   `a - b - period * std::ceil((a - b) / period - 0.5)` (comment: "preserves the
   positive half-period tie in (-period/2, period/2]"), and
   `tests/src/core/ControlLinkCommandsTest.cpp:420-424` asserts `+2` for both
   `(2, 0, 4)` and `(-2, 0, 4)`. The intended contract at both sites is
   `include/LinkPhaseLock.h:104` and `include/LinkSync.h:318-320`.

Also: no skip was added (`QSKIP`, `QEXPECT_FAIL` and friends are absent from the
two new slots), no assertion weakened, no gate or baseline edited, and the
family still passes (#89 `ControlLinkCommandsTest`, #703 `LinkPhaseLockTest`,
2/2 in `test-5-green-restored.log`).

## Other findings

- `tests/src/core/AbletonLinkSessionTest.cpp:88-91` carries a test-local copy of
  the same helper, `phaseDistance()`, with the same comment ("a - b wrapped into
  (-period/2, period/2]") and the same old `floor` formula. It is test
  scaffolding, not product code, and its only use
  (`AbletonLinkSessionTest.cpp:156-158`) compares `|error| < 0.005`, where the
  tie convention cannot change the result. Left unchanged on purpose: changing
  another test file for a value its assertion cannot observe is collateral.
  Worth folding into the product helper when that test is next touched.
