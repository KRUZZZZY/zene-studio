FIXED

# gui-1211-session-mixer-volume-mute-and-solo-3aa183147ae4: "Muted and solo-muted channels retain lit peak meters"

## Verdict and evidence

REAL. The GUI's peak-mode meter is fed from `MixerChannel::m_peakLeft/m_peakRight`
(`src/core/Mixer.cpp:902-903`, raised only on the unmuted worker path in
`updateChannelMeters`), consumed each tick by `MixerView::updateFaders`
(`src/gui/MixerView.cpp:1061-1081`): when the GUI has consumed a peak it sets the
channel peak to `-1` and the bar only decays while a fresh value (`>= 0`) is
republished. An unmuted silent period republishes `0` every period, so the bar
falls. A muted (or solo-muted) channel never runs its worker; `Mixer::masterMix`
(`src/core/Mixer.cpp:2590`) and the detector-only path (`src/core/Mixer.cpp:898`)
call `mixerstrip::silenceMeters`, which (before this fix) zeroed RMS/live/send
peaks but left `m_peakLeft/m_peakRight`, `m_speechPeakLeft/Right` and
`m_preMeterLeft/Right` at their last values. With no republication and no decay
input, the GUI froze the bars at the last unmuted level — exactly the sweep's
shots 54–56 (solo-muted channels 3–5 still fully green seconds after solo).

Fix (`src/core/MixerStrip.cpp:347`, `silenceMeters`): zero the remaining live
sources — `m_peakLeft/Right`, `m_speechPeakLeft/Right`, `m_preMeterLeft/Right` —
alongside the already-zeroed RMS/live peaks. The held pre-fader peak
(`m_prePeakLeft/Right`) and the latched clip light are detectors by contract
(`include/Mixer.h:154-163`, cleared only by `mixer.clear_clips` at
`src/core/ControlCommandsMixerStrip.cpp:317-327`) and keep their values; the
header comment (`include/MixerStrip.h:89-91`) was updated to match. No allocation,
lock or log on the audio thread (plain stores, same as the existing lines); no
control command added; no saved-data change.

## Regression test

`StripMeterModeTest::aMutedPeriodSilencesEveryLiveMeterSource`
(`tests/src/core/StripMeterModeTest.cpp:259`): drives a loud period through
`mixerstrip::updateMeters`, sets the post-fader/speech peaks as the worker does,
asserts the live sources are non-zero, calls `mixerstrip::silenceMeters` (what
`masterMix` runs for a muted channel), then asserts every live source reads 0
and the held pre-fader peak survives. Deterministic (fixed buffer, no sleeps,
no timers). It was first written in `MixerStripTest.cpp`, then moved to
`StripMeterModeTest.cpp` because `MixerStripTest.cpp` sat at 498 code lines and
the test pushed it over the 500-line file-length gate (528); the move keeps the
gate green without touching any baseline.

RED (without the product fix): EXIT=1 —
`FAIL! ... Actual (muted->m_peakLeft): 0.8, Expected (0.f)` at
`StripMeterModeTest.cpp(280)` (log `test-red-4.log`).
GREEN (with the fix): EXIT=0 (log `test-green-6.log`).
Step-4b proof: `git diff -- src/core/MixerStrip.cpp include/MixerStrip.h > fix.patch`
EXIT=0; `git apply -R fix.patch` EXIT=0; rebuild EXIT=0; test EXIT=1;
`git apply fix.patch` EXIT=0; rebuild EXIT=0; test EXIT=0.

## Commands run (log folder r2/logs; EXIT codes as echoed)

- `cmake --build build --target StripMeterModeTest MixerStripTest -j4` EXIT=0 (`build-4.log`)
- `./StripMeterModeTest aMutedPeriodSilencesEveryLiveMeterSource` EXIT=1 before fix (`test-red-4.log` after revert), EXIT=0 after (`test-green-6.log`)
- `ctest -R "StripMeterModeTest|MixerStripTest|MixerMeteringTest" --output-on-failure` from `build/tests` EXIT=0, 3/3 passed (`test-family-3.log`)
- GUI proof: `QT_QPA_PLATFORM=offscreen python3 gui1211-shot.py build/zene` EXIT=0 (`gui-shot-2.log`): two sample tracks with generated tones on separate mixer channels, playback, mute ch1, unmute, solo ch1; screenshot `gui1211-mixer-solo-muted-dark.png` (sha256 0f70abf61172a8bfbe2abe4be0f9ed53cb183eaaf46331259248983d1a6f2df8) shows Channel 1 + Master lit and the solo-muted Channel 2 dark after settling.
- `python3 feature_check.py <worktree>` EXIT=0, RESULT: PASS (`feature-check-2.log`)

## Self-check

- Red/green proven by the revert/reapply cycle above (EXIT 1 without, 0 with).
- Deterministic: fixed sample buffer through `updateMeters`/`silenceMeters`; no wall-clock, sleeps or races. The new stores are relaxed atomics / the same plain-float write the GUI already consumes-and-clears each tick, on the same thread that already wrote them (masterMix); local TSan does not run on this box, reasoned as above.
- Cause and siblings: both `silenceMeters` callers (muted in `masterMix`, detector-only in `updateChannelMeters`) needed the same republication; speech peaks (meter-speech commands) and the pre-meter peak (pre_fader mode) are the sibling live sources, zeroed consistently. VU/LUFS already decayed via `measureSilence` and are untouched.
- No collateral: held peak and clip latch semantics unchanged (pinned by the test's last two assertions and by the existing `theMetersAndTheClipLight`); project save/load untouched; no new control commands.
- Gates: feature-check PASS (all 8 rows); no skips added; the regression lives in `StripMeterModeTest.cpp` (216 code lines, under the limit) instead of pushing `MixerStripTest.cpp` (498) over it.

## Other findings

None.
