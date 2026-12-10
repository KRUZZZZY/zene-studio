ALREADY-FIXED

# Cluster new-p17-16: `note.velocity_scale` accepts a NaN factor

## Verdict

ALREADY-FIXED on this branch. The finding is real in its original form, but
cluster new-p15-16 already landed the exact fix named in the finding
("Reject non-finite values in `readNumber()` before checking the range")
and its regression test, and that commit is an ancestor of HEAD. No
product or test code is changed by this job; the only committed file is
this report.

## Code evidence (current tree)

- `src/core/ControlCommandsNoteTransform.cpp:174` — `readNumber()` rejects
  non-finite values first:
  `if (!std::isfinite(number) || number < minimum || number > maximum)`,
  returning a typed `ControlErrorKind::InvalidArgs` failure at `:176-179`.
  The comment at `:170-173` states the reason: NaN compares false against
  both bounds, so it previously passed and reached the `std::lround`
  scaling in `velocityScale`.
- `src/core/ControlCommandsNoteTransform.cpp:318` — the sole caller:
  `velocityScale` reads `factor` via
  `readNumber(args, "factor", 0.0, kMaxVelocityFactor, &factor, &error)`
  and returns the error before any scaling (`:319-321`). A fff grep for
  `readNumber` in this file returns only this definition and this caller
  (plus an unrelated JUCE symbol of the same name in CarlaBase).
- `src/core/ControlCommandsNoteTransform.cpp:144-146` — the sibling reader
  `readInteger()` (used by `note.transpose` for `semitones` and by
  `note.velocity_offset` for `delta`) carries the same `std::isfinite`
  guard, and guards its cast to `int` with it, so the integer siblings are
  consistent with `readNumber`.
- `src/core/ControlCommandsNoteTransform.cpp:61` — `<cmath>` is already
  included; `std::isfinite` is plain C++20, no Qt-6-only API.
- `tests/src/core/ControlNoteScaleVerbsTest.cpp:458-468` —
  `nonfiniteVelocityScaleFactorIsRefused()` drives the real
  `note.velocity_scale` command with `factor = std::nan("0")`, asserts
  `!scaled.ok`, `errorKind == InvalidArgs`, and that the note's velocity
  is untouched (`100.0`).
- `tests/upstream-modifications.txt:5415` — registers that test:
  "new-p15-16: regression proves note.velocity_scale refuses a NaN factor
  (readNumber range checks are comparisons, and NaN passes both)".
- Ancestry: `git show c762b01381` ("fix(note-transform): refuse
  non-finite numbers in the argument readers (cluster new-p15-16)") changes
  exactly `readNumber` and `readInteger` in
  `src/core/ControlCommandsNoteTransform.cpp` and adds the test above
  (`evidence-02-fix-diff.log`); `git merge-base --is-ancestor c762b01381
  HEAD` exits `0` (`evidence-03-ancestry.log`).
- `docs/qwen-fixes-2026-10/cluster-new-p16-38.md:30-31` independently
  cites `ControlCommandsNoteTransform.cpp:169-180` (`readNumber`,
  `note.velocity_scale`) as an earlier NaN fix of the same shape.

## Test matrix

- Normal path: finite factors still scale (the same test file's
  `theThreeTransformsMoveNotesAndUndoPutsThemBack` and the whole
  `ControlNoteScaleVerbsTest` ctest family pass, EXIT 0 below).
- Failure path: NaN `factor` is refused typed (`InvalidArgs`) and the
  note is untouched — `nonfiniteVelocityScaleFactorIsRefused` GREEN.
  With the `isfinite` check temporarily reverted the same test FAILS
  with "NaN factor was accepted as a successful velocity scale"
  (RED below), proving the test catches the defect.
- Exhaustion / range path: `std::isfinite` also rejects +/-infinity;
  the retained range check still rejects finite values outside
  `[0, 8]` (`kMaxVelocityFactor`). No allocation or exhaustion path is
  involved; the refusal happens before any scaling, checkpoint or
  `dataChanged()`.
- Reconfiguration path: the test target was rebuilt after each toggle
  of the revert (`build-2-red.log`, `build-3-green-restored.log`,
  `build-4-zene-green.log`, all EXIT 0); no CMake reconfigure was needed
  because no build files changed.
- Audio-thread constraints: not applicable. This job changes no product
  code. The ancestral fix itself is a pure arithmetic predicate in a
  control-command argument reader: it allocates nothing, locks nothing,
  logs nothing and emits no signal, and it runs before the edit, not on
  the audio thread.
- Supported-platform build: verified on this Linux/Qt 6.12 box only.
  `std::isfinite` from `<cmath>` is standard C++20 and is not
  Qt-version-specific; no Qt 5 / MSVC / macOS run was performed in this
  session, and none is claimed.

## Commands and exit codes

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-16.r1/logs`.
Builds run from the worktree root; the single-test binary and ctest run
from `build/tests`.

| # | command | exit | log |
|---|---------|------|-----|
| 1 | `git show --stat c762b01381 > evidence-01-commit-stat.log 2>&1` | 0 | `evidence-01-commit-stat.log` |
| 2 | `git show c762b01381 -- src/core/ControlCommandsNoteTransform.cpp tests/src/core/ControlNoteScaleVerbsTest.cpp > evidence-02-fix-diff.log 2>&1` | 0 | `evidence-02-fix-diff.log` |
| 3 | `git merge-base --is-ancestor c762b01381 HEAD > evidence-03-ancestry.log 2>&1` | 0 | `evidence-03-ancestry.log` |
| 4 | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > build-1-green.log 2>&1` | 0 | `build-1-green.log` |
| 5 | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-1-green.log 2>&1` (from `build/tests`) | 0 | `test-1-green.log` (1/1 passed) |
| 6 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-2-green-single.log 2>&1` (from `build/tests`) | 0 | `test-2-green-single.log` |
| 7 | temporarily remove the `!std::isfinite(number) \|\|` term and its comment from `readNumber` (reproducing the pre-fix code), then `git diff -R -- src/core/ControlCommandsNoteTransform.cpp > fix.patch` | 0 | `fix.patch` |
| 8 | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > build-2-red.log 2>&1` | 0 | `build-2-red.log` |
| 9 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-3-red-single.log 2>&1` (from `build/tests`) | 1 | `test-3-red-single.log`: `FAIL! ... '!scaled.ok' returned FALSE. (NaN factor was accepted as a successful velocity scale)` at `ControlNoteScaleVerbsTest.cpp(465)` |
| 10 | `git apply fix.patch > evidence-04-apply-fix.log 2>&1` (restores HEAD exactly; `git status` clean afterwards) | 0 | `evidence-04-apply-fix.log` |
| 11 | `cmake --build build --target ControlNoteScaleVerbsTest -j4 > build-3-green-restored.log 2>&1` | 0 | `build-3-green-restored.log` |
| 12 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-4-green-single.log 2>&1` (from `build/tests`) | 0 | `test-4-green-single.log` |
| 13 | `ctest -R ControlNoteScaleVerbsTest --output-on-failure > test-5-green-family.log 2>&1` (from `build/tests`) | 0 | `test-5-green-family.log` (1/1 passed) |
| 14 | `cmake --build build --target zene -j4 > build-4-zene-green.log 2>&1` | 0 | `build-4-zene-green.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1-pre-report.log 2>&1` | 0 | `gates-1-pre-report.log` (all PASS) |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-16 > submit-1-pre-report.log 2>&1` | 1 (expected pre-report: no commit, no report yet; 4 FAIL, listed in the log) | `submit-1-pre-report.log` |

RED diagnostic (`test-3-red-single.log`):

```
FAIL!  : ControlNoteScaleVerbsTest::nonfiniteVelocityScaleFactorIsRefused() '!scaled.ok' returned FALSE. (NaN factor was accepted as a successful velocity scale)
   Loc: [../../tests/src/core/ControlNoteScaleVerbsTest.cpp(465)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 540ms
```

## Self-check

- **The regression test FAILS with the product change reverted and
  PASSES with it (exit codes).** The product change is ancestral commit
  `c762b01381`. Reverting its `readNumber` hunk alone (step 7) and
  rebuilding (step 8, EXIT 0) makes
  `nonfiniteVelocityScaleFactorIsRefused` FAIL with EXIT 1
  (`test-3-red-single.log`, "NaN factor was accepted as a successful
  velocity scale"). Restoring it with `git apply fix.patch` (step 10,
  EXIT 0), rebuilding (step 11, EXIT 0) makes the same single test PASS
  (step 12, EXIT 0) and the full `ControlNoteScaleVerbsTest` ctest
  family PASS (step 13, EXIT 0; step 5 likewise pre-revert).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  The injected value is `std::nan("0")` as the `factor` argument
  (`ControlNoteScaleVerbsTest.cpp:464`); the fixture is a single note at
  a fixed velocity (100.0, asserted untouched at `:467`). No timestamps,
  sleeps, threads or ordering assumptions are involved, and the result
  does not depend on the implementation-defined value `std::lround(NaN)`
  would produce because the assertions are on `ok`, `errorKind` and the
  untouched velocity.
- **The fix is at the cause and complete: every caller and sibling was
  checked.** The cause is the comparison-only range check in
  `readNumber` (`ControlCommandsNoteTransform.cpp:174` now checks
  `!std::isfinite(number)` first, exactly as the finding prescribes).
  `readNumber` has exactly one caller, `velocityScale` at `:318`, which
  returns the typed error before scaling. Its sibling `readInteger`
  (`:144-146`, used by `note.transpose`/`semitones` and
  `note.velocity_offset`/`delta`) has the same guard from the same
  commit `c762b01381`. The sibling NaN path in `note.randomize` is
  already guarded and is not touched. No other caller of either reader
  exists in this file (fff grep for `readNumber`).
- **No collateral damage: old projects and saved data still load as
  before, and no legitimate caller is hit.** This job changes no product
  code, no saved-data format and no command id, schema or reversibility
  class (the commit contains only this report). The ancestral fix
  refuses only non-finite factors, which no finite project data or
  legitimate caller can produce as a meaningful scale factor; finite
  values in `[0, 8]` keep their exact previous behaviour, proven by the
  full family run (step 13, EXIT 0).
- **ALREADY-FIXED evidence.** `src/core/ControlCommandsNoteTransform.cpp:174`
  (`!std::isfinite(number)` before the range check), `:170-173` (comment
  naming the NaN mechanism), the sole caller at `:318`, the sibling
  guard at `:144-146`, the regression test at
  `tests/src/core/ControlNoteScaleVerbsTest.cpp:458-468`, and ancestry
  of fix commit `c762b01381` (EXIT 0, step 3).

## Other findings

None. The temporary revert used for the RED proof was fully restored
with `git apply fix.patch` (EXIT 0) before the GREEN rebuild; the
working tree is clean apart from this report.
