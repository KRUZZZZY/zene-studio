ALREADY-FIXED

# Cluster new-p15-16: NaN velocity values bypass range checks

## Verdict

ALREADY-FIXED on this branch. The finding describes a real defect in its
original form (NaN passes `<`/`>` range checks and reaches `std::lround`),
but both named entry points already carry the exact fix the finding
prescribes ("Reject non-finite values before checking the range or
rounding"), landed by ancestral commits that are ancestors of HEAD. No
product or test code is changed by this job; the only committed file is
this report.

## Code evidence (current tree, read this session)

- `src/core/ControlCommandsNoteTools.cpp:216-226` — `flam()` checks
  finiteness FIRST, before the range:
  `if (!std::isfinite(ratio) || ratio < 0.05 || ratio > 1.0)`, returning a
  typed `ControlErrorKind::InvalidArgs` failure at `:223-225`. The comment
  at `:216-218` states the reason: NaN compares false against BOTH bounds,
  so it slipped the range and reached `std::lround` (`:242`).
  `<cmath>` is included at `:36`.
- `src/core/ControlCommandsNoteTransform.cpp:170-180` — `readNumber()`
  carries the same guard:
  `if (!std::isfinite(number) || number < minimum || number > maximum)`,
  returning typed `InvalidArgs` at `:176-179`. The comment at `:170-173`
  names this cluster (new-p15-16) and the `std::lround` domain error.
  `<cmath>` included at `:61`.
- `src/core/ControlCommandsNoteTransform.cpp:318` — the sole caller of
  `readNumber`: `velocityScale` reads `factor` via
  `readNumber(args, "factor", 0.0, kMaxVelocityFactor, &factor, &error)`
  and returns the error before any scaling (`:319-321`). A fff search for
  `readNumber` in this file returns only this definition and this caller.
- `src/core/ControlCommandsNoteTransform.cpp:142-152` — the sibling reader
  `readInteger()` (used by `note.transpose` for `semitones` at `:225` and
  by `note.velocity_offset` for `delta` at `:274`) carries the same
  `std::isfinite` guard and guards its cast to `int` with it, so the
  integer siblings are consistent with `readNumber`.
- Ancestry: `git merge-base --is-ancestor c762b01381 HEAD` exits 0 and
  `git merge-base --is-ancestor 1c5dd5e627 HEAD` exits 0 (this session).
  - `c762b01381` "fix(note-transform): refuse non-finite numbers in the
    argument readers (cluster new-p15-16)" — changes `readNumber` and
    `readInteger` in `ControlCommandsNoteTransform.cpp`, adds
    `nonfiniteVelocityScaleFactorIsRefused` to
    `tests/src/core/ControlNoteScaleVerbsTest.cpp`, and registers it in
    `tests/upstream-modifications.txt` (log `show-c762.log`).
  - `1c5dd5e627` "fix(note-tools): note.flam rejects a non-finite velocity
    ratio (cluster new-p17-15)" — adds `<cmath>` and the `isfinite` guard
    in `flam`, plus the regression test later moved to
    `tests/src/core/NoteToolsValidationTest.cpp` (log `show-1c5d.log`).
- Regression tests present in-tree:
  - `tests/src/core/NoteToolsValidationTest.cpp:173-182`
    `aFlamVelocityRatioThatIsNotFiniteIsRefused()` — drives
    `note.flam` with `velocity = quiet_NaN()`, asserts refusal
    (`InvalidArgs`) and that no grace note was written.
  - `tests/src/core/ControlNoteScaleVerbsTest.cpp:526-536`
    `nonfiniteVelocityScaleFactorIsRefused()` — drives
    `note.velocity_scale` with `factor = std::nan("0")`, asserts refusal
    (`InvalidArgs`) and that the note velocity is untouched (`100.0`).

## Test matrix

- Normal path: finite values keep their exact previous behaviour (range
  checks unchanged). Both test families pass in full (EXIT 0 below),
  including the finite-path cases in the same files (flam floor/audible
  grace notes, the three transforms moving notes and undoing).
- Failure path: NaN `velocity` to `note.flam` and NaN `factor` to
  `note.velocity_scale` are refused typed (`InvalidArgs`) with the clip
  untouched — the `aFlamVelocityRatioThatIsNotFiniteIsRefused` and
  `nonfiniteVelocityScaleFactorIsRefused` slots GREEN.
- Exhaustion / range path: `std::isfinite` also rejects +/-infinity; the
  retained range checks still reject finite out-of-range values
  (flam `0.05..1.0`; velocity_scale `0..8` via `kMaxVelocityFactor`,
  `ControlCommandsNoteTransform.cpp:93`). No allocation or exhaustion
  path is involved; the refusal happens before any journal checkpoint,
  scaling, or `dataChanged()`.
- Reconfiguration path: the test targets were rebuilt after each toggle
  of the revert (`build-1.log`, `build-2-red.log`, `build-3-green.log`,
  all EXIT 0); no CMake reconfigure was needed because no build files
  changed.
- Audio-thread constraints: not applicable. This job changes no product
  code. The ancestral fixes are pure arithmetic predicates in
  control-command argument readers: they allocate nothing, lock nothing,
  log nothing, and run before the edit, not on the audio thread.
- Supported-platform build: verified on this Linux/Qt 6.12 box only.
  `std::isfinite` from `<cmath>` is standard C++20 and is not
  Qt-version-specific; no Qt 5 / MSVC / macOS run was performed in this
  session, and none is claimed.

## RED/GREEN proof (the tests catch the defect)

This session temporarily removed both `std::isfinite` guards (the exact
pre-fix code), rebuilt, and ran the two named test slots: both FAILED.
The guards were then restored byte-for-byte (`git apply -R revert.patch`,
EXIT 0; `diff` against the pre-edit copies EXIT 0, working tree clean for
product files) and both slots PASS again.

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-16.r1/logs`.
Builds run from the worktree root; the single-test binaries and ctest run
from `build/tests`.

| # | command | exit | log |
|---|---|---|---|
| 1 | `git merge-base --is-ancestor c762b01381 HEAD; echo EXIT=$?` | 0 | (console) |
| 2 | `git merge-base --is-ancestor 1c5dd5e627 HEAD; echo EXIT=$?` | 0 | (console) |
| 3 | `git show c762b01381 > show-c762.log 2>&1` | 0 | `show-c762.log` |
| 4 | `git show 1c5dd5e627 > show-1c5d.log 2>&1` | 0 | `show-1c5d.log` |
| 5 | `cmake --build build --target NoteToolsValidationTest ControlNoteScaleVerbsTest -j4 > build-1.log 2>&1` | 0 | `build-1.log` |
| 6 | `ctest -R "NoteToolsValidationTest\|ControlNoteScaleVerbsTest" --output-on-failure > test-1-baseline.log 2>&1` (from `build/tests`) | 0 | `test-1-baseline.log` (2/2 passed) |
| 7 | `./NoteToolsValidationTest aFlamVelocityRatioThatIsNotFiniteIsRefused > test-2-flam-single.log 2>&1` (from `build/tests`) | 0 | `test-2-flam-single.log` |
| 8 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-3-scale-single.log 2>&1` (from `build/tests`) | 0 | `test-3-scale-single.log` |
| 9 | remove `!std::isfinite(...) \|\|` from both guards (pre-fix code); `git diff -- src/core/ControlCommandsNoteTools.cpp src/core/ControlCommandsNoteTransform.cpp > revert.patch` | 0 | `revert.patch` |
| 10 | `cmake --build build --target NoteToolsValidationTest ControlNoteScaleVerbsTest -j4 > build-2-red.log 2>&1` | 0 | `build-2-red.log` |
| 11 | `./NoteToolsValidationTest aFlamVelocityRatioThatIsNotFiniteIsRefused > test-4-red-flam.log 2>&1` (from `build/tests`) | 1 | `test-4-red-flam.log`: `FAIL! ... '!refused.ok' returned FALSE. (NaN velocity was accepted as a successful flam)` at `NoteToolsValidationTest.cpp(179)` |
| 12 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-5-red-scale.log 2>&1` (from `build/tests`) | 1 | `test-5-red-scale.log`: `FAIL! ... '!scaled.ok' returned FALSE. (NaN factor was accepted as a successful velocity scale)` at `ControlNoteScaleVerbsTest.cpp(533)` |
| 13 | `git apply -R revert.patch` (restores HEAD exactly; `git status` clean for product files; `diff` vs pre-edit copies EXIT 0) | 0 | (console) |
| 14 | `cmake --build build --target zene NoteToolsValidationTest ControlNoteScaleVerbsTest -j4 > build-3-green.log 2>&1` | 0 | `build-3-green.log` |
| 15 | `ctest -R "NoteToolsValidationTest\|ControlNoteScaleVerbsTest" --output-on-failure > test-6-green-family.log 2>&1` (from `build/tests`) | 0 | `test-6-green-family.log` (2/2 passed) |
| 16 | `./NoteToolsValidationTest aFlamVelocityRatioThatIsNotFiniteIsRefused > test-7-green-flam.log 2>&1` (from `build/tests`) | 0 | `test-7-green-flam.log` |
| 17 | `./ControlNoteScaleVerbsTest nonfiniteVelocityScaleFactorIsRefused > test-8-green-scale.log 2>&1` (from `build/tests`) | 0 | `test-8-green-scale.log` |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > feature-check-1.log 2>&1` (and again as `feature-check-2.log` after the GREEN rebuild) | 0 | `feature-check-1.log`, `feature-check-2.log` (all PASS, RESULT: PASS) |

Note on step 6: an earlier attempt used `ctest --test-dir build/tests`,
which the bunny-guard refuses (EXIT 97, `test-1-baseline.log` first
version); the accepted form is running `ctest` from `build/tests`.
`test-1-baseline.log` holds the accepted run (EXIT 0).

## Self-check

**1. Does the regression test FAIL with the product change reverted and PASS with it?**

Yes — proved for both named entry points this session. With the two
`std::isfinite` guards removed (steps 9-12): flam test EXIT 1
("NaN velocity was accepted as a successful flam",
`NoteToolsValidationTest.cpp(179)`), scale test EXIT 1
("NaN factor was accepted as a successful velocity scale",
`ControlNoteScaleVerbsTest.cpp(533)`). With the guards restored
(steps 13-17): both slots EXIT 0 and the `ctest -R` family is 2/2
EXIT 0. The verdict is ALREADY-FIXED, so no new test is added; the
in-tree tests above are the regression tests, and the revert above is
exactly the pre-fix code from commits `c762b01381` / `1c5dd5e627`
reversed.

**2. Is the test deterministic — no wall-clock timing, sleeps or races?**

Yes. Both tests build clips/notes directly and inject the non-finite
value (`std::numeric_limits<double>::quiet_NaN()` /
`std::nan("0")`) through the real command invocation
(`ControlRegistry::instance()->invoke` / `run`). No clock, sleep,
thread, timer, or file is involved; the seam is the public command
handler. Nothing here was added by this job.

**3. Is the fix at the cause and complete — every caller and sibling checked?**

The ancestral fix is at the cause: the finiteness predicate sits in the
argument readers / handler before the range check and before any
`std::lround`. Callers/siblings checked this session:
`readNumber` has one caller (`velocityScale`, `:318`); its sibling
`readInteger` (`:130-155`) has two callers (`transpose` `:225`,
`velocityOffset` `:274`) and carries the same guard including the
cast guard at `:144`. `flam`'s ratio check (`:221`) is the only
`std::lround` fed by user input in `ControlCommandsNoteTools.cpp`
(`:242` uses the now-guarded `ratio`); `velocityScale`'s
`std::lround` (`:328`) is fed by the now-guarded `boundedFactor`
derived from `readNumber`'s output. No other caller of either guard
exists in these files. This job changes no product code, so
completeness is inherited from the ancestral commits and verified by
the RED runs above.

**4. No collateral damage — old projects load as before; no legitimate caller rejected?**

This job changes no product code. The ancestral guards reject only
non-finite inputs (NaN, +/-infinity), which no saved project or
legitimate caller can mean as a velocity ratio/factor; finite values
keep their exact previous behaviour (same ranges, same rounding, same
clamping). Nothing on disk is read differently. The refusal happens
before the journal checkpoint, so a refused call takes no undo step
and writes nothing — verified by the tests asserting the note/clip are
untouched.

**5. Realtime, undo and commands?**

No product code is changed. The ancestral guards are pure predicates
in UI-thread command handlers; they allocate, lock, wait and log
nothing, and are not on the audio thread. Refusals take no journal
checkpoint, so undo stays one honest step on the success path and
zero steps on refusal. No command id, schema, snapshot, or
reversibility row was added or changed (`feature_check.py` PASS,
`feature-check-1.log` / `feature-check-2.log`).

**6. If the verdict is ALREADY-FIXED / FALSE-POSITIVE: the code that shows it?**

`src/core/ControlCommandsNoteTools.cpp:221` (flam `isfinite` guard),
`src/core/ControlCommandsNoteTransform.cpp:174` (`readNumber` guard)
and `:144-146` (`readInteger` guard), with ancestral commits
`c762b01381` and `1c5dd5e627` both ancestors of HEAD (merge-base
EXIT 0, steps 1-2), and the in-tree regression tests cited above.

**7. Qt 5.15 / MSVC / macOS portability?**

No new code is added by this job. The ancestral guards use
`std::isfinite` from `<cmath>` (standard C++20, not Qt-version
specific). Verified on this Linux/Qt 6.12 box only; no Qt 5 / MSVC /
macOS run was performed this session and none is claimed.

## Other findings

- The identical defect was already closed as ALREADY-FIXED for the
  `note.velocity_scale` half under cluster new-p17-16 (commit
  `1ec674b5ba` on branch `bugs/qwen-new-p17-16`, not an ancestor of
  this branch). This report closes the original new-p15-16 finding,
  which covers both entry points. No code action follows from this.
