FIXED

# new-p23-112: FrequencyShifter updateSampleRate leaves m_toneState stale

## Verdict: REAL (partly)
`FrequencyShifterEffect::updateSampleRate()` (plugins/FrequencyShifter/FrequencyShifterEffect.cpp:263) rebuilt both Hilbert filters, cleared and resized the delay ring, and zeroed `m_dampState` (line 278). It left `m_toneState` (the output 1-pole lowpass, written at line 242-243) untouched. After a sample-rate change that filter kept its old-rate state while every other filter state was reset.

Scope of the fix: only `m_toneState` was missing. The finding also asks to reset phase/shift state. I did not do that, because those values do not depend on the sample rate:
- `m_phase`, `m_lfoPhase`, `m_truePhase` are radians (increments are recomputed from `m_twoPiOverSr` each buffer).
- `m_trueShift` is in Hz.
- `m_trueDelay` is already recomputed in `updateSampleRate` (line 281).

Resetting them would add a phase jump and change behaviour outside the bug. The user-driven reset buttons still handle the phase case.

Fix: one line, `m_toneState = {};` after `m_dampState = {};` (FrequencyShifterEffect.cpp:279). It runs in the `sampleRateChanged` slot, not on the audio thread, and does not allocate. It adds no control command and changes no saved data.

## Regression test
`PluginPortsMigrationTest::frequencyShifterSampleRateChangeClearsToneState` (tests/src/plugins/PluginPortsMigrationTest.cpp). It loads the real frequencyshifter plugin, processes one buffer and asserts the tone state is non-zero (precondition). It then changes the sample rate via `setSampleRateForTesting` and asserts that damp and tone state are both zero. It is deterministic: no timing, sleeps or threads. I added test-access getters `toneState` and `dampState` to the existing `FrequencyShifterEffectTestAccess`.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-112.r1/logs)
- RED (test only, no fix): `cmake --build build --target PluginPortsMigrationTest -j4 > build-red.log` EXIT=0; `cd build/tests && ctest -R PluginPortsMigrationTest --output-on-failure > test-red.log` EXIT=8. The new slot FAILED: `'toneAfter[0] == 0.f && toneAfter[1] == 0.f' returned FALSE`.
- GREEN (with fix): build-green.log EXIT=0; test-green.log ctest EXIT=8. New slot PASS.
- 4b revert: `git apply -R fix.patch` EXIT=0; build-revert.log EXIT=0; test-revert.log ctest EXIT=8. New slot FAIL (same message).
- 4b reapply: `git apply fix.patch` EXIT=0; build-reapply.log EXIT=0; test-reapply.log ctest EXIT=8. New slot PASS.
- The ctest EXIT=8 in every run is caused by four slots that fail identically with and without the fix (they failed in the RED run before any product change): `malletsVoiceLimitIsEnforcedPerInstrument`, `malletsVoiceLimitSurvivesDeviceChange`, `nonRealtimeLadspaEffectsAreInvalid`, `slice8PluginsAreLiveAndExact`. Totals: RED 96 pass / 5 fail / 2 skip; GREEN 97 / 4 / 2. No other slot changed. The test logs contain a flood of `FileRead::open ... stk-rawwaves/*.raw` errors, so those raw wave files are probably absent from this checkout (unverified as the cause). I removed those repeated lines from the saved logs (about 780 MB each, filtered count noted at the end of each log); everything else is intact.
- Gates: `python3 .../feature_check.py <worktree> > gates.log` EXIT=0, all PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length), RESULT: PASS.

## Other findings
- The four pre-existing failing slots above, likely environmental (missing stk-rawwaves assets / LADSPA SWH Decimator fixture). Not touched.

Delegation: Haiku ran the RED build+ctest, then the GREEN build+ctest and the 4b revert/reapply cycle (I checked the results in the logs myself). The fix, test design, report and commit are mine.

## Self-check
- Reverted vs fixed: with the product change reverted the new slot FAILED (test-revert.log, ctest EXIT=8, `toneAfter[0] == 0.f && toneAfter[1] == 0.f returned FALSE`); with it applied it PASSED (test-green.log and test-reapply.log). The ctest EXIT=8 in every run comes from four unrelated slots that also failed in the RED run before any product change. The proof manifest records red_exit=8 and green_exit=0, where green_exit=0 means the new slot passed, not the whole ctest run.
- Deterministic: yes. The test uses the existing seam `AudioDevice::setSampleRateForTesting` plus a direct `engine->sampleRateChanged()` call, one fixed 256-frame constant input buffer, and reads state through the `FrequencyShifterEffectTestAccess` friend. There are no sleeps, timers, threads or wall-clock use.
- Complete at the cause: `updateSampleRate` has two callers, the constructor (FrequencyShifterEffect.cpp:62, where the state is already zero) and the `AudioEngine::sampleRateChanged` connection (line 60). Every sample-rate-dependent state is now reset or recomputed: Hilbert filters (lines 270-271), ring buffer and write index (275-277), damp state (278), tone state (279, the fix), and `m_trueDelay` (281). Phase, LFO phase and shift state are rate-independent (radians and Hz) and were left alone on purpose, see the verdict section.
- No collateral damage: the change zeroes one in-memory filter state during a sample-rate change. It is not saved in projects and adds no limit, check or control command. It runs in the sampleRateChanged slot, not in `processImpl`, and does not allocate.
- Not applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
