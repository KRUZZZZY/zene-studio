FIXED

# new-p23-112: FrequencyShifter updateSampleRate leaves m_toneState stale

## Verdict: REAL (partly)
`FrequencyShifterEffect::updateSampleRate()` (plugins/FrequencyShifter/FrequencyShifterEffect.cpp:263) rebuilt both Hilbert filters, cleared and resized the delay ring, and zeroed `m_dampState` (line 278). It left `m_toneState` (the output 1-pole lowpass, written at lines 242-243) untouched, so that one filter kept its old-rate state while all the others were reset.

Scope: only `m_toneState` was missing. The finding also asks to reset phase/shift state. I did not, because those values do not depend on the sample rate: `m_phase`, `m_lfoPhase` and `m_truePhase` are radians, `m_trueShift` is in Hz, and `m_trueDelay` is already recomputed at line 281. Resetting them would add a phase jump and change behaviour outside the bug.

Fix: one line, `m_toneState = {};` at FrequencyShifterEffect.cpp:279. It runs in the `sampleRateChanged` slot, not in `processImpl`, and does not allocate. No control command added, no saved data affected.

## Regression test
`PluginPortsMigrationTest::frequencyShifterSampleRateChangeClearsToneState` (tests/src/plugins/PluginPortsMigrationTest.cpp). It loads the real frequencyshifter plugin, processes one fixed 256-frame buffer, asserts the tone state is non-zero (precondition), changes the rate via `setSampleRateForTesting`, then asserts damp and tone state are zero. I added `toneState` and `dampState` getters to the existing `FrequencyShifterEffectTestAccess`.

Round 2 change: round 1 copied a `QSKIP(PluginModuleHostSkipMessage)` guard from the neighbouring test into the new test, and the submit check rejected it as a weakening. I removed it. The test now fails (QVERIFY2 on `library->load()`) instead of skipping if the plugin module cannot be loaded. It loads and runs in this environment (see below).

## Commands and results (round 2, logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-112.r2/logs)
The fix was already committed in round 1 (commit b7a4b05), so `fix.patch` was made with `git diff 23cd3568d9 -- plugins/FrequencyShifter/FrequencyShifterEffect.cpp` (the one-line change above).
- GREEN: `cmake --build build --target PluginPortsMigrationTest -j4 > build-green.log` EXIT=0; `cd build/tests && ctest -R PluginPortsMigrationTest --output-on-failure > test-green.log` EXIT=8. New slot PASS. Totals: 99 passed, 4 failed, 2 skipped.
- 4b revert: `git apply -R fix.patch` EXIT=0; `build-revert.log` EXIT=0; `test-revert.log` ctest EXIT=8. New slot FAIL: `'toneAfter[0] == 0.f && toneAfter[1] == 0.f' returned FALSE`. Totals: 98 passed, 5 failed, 2 skipped.
- 4b reapply: `git apply fix.patch` EXIT=0; `build-reapply.log` EXIT=0; `test-reapply.log` ctest EXIT=8. New slot PASS. Totals: 99 passed, 4 failed, 2 skipped.
- ctest EXIT=8 in every run comes from four slots that fail identically with and without the fix: `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`, `nonRealtimeLadspaEffectsAreInvalid`, `slice8PluginsAreLiveAndExact`. They also failed in round 1 before any product change. The logs show many missing `stk-rawwaves/*.raw` files, which probably explains the Mallets and slice8 failures (unverified). Two slots skip in every run, including the RED run before any product change; I only looked at `sf2FailedLoadPreservesCurrentFontAndSource` ("Sf2Player is not built in this configuration"), and neither skip is mine. The ~780 MB of repeated `FileRead::open` error lines were removed from the saved test logs (count noted at the end of each log); nothing else was cut.
- Gates: `python3 .../feature_check.py <worktree> > gates.log` EXIT=0, all PASS, RESULT: PASS.

## Self-check
- Reverted vs fixed: with the product change reverted the new slot FAILED (test-revert.log, ctest EXIT=8, message above); with it applied it PASSED (test-green.log, test-reapply.log). The ctest EXIT=8 comes only from the four unrelated pre-existing slots. In proof.json, `red_exit`=8 is the whole-suite ctest exit of the reverted run and `green_exit`=0 means the new slot passed (the whole-suite exit is still 8 for the four unrelated slots).
- Deterministic: yes. The seam is `AudioDevice::setSampleRateForTesting` plus a direct `engine->sampleRateChanged()` call. The input is one fixed 256-frame constant buffer, and state is read through the `FrequencyShifterEffectTestAccess` friend. No sleeps, timers, threads or wall-clock use.
- Complete at the cause: `updateSampleRate` has two callers, the constructor (FrequencyShifterEffect.cpp:62, state already zero) and the `AudioEngine::sampleRateChanged` connection (line 60). Every rate-dependent state is now reset or recomputed: Hilbert filters (270-271), ring buffer and write index (275-277), damp state (278), tone state (279, the fix), `m_trueDelay` (281). Phase, LFO phase and shift state are rate-independent and left alone on purpose.
- No collateral damage: one in-memory filter state is zeroed during a sample-rate change. It is not saved in projects, adds no limit or check, and adds no control command. It is outside `processImpl`, so nothing new runs on the audio thread.
- No weakening: the new test contains no QSKIP/QEXPECT_FAIL; the round-1 skip guard was removed. Existing tests were not edited, apart from the two getters added to the test-access helper class.
- Not applicable: the verdict is FIXED.

## Other findings
- The four pre-existing failing slots above, likely environmental (missing stk-rawwaves assets / LADSPA SWH Decimator fixture). Not touched.

Delegation: none this round. Haiku was unavailable (usage limit) and the work was a one-line edit plus build and test runs, so I ran them myself. In round 1 Haiku ran the red, green and revert builds and test runs, and I verified the results in the logs.
