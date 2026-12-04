FIXED

# cluster new-p8-226: positive tuning frequencies that narrow to float 0

## Verdict and evidence
REAL. `noteToFreq()` reads the table as a float and 0 means "unmapped". Before the fix:
- `SessionTuning::setNoteFrequency` (`src/core/SessionTuning.cpp`, check just after the key-range check) accepted `1e-100` (finite, > 0, <= float max). It narrows to 0.f, so the note went silent.
- `SessionTuning::setState` (`entryIsFrequency`) accepted a positive snapshot entry such as `1e-100` the same way.
- The table-building path (`buildTable`) was already covered: `tableFrequenciesAreRenderable` (`SessionTuning.cpp:157`) rejects mapped entries whose float is 0 (cluster new-p14-279). No change needed there.

## Fix
`src/core/SessionTuning.cpp`: new helper `underflowsToUnmapped(double)` (positive and `static_cast<float>` == 0), used by `entryIsFrequency` (snapshot) and `isManualFrequency` (called from `setNoteFrequency`; split out to keep CCN <= 10). A literal 0 in a snapshot stays legal (the unmapped marker). Nothing on the audio thread changed (`noteToFreq()` untouched).

## Regression tests (tests/src/core/SessionTuningPublicationTest.cpp)
- `manualNoteRefusesFrequencyThatNarrowsToZero`
- `snapshotRefusesPositiveEntryThatNarrowsToZero`
No new file, so no registration change. Both tests go through existing API only (`setNoteFrequency`, `setState`, `noteToFreq`).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-226.r1/logs)
- RED, before the fix: `cmake --build build --target SessionTuningPublicationTest` EXIT=0 (build-1.log); `cd build/tests && ctest -R SessionTuningPublicationTest --output-on-failure` EXIT=8 (test-1.log): both new tests FAIL, the other 4 pass.
- GREEN: `ctest -R "SessionTuning|MicrotunerScaleFile"` EXIT=0, 4/4 passed (build-2.log, build-3.log, test-3.log; test-2.log is a run where SessionTuningMenuTest had not been built yet, EXIT=8, not a test failure).
- 4b: `git diff -- src/core/SessionTuning.cpp > logs/fix.patch && git apply -R logs/fix.patch` (EXIT 0), rebuild EXIT=0, `ctest -R SessionTuningPublicationTest` RED_EXIT=8 (test-4-red.log). `git apply logs/fix.patch` EXIT 0, rebuild EXIT=0, ctest GREEN_EXIT=0 (test-5-green.log).
- Gate: `feature_check.py <worktree>` EXIT=0, RESULT: PASS (gate-2.log, after the CCN split; gate-1.log was before it). The final-code 4b rerun is test-7-red.log / test-8-green.log.
- Determinism: the tests use fixed injected values (1e-100, 1e-30, 0.0) and no threads, timing or seams.

## Self-check
- Collateral: a saved snapshot with a positive entry that narrows to 0 was already silent for that note; it is now refused wholesale on load, like other invalid entries. Real tunings (>= ~1e-38 Hz) load as before.
- No control command added; no audio-thread code touched.
- Not verified: TSan (not available locally); no concurrency change was made.

## Other findings
None.

Delegation: none. Haiku was unavailable this session and DeepSeek was not used. The builds and tests were quick, so I ran them myself.
