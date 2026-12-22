FALSE-POSITIVE

# Cluster gui-1201-session-enable-the-loudness-meter-on-a-m-e7d694fc07a6 — the loudness meter measures peaks; it is not a limiter

Finding (Luna patrol, gui-1201, `src/core/MasterLoudnessTap.cpp:137`):

> the loudness meter measures peaks but does not limit them
> expected: while "Open a mixer channel menu, choose the loudness meter option, and play the project."
> runs: the master stays at or under 0 dBFS
> observed: the master's held pre-fader peak rose above 0 dBFS (> 1.0) during this use, from None to
> 3.106, or its clip light came on
> root cause (Luna): MasterLoudnessTap reads and measures the master signal without writing to its
> samples; enabling the meter does not constrain gain or prevent clipping.

## Verdict: FALSE-POSITIVE

The cited line is the passivity statement itself: `src/core/MasterLoudnessTap.cpp:137` reads
`no lock and no write to the samples.` The tap is a read-only observer by written contract, by
design, and by a registered proof test. Luna's own doubt is the correct reading: a meter reports
level, and holding the master at or under 0 dBFS is a limiter's job, a different feature. The
expected outcome in the sweep is the error, not the code: `3.106` is a fact about the project's
master mix that the meter *measured*, and the tap neither raised nor could have lowered it.

Nothing in the tree changes gain when the meter is armed. `meter.arm` calls
`MasterLoudnessTap::setEnabled()` and nothing else (`src/core/ControlCommandsMeter.cpp:184-200`);
`AudioEngine::renderStageMix()` multiplies by `m_masterGain` and then hands the finished period to
the tap (`src/core/AudioEngine.cpp:1190-1209`), and no audio-path code reads the tap back.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | `feed()` takes the master `const` and has no non-const access to it | `src/core/MasterLoudnessTap.cpp:125` | `void MasterLoudnessTap::feed(const SampleFrame* frames, f_cnt_t frameCount) noexcept`; the only writes in the function are to its own atomics (`:133`, `:143-144`, `:158-160`) and to its own meter |
| E2 | The cited line states the passivity, not a defect | `src/core/MasterLoudnessTap.cpp:134-137` | "…no lock and no write to the samples." — the finding's `line: 137` points at the sentence that says the tap does not write |
| E3 | The class documents itself as a meter and nothing else | `include/MasterLoudnessTap.h:43-52` | "WHAT THIS IS, AND WHAT IT IS NOT. Feature row 24 … boards a loudness METER … This class is that observation point and nothing else" |
| E4 | The contract states the bytes are unchanged, and names the proof | `include/MasterLoudnessTap.h:60-65` | "only READS the frames it is given … the bytes that reach the device … are the bytes that were measured, unchanged. That is the passivity property the registered proof asserts (`tests/src/core/MeterTapTest.cpp` …)" |
| E5 | The registered proof exists and passed this session | `tests/src/core/MeterTapTest.cpp:382-397`; `logs/test-1-metertaptest.log` | `feedingAnArmedTapDoesNotChangeOneByte` hashes the buffer before and after an armed feed; `ctest -R MeterTapTest` ran 1/1 and passed, EXIT=0 |
| E6 | Arming touches no gain | `src/core/ControlCommandsMeter.cpp:184-200` | `handleArm()` resolves the tap and calls `tap->setEnabled(requested)`; no model, no gain, no DSP |
| E7 | The tap is fed after the mix and the master gain, and nothing downstream reads it | `src/core/AudioEngine.cpp:1190-1209` | `mixer->masterMix(...)`, `MixHelpers::multiply(..., m_masterGain, ...)`, then `m_masterLoudness->feed(...)`; the gain path does not consult the tap |
| E8 | The menu item the sweep drove is the arm command itself | `src/gui/shell/ShellCommandMenus.cpp:463` | `choices(menu, "Loudness Meter", "meter.arm", "enabled", {})` — the widget drives E6, nothing more |
| E9 | The design says "Passive" in its own words | `docs/METER-SURFACE.md:94-98` | "**Passive.** `feed()` takes `const SampleFrame*` … There is no copy, no second render … the samples that reach the device are the samples that were measured." |
| E10 | Row 24 is metering, not limiting | `docs/FEATURE-LIST-0.3.0.md:181` | "LUFS / loudness metering" |
| E11 | A hot master is measured, not capped — reproduced with the finding's own number | `logs/probe-1-run.log`, source `logs/probe-1-source.cpp` | a buffer peaking at 3.106 (+9.84 dBFS) fed through an **armed** tap: `buffer_hash_before = d99641004296677f`, `buffer_hash_after_armed = d99641004296677f`, `tap.samplePeak = 3.106000`. The tap reported the peak and changed no byte |
| E12 | The feature's designed answer to over-0 dBFS material is a warning | `…/ux-sweep/session/runs/m0-train-58/chunk-03/1_TripleOscillator.wav.loudness.txt` (read this session) | `true_peak_dbtp = 6.72` … `verdict = WARN (loudness and true peak)` — the product reports the overload; it does not silently remove it |
| E13 | The same sweep recorded the use itself as a PASS | `…/m0-train-58/chunk-03/final.md:19` (read this session) | `a-loudness-meter-channel` … `"verdict":"PASS"` … "The header changed from off to - / -, then displayed -9.6 / 6.7 during playback." |
| E14 | Where the engine really bounds the signal | `src/core/audio/AudioDevice.cpp:202`, `src/core/audio/AudioFileWave.cpp:163` | `AudioEngine::clip(...)` in the device's S16 conversion, and `SFC_SET_CLIPPING` in the export writers. That is the existing bound; the meter is not part of it and never was |

## Why the expected outcome cannot be implemented as a fix

1. Keeping the master at or under 0 dBFS during playback requires writing to the master samples.
   That is the one property the tap's contract forbids (E3, E4, E9) and the one the registered test
   exists to catch (E5). Satisfying the sweep would mean weakening `feedingAnArmedTapDoesNotChangeOneByte`,
   which the brief forbids.
2. It would change the audio every existing project renders — collateral damage outside this bug,
   and a new feature (a master limiter), not row 24's metering (E10).
3. A meter that clamped or hid an overload would be the worse defect: the render path's `WARN`
   verdict (E12) is how this release tells a user the master is hot.

The finding's observed numbers are consistent with that reading: a held sample peak of 3.106
(+9.84 dBFS) and a true peak of +6.7 dBTP describe a master mixed hot, and the tap published
`max(|L|,|R|)` of what the mixer produced (`src/core/MasterLoudnessTap.cpp:138-144`). The clip light
coming on is the peak watch reporting a true fact.

## Test matrix

| Case | What it would exercise | Result |
|---|---|---|
| Normal path | arm the tap and feed the finding's own 3.106 peak | tap reports 3.106, buffer bit-identical (E11, `logs/probe-1-run.log`) |
| Failure / refusal | n/a | No product code changed, so there is no new refusal path to test |
| Exhaustion | n/a | No product code changed |
| Reconfiguration | arming, re-arming, disarming | Covered by the registered `MeterTapTest`, which passed this session (E5); the tap clears and re-arms without touching audio |
| Audio-thread constraints | allocation, locking, logging on the audio thread | Unchanged: no product code touched; `feedingAnArmedTapAllocatesNothing` passed in the same run (E5) |
| Supported platforms | Qt 5 / Qt 6, MSVC, GCC | n/a: no product code changed, so no new platform surface |

## Commands and EXIT codes

| Command | EXIT | Log |
|---|---|---|
| `cmake --build build --target MeterTapTest -j4` | 0 | `logs/build-1-metertaptest.log` |
| `ctest -R MeterTapTest --output-on-failure` (from `build/tests`) | 0 | `logs/test-1-metertaptest.log` (1/1 passed) |
| `/usr/bin/c++ -std=c++20 -O2 -DNDEBUG -DLMMS_STATIC_DEFINE -DLMMS_TESTING -I<build/src> -I<build> -I<build/include> -I<wt> -I<wt/include> probe.cpp src/core/MasterLoudnessTap.cpp src/core/LufsMeter.cpp -o probe` | 0 | `logs/probe-1-build.log` |
| `probe` | 0 | `logs/probe-1-run.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log` — `RESULT: PASS` |

The probe is a throwaway program outside the repository (`logs/probe-1-source.cpp`, built in
`$TMPDIR/probe`); it is not added to the tree and registers no test.

## Product change: none

This report is the only file in the commit. No test was added: a "regression test" for this finding
would have to assert that the meter *must* limit, i.e. assert the presence of a feature that the
registered proof forbids the code to have.

## Self-check

| ASK item | Answer with evidence |
|---|---|
| The regression test FAILS with your product change reverted and PASSES with it (exit codes). | Not applicable: verdict is FALSE-POSITIVE and **no product code changed**, so there is no red/green pair and step 4b (`fix.patch`) was not run. The check's own "tests added or changed" item passed this run as claim-only closure (`logs/submit-1.log`). The demonstration that the behaviour is the contract is `logs/probe-1-run.log` (EXIT=0): the finding's own 3.106 peak through an armed tap leaves the buffer hash identical and is reported, not clamped. A "regression test" here would have to assert that the meter limits, i.e. assert a feature the registered proof forbids. |
| The test is deterministic: no wall-clock timing, sleeps or races. | No test was added. The probe injects a fixed signal (3.106-amplitude 1 kHz sine at 48 kHz, 2.0 s) and compares an FNV-1a hash before/after; nothing depends on time, scheduling or thread order (`logs/probe-1-source.cpp`). The registered test I ran uses the same fixed vectors and the tap's own seam `setMasterLoudnessTapNextQuietWaitResultForTesting` instead of sleeping (`include/MasterLoudnessTap.h:245-246`). |
| The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent. | No code changed, so nothing to keep consistent. Callers were still enumerated for the verdict: the tap's `feed()` has exactly one caller, `src/core/AudioEngine.cpp:1208` (search `*Loudness*->feed` returned that line and the doc snippet only); `setEnabled()` is reached from `src/core/ControlCommandsMeter.cpp:196` and the tests; snapshots are read by `src/core/ControlCommandsMeter.cpp:122`, `src/core/ControlCommandsMeterSpeech.cpp:72` and `src/gui/MeterSpeech.cpp:147`. None of them touches gain, so none is a sibling of the behaviour the sweep expected. |
| No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it. | No product code, no limit and no check added, so nothing can change loading, saved data or any other caller. The only tree change is this markdown report. |
| If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it. | `include/MasterLoudnessTap.h:43-52` ("a loudness METER … this observation point and nothing else"), `:60-65` ("only READS the frames … unchanged. That is the passivity property the registered proof asserts"), `src/core/MasterLoudnessTap.cpp:125` (const frames), `:134-137` (the cited line: "no write to the samples"), `docs/METER-SURFACE.md:94-98` ("Passive."), and the registered proof `tests/src/core/MeterTapTest.cpp:382-397` which passed this session (E1, E3, E4, E5, E9). |

## Other findings

1. The master mix can exceed 0 dBFS and the only hard bound is the S16 device conversion and
   libsndfile's clipping in the export writers (E14). A master limiter / true-peak ceiling is a
   board feature request, not a bug in the meter.
