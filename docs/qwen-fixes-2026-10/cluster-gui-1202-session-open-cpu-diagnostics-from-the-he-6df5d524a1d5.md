FALSE-POSITIVE

# gui-1202-session-open-cpu-diagnostics-from-the-he-6df5d524a1d5: "Master summing has no full-scale ceiling"

## Verdict and reasoning

The finding asks for a ceiling on the master sum so that the held pre-fader peak and the clip light never exceed 0 dBFS. That is not a defect; the
mixer bus is deliberately a 32-bit float sum that reports overs rather than hiding them.

- `src/core/MixHelpers.cpp:114-117` (`AddMultipliedOp`, `dst += src * m_coeff`) is the plain float summing primitive used by every routed
  send (`src/core/Mixer.cpp:969-979` and neighbours). A float bus has no representational limit at 1.0, so a loud mix legitimately sums above 1.0.
  Clamping or normalising inside the summing helper would change every channel's audio (it is shared by every send), not only the master.
- The "held pre-fader peak" and "clip light" are meters, i.e. detectors. `src/core/MixerStrip.cpp:335-342` raises `m_prePeakLeft/Right` and latches
  `m_clipped` when `peak * volume >= 1.f`. The documented contract is that a peak is held and the clip light is a latch the user clears with
  `mixer.clear_clips` ("Clear every channel's latched clip light and held pre-fader peak", `src/core/ControlCommandsMixerStrip.cpp:383`;
  `tests/src/core/MixerStripTest.cpp:26-28`, `theMetersAndTheClipLight` at `tests/src/core/MixerStripTest.cpp:190-201` asserts the clip
  light latches when a signal goes over full scale and clears only through `mixer.clear_clips`). A meter that did not report 1.147 for a
  signal at 1.147 would be wrong; the observed "peak 1.147, clipped=true" is the meter working as specified.
- Hard limiting to full scale happens at the output/export conversion stage, where it belongs: `src/core/audio/AudioDevice.cpp:202` and `:217`
  call `AudioEngine::clip()` (`include/AudioEngine.h:427`) before converting to integer device samples. So the audio that reaches a device is
  never beyond full scale; only the internal float bus and its meters keep the headroom, which is what lets the user turn the master or a send
  down and recover the signal losslessly.
- The sweep's own repro is "Master 100%" with a project whose instrument track is loud enough to sum to 1.147: the cause is the project's
  gain staging (the user lowers the master/channel fader, which is exactly what the clip light prompts), not a missing code path. The CPU diagnostics
  dialog from the finding's control (`Open CPU diagnostics ...`) plays no part in the audio level.
- Adding a master ceiling would be a new feature (a limiter with threshold/release/lookahead, a saved master setting, a UI) and would alter the
  output of every existing project that exceeds 0 dBFS on the float bus, which breaks the "old projects load and sound exactly as before" rule.

No product code was changed, so no regression test applies (nothing fails before and passes after).

## Commands run (copied from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-open-cpu-diagnostics-from-the-he-6df5d524a1d5.r1/logs`

- `cmake --build build --target MixerStripTest -j4 > .../logs/build-1.log 2>&1` : log ends "Built target MixerStripTest" (build completed).
- `cd build/tests && ctest -R MixerStrip --output-on-failure > .../logs/test-1.log 2>&1` : `Test #294: MixerStripTest ... Passed`
  (this is the test that asserts the meter reports over-full-scale and latches the clip light). The regex also matched
  `MixerStripFeaturesTest` (#526), which is not built in this tree ("Could not find executable"); that is unrelated to this finding.
  The build step exited EXIT=0; the ctest step exited EXIT=8, only because of that unbuilt `MixerStripFeaturesTest` executable (MixerStripTest itself Passed).
- `cd build/tests && ./MixerStripTest theMetersAndTheClipLight -v1 > .../logs/test-2.log 2>&1` : EXIT=0 (the log holds only fontconfig noise, no per-function lines, so the exit code is the evidence).

## Not reproduced

I did not replay the sweep project (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/...`), so the 0.589 -> 1.147 trace itself is unverified here;
the verdict rests on the code and the existing test contract above, not on a measurement.

## Other findings

None.

## Self-check

- Regression test red/green: not applicable. Verdict is FALSE-POSITIVE, no product code changed, so there is no fix to revert.
- Deterministic test: not applicable (no new test). The cited existing test `theMetersAndTheClipLight` drives `mixerstrip::updateMeters` directly with fixed sample values, no timing.
- Fix at the cause / callers and siblings: no fix made. Sibling check: `addMultiplied`, `addMultipliedByBuffer` and the panned-send path in `Mixer.cpp:953-979` all share the same unclamped float sum, consistent with the by-design headroom.
- No collateral damage: nothing changed, so saved projects load as before.
- FALSE-POSITIVE evidence: `src/core/MixerStrip.cpp:342` (clip latch, meter by contract), `src/core/ControlCommandsMixerStrip.cpp:383` (clear_clips contract), `tests/src/core/MixerStripTest.cpp:190-201`, `src/core/audio/AudioDevice.cpp:202,217` (device-stage clip), `src/core/MixHelpers.cpp:114-117`.

Delegation: Haiku ran the MixerStripTest build and ctest; I read its log output myself (`build-1.log` tail, `test-1.log` head) before using it.
