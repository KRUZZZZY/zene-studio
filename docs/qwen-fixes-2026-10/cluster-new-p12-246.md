FIXED

# cluster new-p12-246: `processCommands()` can report the wrong number applied

## Verdict: REAL (now FIXED)

## Evidence

- `src/core/ScriptEngine.cpp:452-463` (before the fix): `processCommands()`
  computed `applied = before - after` from two `m_commands.pending()` reads
  around the drain.
- `src/core/ScriptEngine.cpp:466-471` (before the fix): `applyCommands()`
  called `m_commands.drain(...)` and discarded its return value.
- `src/core/ScriptCommandQueue.cpp:83-98`: `drain()` already returns the exact
  number of commands it handed to the apply callback.
- The producer (script worker) enqueues while the apply side drains
  (`ScriptEngine::enqueue`, `src/core/ScriptEngine.cpp:721-724`, called from
  the worker thread), so commands added mid-drain are applied by `drain()` but
  invisible to the depth delta: the return value and the `commandsApplied`
  signal undercount.

## Fix

- `include/ScriptEngine.h:576-580`: `applyCommands()` now returns
  `std::size_t` - the count `drain()` reported.
- `src/core/ScriptEngine.cpp:452-463` (after the fix): `processCommands()`
  returns and signals `applyCommands()`'s count directly; no `pending()`
  snapshots.
- Other `applyCommands()` callers are unchanged and ignore the result:
  the run pump at `src/core/ScriptEngine.cpp:425`, `flushCommandsForRead()`
  at `src/core/ScriptEngine.cpp:752`, and `requestApply()` at
  `src/core/ScriptEngineAsync.cpp:164`.
- `processCommands()` has no production caller that reads the value
  (`runOnWorker` discards it); the count's consumers are the
  `commandsApplied` signal (`include/ScriptEngine.h:536`) and tests. No
  control command added; no audio-thread, undo or save behaviour changed;
  `audioThreadTick()` (`src/core/ScriptEngine.cpp:634-638`) still only reads
  `pending()`.

## Regression test

`tests/src/core/ScriptEngineTest.cpp` (existing suite; `QTEST_GUILESS_MAIN`):

- `testProcessCommandsCountsCommandsAppliedWhileDraining` - deterministic, no
  threads, sleeps or races. The first queued command renames a track;
  `Track::setName()` (`src/core/Track.cpp:1898-1911`) emits `nameChanged()`
  while that command is being applied, and a one-shot slot connected to it
  enqueues one more command - the producer-during-drain interleaving replayed
  synchronously. `drain()` applies both, so the correct report is 2. The old
  depth delta reported `before(1) - after(0) = 1`.
- `testProcessCommandsOnAnEmptyQueueReportsZero` - the quiet paths: empty
  queue returns 0 and emits no signal; a plain drain of 2 reports 2 exactly
  once.

Exhaustion/reconfiguration matrix: empty queue (covered), full queue
(covered by the pre-existing `ScriptDawQueueFullTest` and
`testCommandQueueOverflowDropsWithoutBlocking`), producer-during-drain
(covered by the new test), auto-apply off (the tests run with it off).

## Commands run (logs in the run's log folder)

- RED (test before fix): `cmake --build build -j4 --target ScriptEngineTest`
  -> `build-1.log`, EXIT=0; `ctest -R 'ScriptEngineTest' --output-on-failure`
  (from `build/tests`) -> `test-1.log`, EXIT=8. The new test failed:
  `FAIL! : ScriptEngineTest::testProcessCommandsCountsCommandsAppliedWhileDraining()
  Actual (engine->processCommands()): 1, Expected (2)`, at
  `tests/src/core/ScriptEngineTest.cpp:808`.
- GREEN: `cmake --build build -j4 --target zene ScriptEngineTest` ->
  `build-2.log`, EXIT=0; `ctest -R 'ScriptEngineTest' --output-on-failure` ->
  `test-2.log`, EXIT=8 with both new tests PASS. The remaining failure is the
  pre-existing, unrelated `testInstrumentParameterReadWrite` (plugin
  "tripleoscillator" not found in this test-host environment; fails
  identically in the reversed run below).
- Siblings: `cmake --build build -j4 --target ScriptBindingsTest
  ScriptCommandBridgeTest ScriptDawPairReservationTest ScriptDawQueueFullTest
  ScriptStabilisationTest` -> `build-3.log`, EXIT=0; `ctest -R
  'ScriptBindingsTest|ScriptCommandBridgeTest|ScriptDawPairReservationTest|ScriptDawQueueFullTest|ScriptStabilisationTest'
  --output-on-failure` -> `test-4.log`, EXIT=0 (5/5 passed).
- Procedure 4b (reversal proof): `git diff -- src/core/ScriptEngine.cpp
  include/ScriptEngine.h > .../logs/fix.patch` EXIT=0; `git apply -R
  .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-4-reversed.log`);
  `ctest -R 'ScriptEngineTest' --output-on-failure` -> `test-5-reversed.log`,
  EXIT=8 (new test FAILs: returned 1, expected 2). Then `git apply
  .../logs/fix.patch` EXIT=0; rebuild `zene ScriptEngineTest` EXIT=0
  (`build-5.log`); `ctest -R 'ScriptEngineTest' --output-on-failure` ->
  `test-6.log`, EXIT=8 with both new tests PASS (sole failure: the
  pre-existing plugin-load test).
- Gates: `python3
  /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-246`
  -> `feature-check-1.log`, EXIT=0, RESULT: PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS).
- Registration: three lines appended to `tests/upstream-modifications.txt`
  (one per changed inherited file; already-registered files, no new file).

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite` fails in this
  environment because the test host cannot load the `tripleoscillator`
  plugin module (the file's own header documents this test-host limitation).
  It fails identically with and without this fix. Not this job's scope.
- Local TSan does not run on this box; the race is reasoned about in the
  design (the count now comes from the single consumer's drain loop, so no
  cross-thread snapshot is involved) and the regression test replays the
  interleaving deterministically on one thread.
