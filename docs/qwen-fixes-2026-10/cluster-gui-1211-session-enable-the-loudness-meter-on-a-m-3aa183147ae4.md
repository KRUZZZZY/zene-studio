FALSE-POSITIVE

# cluster gui-1211-session-enable-the-loudness-meter-on-a-m-3aa183147ae4

## The finding

`src/core/Mixer.cpp:980` — "Loudness-meter playback lets the master exceed full scale".
Control use: "Enable the loudness meter on a mixer channel: clipping" (open a mixer channel menu, choose the
loudness meter option, and play the project). Expected: "the master stays at or under 0 dBFS". Observed: "the
master's held pre-fader peak rose above 0 dBFS (> 1.0) during this use, from None to 3.578, or its clip light
came on".

Luna's root cause — "The receive path adds each active channel at its fader and send gain without limiting the
summed signal" — names a true property of the code, but not a defect in the loudness meter, and not a defect
at all. Enabling either loudness surface is passive measurement that cannot alter samples; it only made the
already-hot seeded mix's held peak / clip light visible. The float summing bus intentionally carries >1.0 sums
and reports them via the clip latch; there is no live master limiter in this product (only the offline mastering
limiter), so "master stays <= 0 dBFS while playing a hot fixture" was never a promised invariant. This is the
identical finding adjudicated FALSE-POSITIVE on the prior train in
`docs/qwen-fixes-2026-10/cluster-gui-1203-session-enable-the-loudness-meter-on-a-m-3121c182d6f2.md` (same control,
same peak ~3.5).

## Why it is not a defect (all lines verified this session on this branch)

### 1. The channel menu arms a passive tap, not a limiter

- `src/gui/shell/ShellCommandMenus.cpp:462` — the channel menu's "Loudness Meter" entry is
  `choices(menu, "Loudness Meter", "meter.arm", "enabled", {})`, i.e. arming the master loudness tap.
- `include/MasterLoudnessTap.h:60-65` — the tap contract: feed "only READS the frames it is given:
  `feed()` takes `const SampleFrame*` … so the bytes that reach the device (or the render's file) are the bytes
  that were measured, unchanged".
- `include/MasterLoudnessTap.h:186` — `void feed(const SampleFrame* frames, f_cnt_t frameCount) noexcept;`
  takes const input.
- `src/core/AudioEngine.cpp:1200-1211` — `m_masterLoudness->feed(m_outputBufferWrite.get(), m_framesPerPeriod)`
  runs after mixing; comment: "the PASSIVE loudness tap … read only, in place".

### 2. The per-strip LUFS path is equally passive

- `include/StripMeters.h:57-58` — `void feed(const SampleFrame* buffer, float gain, f_cnt_t frames) noexcept;`
  The strip's block arrives as pointer-to-const.
- `src/core/StripMeters.cpp:49-59` — `StripLoudness::feed` writes gain-scaled samples into its **own**
  `m_scratch` (`:55`), calls `m_meter.processBlock(m_scratch.data(), count)` (`:56`), and publishes three
  floats (`publish()`, `:72-77`). The only writes are to `m_scratch`, `m_meter` and its atomics.
- `src/core/StripMeters.cpp:148-159` — `stripmeters::measure` only dispatches (`runVu`, which reads
  `buffer[f][side] * gain`, or `meter->feed(buffer, ...)`); no path writes through `buffer`.

### 3. The receive/master summing is plain unbounded float addition, by design

- `src/core/Mixer.cpp:979` — `const float v = postinserts::faderValue(*sender, senderRoute) * sendModel->value();`
  and `:980` `MixHelpers::addMultiplied(m_buffer, ch_buf, v, fpp);` — plain float summing, no clamp.
- `src/core/MixHelpers.cpp:114-126` — `AddMultipliedOp::operator()` is `dst += src * m_coeff;` and
  `addMultiplied` runs it; `:160-161` confirms `addMultipliedByBuffer` is likewise unbounded `dst += src*coeff`.
- `src/core/Mixer.cpp:2628` (sample-exact sibling) and `:2633` — master stage:
  `MixHelpers::addMultipliedByBuffer(_buf, m_mixerChannels[0]->m_buffer, 1.0f, volBuf, fpp)` /
  `MixHelpers::addMultiplied(_buf, m_mixerChannels[0]->m_buffer, v, fpp)` with only the master fader value;
  no limiter/clamp between sum and output.
- `src/core/MixerStrip.cpp:342` — `if (peakL * volume >= 1.f || peakR * volume >= 1.f) { channel.m_clipped.store(true, …); }`
  The product response to >0 dBFS is latching/reporting the clip light, not preventing it.
- `src/core/ControlCommandsSampleEdit.cpp:168` — documented pipeline rule: "No limiter is applied (the float
  pipeline keeps values past 0 dBFS)".
- `src/core/MasteringChain.cpp:181` (`applyLimiter`) and `:210-214` (`limitAndTrim`) — the tree's only limiter
  is offline, invoked on renders via `mastering.run`, not on the live mixer bus.

### 4. The intended contract is pinned by existing tests

- `tests/src/core/MeterTapTest.cpp:436-456` — `feedingAnArmedTapDoesNotChangeOneByte`: hashes a buffer before
  and after feeding an armed tap and requires bit-identity (`QCOMPARE(after, before);` at `:451`).
- `tests/src/core/MixerStripTest.cpp:190-201` — `theMetersAndTheClipLight`: feeds 0.9 pre-fader × fader 2.0 and
  asserts `m_clipped` set (`:196 // 0.9 x 2 is over full scale`) with the level unclamped.

### 5. What the sweep actually measured

Arming the meter is what made the reading appear ("from None to 3.578"); it is not what made the signal hot.
With every meter disarmed the same seeded project produces the same sum and the same clip light, because no
live limiter exists (see 3). The finding's expectation describes a master-bus limiter this product does not have
and never promised on this path — not a defect in the meter or in the summing path it names. The named line
(`Mixer.cpp:980`) cannot be the cause of a >0 dBFS master *introduced by the loudness meter*, and changing it
to clamp would break the pinned contract in (4) and alter rendering of every existing over-0 dBFS project.

## Verdict

FALSE-POSITIVE. No product change (`git diff` is empty for `src/`, `include/`, `plugins/`), so there is no
red/green regression test to write — a test asserting an unchanged, already-asserted behaviour would pass
without any "fix" and would prove nothing. The claim is carried by the code references above and by the runs
below; `proof.json` records kind `code-reference`.

## Commands run, with EXIT codes

All paths below are inside the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1211-session-enable-the-loudness-meter-on-a-m-3aa183147ae4`;
logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-enable-the-loudness-meter-on-a-m-3aa183147ae4.r1/logs`.
Base commit: `956872bb3d`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build build --target StripMeterModeTest MixerStripTest MeterTapTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R 'StripMeterModeTest\|MixerStripTest\|MeterTapTest' --output-on-failure` | `test-1.log` | 0 (3/3 passed: MeterTapTest 1.19 s, MixerStripTest 2.96 s, StripMeterModeTest 2.49 s) |
| 3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`, all rows PASS, "0 changed files") |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (re-run with the report added: "1 changed files") | `gates-2.log` | 0 (`RESULT: PASS`, all rows PASS) |

What each run establishes:

- Run 2 `MeterTapTest` — passes `feedingAnArmedTapDoesNotChangeOneByte()`: an armed loudness tap leaves the
  bytes it measures untouched.
- Run 2 `MixerStripTest` — passes `theMetersAndTheClipLight()`: a channel driven over full scale records the
  clip flag and is not limited.
- Run 2 `StripMeterModeTest` — the per-strip loudness/VU meter path measures without altering the channel.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not
  applicable: the verdict is FALSE-POSITIVE and no product file changed (`git diff` for `src/`, `include/`,
  `plugins/` is empty; `feature_check.py` reported "0 changed files", run 3). There is no fix to revert. The
  proof is a code reference plus the runs above; `proof.json` records kind `code-reference`.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The three unit tests run are
  deterministic: they feed fixed/synthetic buffers directly (no device playback, no sleeps, no injected
  wall-clock). No new test was written, so no new timing surface exists.
- **"The fix is at the cause and complete: every caller and sibling … consistent."** No fix. For completeness
  of the verdict I checked every sibling of the named summing line and both loudness surfaces:
  the receive branches `Mixer.cpp:969,973,980,984,989,994` (all plain `addMultiplied*`, equally unclamped),
  the master stage `Mixer.cpp:2628,2633`, `stripmeters::measure`/`measureSilence`/`setMode`
  (`StripMeters.cpp:131,148,161`, all read-only via const buffer into own scratch), and the master tap feed
  site `AudioEngine.cpp:1210` (const, after mixing). Every one reads; none limits, by design.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** No product file changed, no data path, no save
  format, no command id (no control command added; the ControlCommandsSnapshot canary is untouched), no
  realtime-thread change. Adding a ceiling here would have changed rendering of every existing over-0 dBFS
  project and export — another reason it must not be smuggled in as a "meter fix".
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Given above: `ShellCommandMenus.cpp:462` (menu arms `meter.arm`), `MasterLoudnessTap.h:60-65,186`
  and `AudioEngine.cpp:1200-1211` (passive master tap), `StripMeters.h:57-58` and `StripMeters.cpp:49-59,148-159`
  (passive strip meter), `Mixer.cpp:979-980,2628,2633` and `MixHelpers.cpp:114-126,160-161` (unbounded float
  summing), `MixerStrip.cpp:342` (clip reported, not limited), `ControlCommandsSampleEdit.cpp:168` (float
  pipeline keeps values past 0 dBFS), `MasteringChain.cpp:181,210-214` (only limiter is offline),
  `MeterTapTest.cpp:441-456` and `MixerStripTest.cpp:190-201` (pinned passivity / unclamped clip contract).

## Other findings

- **The live master bus has no limiter.** The sweep's invariant "the master stays at or under 0 dBFS while
  playing" cannot hold for a hot mix in a float pipeline: `MixerStrip.cpp:342` reports the overshoot and
  `ControlCommandsSampleEdit.cpp:168` states the rule. If the owner wants a live ceiling, that is a master-bus
  limiter feature (its own headroom, look-ahead, latency/PDC, undo and realtime-allocation contract under
  AGENTS.md rule 4), not a change to the loudness meter and not a clamp at `Mixer.cpp:980` — the meter cannot
  be the cause of the peak and cannot be its remedy. Not done here, per scope.
