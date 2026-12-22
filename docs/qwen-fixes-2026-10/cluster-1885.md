ALREADY-FIXED

# Cluster 1885 — Negative progression starts produce invalid or collapsed output

The finding says request validation never rejects a negative `start`, so
`generateNotes` clamps the walk to tick 0 (colliding steps) and `trackEventsFor`
emits events `ChordTrack::set` refuses. On this branch (`bugs/qwen-1885`) that
validation already exists, and both output paths go through it. The fix is commit
`b22c4fb39a` *fix(chord): a progression walk may no longer start before tick 0*
(2026-10-05), an ancestor of this branch's HEAD (`git merge-base --is-ancestor
b22c4fb39a HEAD` → `EXIT=0`).

No product or test file was changed by this unit. Only this report is committed.

## Code evidence

The finding pointed at `src/core/ChordProgression.cpp:255` (`validateKey`). That
function now refuses a negative start, and every caller reaches it:

- `src/core/ChordProgression.cpp:280` — `if (request.start < 0)` inside
  `validateKey` (`:255`), refusing with "the walk starts at tick %1; a chord track
  starts at tick 0". `git blame -L 276,284 src/core/ChordProgression.cpp`
  attributes that block (comment included) to commit `b22c4fb39a`.
- `src/core/ChordProgression.cpp:424` — `chordsFor()` runs
  `if (!validateKey(request, error)) { return false; }` before it builds any step.
- `src/core/ChordProgression.cpp:483` (`generateNotes`) and `:523`
  (`trackEventsFor`) both begin `if (!chordsFor(request, &chords, error)) { return
  false; }`. Neither output path can see a negative start, so the `pos < 0 → 0`
  clamp at `:496` is now only the position-jitter guard, and `event.pos` at `:540`
  can no longer be negative.
- `src/core/ChordTrack.cpp:242` — `rangesAreWritable()` refuses `event.pos < 0`
  ("a chord track starts at tick 0"), reached from `ChordTrack::set` (`:297`). The
  contract the finding cites is unchanged; the generator no longer produces input
  that violates it.
- `src/core/ControlChordSupport.cpp:346` — the control layer's
  `readProgressionRequest` already bounds `tick` to `0..MaxSchemaInteger`, so
  `chord.progression_generate` refuses a negative start before the engine is
  called as well. `chord.progression_list` (`src/core/ControlCommandsChord.cpp:123`)
  only builds suggestions with the default `start = 0`.

## Regression test (already present, re-proved here)

`tests/src/core/ChordProgressionTest.cpp:253` —
`ChordProgressionTest::aNegativeStartIsRefused` requests `I-V-vi-IV`, `steps = 4`,
`stepTicks = 100`, `start = -100` and requires `chordsFor` to refuse
(`QVERIFY2(!chordsFor(...), "a walk starting before tick 0 was accepted")`), then
requires the same request at `start = 0` to succeed. `generateNotes` and
`trackEventsFor` are covered through their shared gate (`ChordProgression.cpp:483`,
`:523`).

Because the fix is in this branch's history, its absence was reconstructed in this
session: the guard was disabled in place (`if (false && request.start < 0)`), the
test rebuilt and run, then the file was restored from a byte copy
(sha256 `915b29afd1c8f1663440d176339db2aa41f08134c2438179303bb13fd388e093`, identical
before and after; `git status --porcelain` empty afterwards), rebuilt and run again.

## Verification commands and results

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/1885.r1/logs`.

1. Build the test binary (it was not built in this tree) — GREEN baseline:

   ```
   cmake --build build --target ChordProgressionTest -j4 > LOGS/build-1.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `build-1.log`: `[100%] Built target ChordProgressionTest`.

2. Current sources — test PASSES:

   ```
   cd build/tests && ctest -R ChordProgressionTest --output-on-failure > LOGS/test-1.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `test-1.log`: `1/1 Test #84: ChordProgressionTest ... Passed 0.04 sec`,
   `100% tests passed out of 1`.

3. Negative control (guard disabled) — test FAILS:

   ```
   cmake --build build --target ChordProgressionTest -j4 > LOGS/build-2-red.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R ChordProgressionTest --output-on-failure > LOGS/test-2-red.log 2>&1; echo EXIT=$?
   EXIT=8
   ```

   `test-2-red.log`:
   `FAIL!  : ChordProgressionTest::aNegativeStartIsRefused() '!chordsFor(request, &chords, &error)' returned FALSE. (a walk starting before tick 0 was accepted)`
   at `../../tests/src/core/ChordProgressionTest.cpp(262)`,
   `Totals: 13 passed, 1 failed`, `0% tests passed, 1 tests failed out of 1`.

4. Guard restored byte-exactly, rebuilt — test PASSES again:

   ```
   cp LOGS/ChordProgression.cpp.guard-backup src/core/ChordProgression.cpp
   sha256sum src/core/ChordProgression.cpp
   915b29afd1c8f1663440d176339db2aa41f08134c2438179303bb13fd388e093
   cmake --build build --target ChordProgressionTest -j4 > LOGS/build-3-green.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R ChordProgressionTest --output-on-failure > LOGS/test-3-green.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `test-3-green.log`: `1/1 Test #84: ChordProgressionTest ... Passed 0.10 sec`.

5. The chord family still passes (six binaries, all rebuilt in this session):

   ```
   cmake --build build --target ChordTrackTest ChordDetectTest ControlChordCommandsTest ControlChordWriteTest ChordProgressionPanelTest -j4 > LOGS/build-4-family.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R "ChordTrackTest|ChordDetectTest|ChordProgressionTest|ControlChordCommandsTest|ControlChordWriteTest|ChordProgressionPanelTest" --output-on-failure > LOGS/test-4-family.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `test-4-family.log`: `100% tests passed out of 6`.

6. Gates:

   ```
   python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `gates-1.log`: all eight rows PASS, `RESULT: PASS`.

## Self-check

- **Does the regression test FAIL with the product change reverted and PASS with
  it?** Yes, proved in this session. With the guard disabled (`build-2-red.log`,
  `test-2-red.log`) ctest exits `8` and the failing assertion is
  `aNegativeStartIsRefused` itself; restored (`build-3-green.log`,
  `test-3-green.log`) ctest exits `0`. The product file is byte-identical to
  before the experiment (sha256 above) and the report commit contains no product
  change.
- **Is the test deterministic?** Yes, no timing, sleeps or threads: it calls the
  pure function `chordsFor` with a literal `Request` (`start = -100`,
  `stepTicks = 100`, `steps = 4`) and asserts the bool and the error string. The
  generator is seed-deterministic by design and no seed or clock is involved.
- **Is the fix at the cause and complete?** The cause is request validation in
  `validateKey`; `chordsFor` is the only builder and both output paths
  (`generateNotes` `:483`, `trackEventsFor` `:523`) gate on it. The other write
  path into the same data, `ChordTrack::set` → `rangesAreWritable`
  (`ChordTrack.cpp:242`), keeps its own `pos < 0` refusal. The control layer
  bounds the same field at `ControlChordSupport.cpp:346` (`tick` ≥ 0). Every
  caller of `generateNotes`/`trackEventsFor` was checked: only
  `ControlCommandsChordWrite.cpp:193` (after `chordsFor` at `:188`) and tests.
- **No collateral damage:** this unit changes no code, so no old project can
  behave differently; the existing bound (`start ≥ 0`) is the one the chord track
  already enforced, and every legitimate caller already passes `tick ≥ 0` through
  the control layer. The six chord binaries pass (step 5).
- **ALREADY-FIXED evidence:** `src/core/ChordProgression.cpp:280` (refusal),
  `:424` (gate call), `:483`/`:523` (both output paths), with blame naming
  `b22c4fb39a`, an ancestor of HEAD; `src/core/ChordTrack.cpp:242` is the
  contract the refusal protects.
- **Realtime / undo / commands:** no code changed; nothing added to the audio
  thread, no new control command, no undo behaviour touched.
- **Registration and gates:** no new file under `src/`; the report is docs only,
  so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are
  unchanged. `feature_check.py` passes all rows (step 6).

## Other findings

- `tests/src/core/ControlChordWriteTest.cpp` has no case driving
  `chord.progression_generate` with a negative `tick` through the registry; the
  engine and the control bound are each covered by other tests, but the wire
  refusal is only implied. Not fixed here: out of this unit's scope.
