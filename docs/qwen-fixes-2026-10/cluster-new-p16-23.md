FALSE-POSITIVE

# Cluster new-p16-23: "Large filter bounds can overflow during conversion"

## Verdict

FALSE-POSITIVE. The reported expression is:

```cpp
*out = static_cast<T>(std::clamp(v, static_cast<double>(std::numeric_limits<T>::lowest()),
                                 static_cast<double>(std::numeric_limits<T>::max())));
```

(`src/core/ControlCommandsNoteShape.cpp:279`, `readBound<T> :272-281`; historical line 240.)

The finding claims `numeric_limits<T>::max()` "can round up when converted to `double`. For a
signed 32-bit `T`, the converted maximum is 2147483648", so clamping to it and casting back is
out of range. That is true for `float` (24-bit significand), not for `double` (53-bit
significand). Every int32/uint8 value is exactly representable in double, including INT_MAX
(2147483647) and INT_MIN (-2147483648). The clamp bound is therefore INT_MAX itself, and
casting it back to `int`/`tick_t`/`volume_t` is in range. No out-of-range float-to-int
conversion occurs for any `T` actually instantiated. The bounds are intentionally clamped
("held to what its type carries", `src/core/ControlCommandsNoteShape.cpp:268`), unlike
`readAmount` which rejects; rejecting out-of-range bounds (the finding's suggested fix) would
change accepted semantics, e.g. `{key_max: 2147483648}` currently clamps to INT_MAX and matches.

No product code was changed. One characterization slot was added to
`tests/src/core/NoteShapeValidationTest.cpp` (`aHugeFilterBoundClampsToTheTypeMaximumAndStillMatches`)
pinning the clamp-not-reject contract at the INT_MAX boundary for every bound type.

## Evidence (file:line, verified this session)

- Reported expression, moved from historical :240 to current :279, identical text:
  - `src/core/ControlCommandsNoteShape.cpp:279` — `*out = static_cast<T>(std::clamp(v, static_cast<double>(std::numeric_limits<T>::lowest()), static_cast<double>(std::numeric_limits<T>::max())));`
- `readBound` is instantiated only via `readRanges` for key (int), velocity (volume_t),
  position and length (tick_t):
  - `src/core/ControlCommandsNoteShape.cpp:272-281` — `readBound<T>` template definition.
  - `src/core/ControlCommandsNoteShape.cpp:292-293` — `range("key", &f->useKeyRange, &f->minKey, &f->maxKey) && range("velocity", ...) && range("position", ...) && range("length", ...)`.
- The widest bound types used:
  - `include/NoteTransform.h:69` — `int minKey = 0;`
  - `include/NoteTransform.h:73` — `volume_t minVelocity = MinVolume;`
  - `include/NoteTransform.h:77` — `tick_t minPos = 0;`
  - `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`
  - `include/LmmsTypes.h:36` — `using volume_t = std::uint8_t;`
  - So every `T` in `readBound` is at most 32-bit signed or 8-bit unsigned.
- Exact representability (run this session, Python):
  - `float(2**31 - 1) == 2**31 - 1` → True. `double(INT_MAX)` is 2147483647.0, not 2147483648.0.
  - `float(2**31 - 1)` as a C `float` rounds to 2147483648.0 — the finding's premise holds for `float`, not `double`.
  - `double(2**63 - 1) != 2**63 - 1` — the overflow the finding describes only appears at 64-bit width, above the 53-bit significand. No instantiation reaches it.
- C++ clamp-back demonstration (compiled and run this session, plain and under
  `-fsanitize=undefined`, both EXIT 0):
  - `clampBack<int>(2147483648.0)` → 2147483647 (INT_MAX, in range)
  - `clampBack<int>(1e300)` → 2147483647; `clampBack<int>(-1e300)` → -2147483648
  - `clampBack<int32_t>(2147483648.0)` → 2147483647
  - `clampBack<uint8_t>(1e300)` → 255; `clampBack<uint8_t>(255.0)` → 255
  - UBSan `float-cast-overflow` does not fire: the clamped value is exactly INT_MAX, in range.
- Sibling `readAmount` uses the same exact-representation comparison and correctly rejects:
  - `src/core/ControlCommandsNoteShape.cpp:527-543` — `readAmount`; `:532-533` compares against `double(numeric_limits<int>::max())`; a 2147483648.0 amount is rejected because `double(INT_MAX)` is 2147483647.0.
- Existing test already pins the huge-pair boundary:
  - `tests/src/core/NoteShapeValidationTest.cpp:319-321` — `key_min 2147483648.0 / key_max 2147483647.0` with `invert:true` expects `InvalidArgs` with notes intact ("A reversed pair must be checked before readBound clamps both values to INT_MAX").
  - `tests/src/core/NoteShapeValidationTest.cpp:357` — amount 2147483648.0 refused (`InvalidArgs`).

### Siblings kept consistent (no change needed)

- `src/core/ControlCommandsNoteShape.cpp:290` — `readRanges` checks the raw double pair `lo.toDouble() > hi.toDouble()` before `readBound` clamps, so a reversed huge pair is refused on raw values.
- `src/core/ControlCommandsNoteShape.cpp:366-375` — `filterFrom` (via `anyRangeEmpty` at `:360-364`) rejects a clamped INT_MAX minimum against the default maximum, so a single huge `key_min` cannot silently widen the filter.
- `src/core/ControlCommandsNoteShape.cpp:478` (selectWhere) and `:552` (transformWhere) both consume the same `filterFrom()`/`readBound` path, so both inherit the same (safe) behaviour. The new test slot exercises both.
- `tests/src/core/NoteShapeValidationTest.cpp:319` (huge reversed pair) and `:357` (amount 2147483648.0 refused) already pin the boundary; the new slot adds the clamp-and-match side (huge `key_max`, `velocity_max`, `position_max`, `length_max`).

## Regression / characterization test

`tests/src/core/NoteShapeValidationTest.cpp` — new slot
`aHugeFilterBoundClampsToTheTypeMaximumAndStillMatches()`. No new file, so no
`tests/CMakeLists.txt` or `tests/fork-sources.txt` change. It covers, with a fresh clip of
three notes (keys 60/61/67, positions 0/48/96, velocities 100/40/160) per sub-case:

- (a) `key_max: 2147483648.0` clamps to INT_MAX and matches all notes (`remove` takes them all).
- (b) `key_max: 1e300` still clamps to INT_MAX, not an UB cast.
- (c) `key_min: 2147483648.0` alone clamps to INT_MAX, above the default maxKey (127); range empty → `InvalidArgs`, notes intact.
- (d) `key_max: -2147483649.0` clamps to INT_MIN, below the default minKey (0); empty → `InvalidArgs`, intact.
- (e) `velocity_max: 1e300` (volume_t uint8_t) clamps to 255 and matches all notes.
- (f) `velocity_min: 256.0` clamps to 255, above the default maxVelocity (MaxVolume = 200, `include/volume.h:36`); empty → `InvalidArgs`, intact.
- (g) `position_max: 2147483648.0` + `length_max: 1e300` (tick_t int32_t) clamp and match all notes.
- (h) `position_min: 2147483648.0` alone clamps to INT_MAX, the default maxPos, so the range is [INT_MAX, INT_MAX] — not empty, matches nothing, no error, notes intact.
- (i) `note.select_where` with `key_max: 2147483648.0` selects all three notes (same `filterFrom` path).

Deterministic: fixed notes, fixed bound values, no timing, sleeps, threads or races. It is a
control-command test on the message thread, same harness as the existing slots in this file.

There is no RED/GREEN pair because there is no product change to revert: the verdict is
FALSE-POSITIVE, the conversion is exact, and the slot passes on the code as it stands. The
slot is characterization — it fails if a future change rejects out-of-range bounds or
introduces an out-of-range cast (e.g. instantiating `readBound` with a >53-bit type), which
is exactly the regression shape the finding describes. An earlier draft of this slot failed
(EXIT 1) on a test-authoring error — note IDs are globally sequential across `freshClip()`
calls, so cross-clip ID comparisons were wrong, and sub-case (d)'s expectation was wrong
(clamped INT_MIN is below the default minKey, so refused, mirroring the existing
`key_max: -5` case). Both were fixed in the test only; no product code was touched. The
corrected slot passes (see Commands).

## Commands run (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-23.r1/logs`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Exact-representability check | `python3 -c "...float(2**31-1)==...struct 'f' round-trip...double(2**63-1)..."` | 0 | (inline output: double(INT_MAX)==True, float(INT_MAX)==2147483648.0, double(2**63-1)!=2**63-1) |
| C++ clamp-back, plain | `g++ -std=c++20 -o tmp_test tmp_test.cc && ./tmp_test` | 0 | (inline: clampBack<int>(2147483648.0)=2147483647, 1e300→2147483647, -1e300→-2147483648, uint8 1e300→255) |
| C++ clamp-back, UBSan | `g++ -std=c++20 -fsanitize=undefined -o tmp_test_ubsan tmp_test.cc && ./tmp_test_ubsan` | 0 | (inline: identical output, no sanitizer report) |
| Build test (before test edit, baseline) | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | build-1.log |
| Build zene (baseline) | `cmake --build build --target zene -j4` | 0 | build-2.log |
| Baseline test run (existing slots) | `ctest -R '^NoteShapeValidationTest$' --output-on-failure` (in `build/tests`) | 0 | test-1.log (11.10 sec, Passed) |
| Direct binary, baseline | `./NoteShapeValidationTest` (in `build/tests`) | 0 | qtest-1.log (Totals: 13 passed, 0 failed) |
| Build test (first draft of new slot) | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | build-3.log |
| Direct binary, first draft (test-authoring error) | `./NoteShapeValidationTest` | 1 | qtest-2.log (FAIL at :392, note-ID mismatch across freshClip calls) |
| Build test (corrected slot) | `cmake --build build --target NoteShapeValidationTest -j4` | 0 | build-4.log |
| Direct binary, corrected | `./build/tests/NoteShapeValidationTest` | 0 | qtest-3.log (Totals: 14 passed, 0 failed, includes new slot PASS) |
| ctest, corrected | `ctest -R '^NoteShapeValidationTest$' --output-on-failure` (in `build/tests`) | 0 | test-4.log (Passed 1.78 sec) |
| Gates, no changes | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log (RESULT: PASS, 0 changed files) |
| Gates, test-only change | same command | 0 | gates-2.log (RESULT: PASS, 1 changed file) |
| Pre-submit check, before report/commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-23` | 1 | submit-1.log (FAIL: nothing committed, report missing, test not yet committed — all resolved by this report + commit; gates PASS) |

Notes on commands:

- One `ctest --test-dir build/tests ...` invocation was refused by the lane guard ("run ctest
  from `<lane>/build/tests`", EXIT 97, test-3.log). It proved nothing either way; the
  corrected run used `cd build/tests` via the shell `workdir` (test-4.log, EXIT 0).
- One compound command's second half failed with `cd: build/tests: No such file or directory`
  because the first `cd` had already moved into `build/tests` (EXIT=1 on the ctest half). It
  proved nothing; the direct-binary half (qtest-2.log) and the later corrected runs stand.
- A scratch C++ file and binaries were written under the run's tmp area
  (`.../new-p16-23.r1/tmp_test*`) for the clamp-back demonstration and removed afterwards.
  No scratch tree was placed in `/tmp`.

## Self-check

Answers to the `submit_check.py` ASK items (submit-1.log, EXIT=1, before this report and the
commit existed):

1. **The regression test FAILS with the product change reverted and PASSES with it:**
   Not applicable — the verdict is FALSE-POSITIVE and no product code was changed, so there
   is nothing to revert. The new slot `aHugeFilterBoundClampsToTheTypeMaximumAndStillMatches`
   passes on the code as it stands (qtest-3.log EXIT 0, test-4.log EXIT 0), and the baseline
   suite passed before the slot was added (qtest-1.log EXIT 0, test-1.log EXIT 0). The slot
   is characterization: it pins the clamp-to-INT_MAX contract so that a future reject change
   or a >53-bit instantiation (the only shapes in which this finding becomes real) fails it.
   The first draft failing (qtest-2.log EXIT 1) was a test-authoring error in the ID
   comparisons, fixed in the test only.
2. **The test is deterministic:** Yes. Fixed clip (keys 60/61/67, positions 0/48/96,
   velocities 100/40/160 from `freshClip()`), fixed bound values (2147483648.0, 1e300, 256.0,
   -2147483649.0). No wall-clock time, sleeps, threads or races. No seam needed: the
   conversion is a pure function of the bound value. Same control-command harness as the
   existing slots in this file (`ControlRegistry::setReady(true)` at `:122`).
3. **The fix is at the cause and complete; every caller and sibling checked:** There is no
   fix, because there is no defect. Every sibling was checked instead and none needs a
   change: `readRanges` raw-pair check (`src/core/ControlCommandsNoteShape.cpp:290`) runs
   before the clamp; `filterFrom`/`anyRangeEmpty` (`:360-375`) refuse a clamped-empty range;
   `selectWhere` (`:478`) and `transformWhere` (`:552`) share the path and both are exercised
   by the new slot (sub-cases a-h via transform, i via select); `readAmount` (`:527-543`)
   intentionally rejects rather than clamps and is already correct for the same
   exact-representation reason. No other `readBound` instantiation exists.
4. **No collateral damage:** No product code changed. No limit or check was added or
   tightened, so no legitimate caller is newly refused and saved projects load exactly as
   before. The only change is one added test slot; the rest of the suite passes unchanged
   (qtest-3.log: 14 passed, 0 failed).
5. **FALSE-POSITIVE evidence:** See "Verdict" and "Evidence" above. The load-bearing lines:
   - `src/core/ControlCommandsNoteShape.cpp:279` — the reported clamp/cast expression.
   - `src/core/ControlCommandsNoteShape.cpp:292-293` — the only call sites; `T` is `int`,
     `volume_t`, or `tick_t`.
   - `include/LmmsTypes.h:35-36` — `tick_t` is int32_t, `volume_t` is uint8_t (≤32 bits, all
     exact in double). `include/NoteTransform.h:69,73,77` — the bound field types.
   - Executed: `double(INT_MAX) == 2147483647.0` exactly (Python); the C++ clamp-back returns
     INT_MAX in range for 2147483648.0 and 1e300, plain and under UBSan (both EXIT 0). The
     rounding the finding describes happens for `float` and for 64-bit `T`, neither of which
     occurs here.

Other checks:

- **Audio thread:** nothing added runs on the audio thread. `readBound` runs during argument
  parsing on the message thread, before any journal checkpoint in `transformWhere`/
  `selectWhere`. The test addition is test-only.
- **Undo:** a refused filter returns before `checkpointNoteEdit`, so no undo step; a clamped
  valid filter is unchanged. No undo code touched.
- **Commands/schema:** no command added, no description or schema change, so the
  ControlCommandsSnapshot canary does not move.
- **Registration:** no new product file; the test file already exists and is registered
  (`tests/CMakeLists.txt:1096`). `tests/upstream-modifications.txt` has no entry for
  `NoteShapeValidationTest.cpp` (checked: no line mentions it), and this job changes only
  that test file, so no registration entry is added — the same treatment as the earlier
  false-positive characterization-only change to `tests/src/core/AudioBufferTest.cpp`
  (registered there because that file was already listed; this file is not). Gates confirm:
  `feature_check.py` RESULT: PASS with the test-only change (gates-2.log, EXIT 0).
- **Races:** none introduced; local TSan does not run on this box. The conversion argument is
  by value ranges, not timing.

## Other findings

- The clamp in `readBound` (`src/core/ControlCommandsNoteShape.cpp:279`) is safe for every
  currently instantiated `T` (≤32 bits) but would become the finding's bug if a future caller
  instantiates it with a >53-bit integer type, where `double(max)` rounds up. A future
  hardening (clamp in int64 first, keeping clamp-not-reject semantics) was deliberately not
  applied here: it would be dead code for every current instantiation and risks changing the
  file-length/complexity gates for no behavioural gain. Noted for the owner; not fixed in
  this unit.
- `readAmount` (`src/core/ControlCommandsNoteShape.cpp:527-543`) rejects out-of-range amounts
  while `readBound` clamps them. The asymmetry is intentional and documented at `:522-526`
  and `:268`; left as is.
