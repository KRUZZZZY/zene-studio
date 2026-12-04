FALSE-POSITIVE

# cluster gui-1203-session-enable-the-loudness-meter-on-a-m-3121c182d6f2

## The finding

`src/core/StripMeters.cpp:49` — "The channel loudness meter measures audio but does not limit it".
Control use: "Enable the loudness meter on a mixer channel: clipping" (open a mixer channel menu, choose the
loudness meter option, play the project). Expected: "the master stays at or under 0 dBFS". Observed: "the
master's held pre-fader peak rose above 0 dBFS (> 1.0) during this use, from None to 3.501, or its clip light
came on".

Luna's own doubt in the finding is correct, and the code and the tree's written contract both say so: a meter
measures. Enabling a passive meter is not a promise to limit, and this meter is passive by construction, by
documented contract and by test. Nothing in the strip-loudness path can raise, lower or otherwise alter the
signal that reaches the master.

## Why it is not a defect

### 1. The meter cannot write to the mixer signal (compile-time, not a policy)

- `include/StripMeters.h:57-58` — `void feed(const SampleFrame* buffer, float gain, f_cnt_t frames) noexcept;`
  The strip's block arrives as a pointer-to-const. The meter has no way to store back into it.
- `src/core/StripMeters.cpp:49-59` — `StripLoudness::feed` writes the gain-scaled samples into its **own**
  member `m_scratch`, feeds `m_meter` that copy, and publishes three floats (`publish()`, `:72-77`). The only
  writes are to `m_scratch`, `m_meter` and its three atomics.
- `src/core/StripMeters.cpp:148-159` — `stripmeters::measure` only dispatches (`runVu`, which reads
  `buffer[f][side]`, or `meter->feed(buffer, ...)`); no path writes through `buffer`.
- `src/core/MixerStrip.cpp:344` — the call site is
  `stripmeters::measure(channel, buffer, volume, frames)` inside `mixerstrip::updateMeters`, which is called
  from `Mixer.cpp:906` as `updateMeters(channel, channel.m_buffer, meterGain, frames)`. The channel's own
  audio block is read, never produced, by the meter stage.
- Both ends of the master's live loudness are equally passive: `src/core/ControlReversibilityTableMeter.cpp:60-68`
  states the contract — "Nothing here writes a project file, a render or an audio byte … `MasterLoudnessTap::feed()`
  hands the master mix to a measurement that takes it `const`".

### 2. Over full scale is *reported*, never prevented — by design

- `src/core/MixerStrip.cpp:342` — `if (peakL * volume >= 1.f || peakR * volume >= 1.f) { channel.m_clipped.store(true, …); }`
  The product's answer to > 0 dBFS is the clip light, not a clamp.
- `src/core/ControlCommandsSampleEdit.cpp:168` — the tree states the pipeline rule: "No limiter is applied (the
  float pipeline keeps values past 0 dBFS)".
- `src/core/MasteringChain.cpp:181` and `:210-215` — the only limiter in the tree is the **offline** mastering
  chain (`limitAndTrim` → `applyLimiter`), run by `mastering.run` on a render. The live mixer bus has none, and
  the strip meter is not part of either.
- `tests/src/core/MixerStripTest.cpp:190-200` (`theMetersAndTheClipLight`) — the existing product test asserts
  that 0.5 × fader 2.0 (0.9 pre-fader → 1.8 post-fader) **sets the clip flag** and that the VU/RMS readings still
  show the unclamped level. No test, and no code, claims the strip limits.
- `docs/FEATURE-LIST-0.3.0.md:181` — row 24 is "LUFS / loudness metering" (measurement). There is no row, no
  command and no manual text promising a live 0 dBFS ceiling.

### 3. The intended contract is the opposite of the expectation, and it is tested

- `tests/src/core/MeterTapTest.cpp:436-441` — `feedingAnArmedTapDoesNotChangeOneByte()`: "NEGATIVE CONTROL 3: the
  tap is PASSIVE. The buffer's bytes are hashed, then fed through an armed tap (true peak and all), then hashed
  again: not one sample may differ. A tap that wrote to its input … fails here".
- `tests/CMakeLists.txt:9229-9232` — the registered socket proof promises "the audio is byte-identical with the
  tap attached (the file's sha256 is unchanged by measuring it; two renders of one project have identical PCM
  with the tap armed and disarmed)".
- `tests/control-meter-commands.py:5-8` — "arm a PASSIVE loudness tap on the live master … and that neither path
  changes one byte of audio".
- `src/gui/shell/ShellCommandMenus.cpp:462` — the channel menu's "Loudness Meter" entry is `meter.arm`
  (`enabled`); `src/core/ControlCommandsMeter.cpp:16` calls the same tap "the passive tap's …" readout.

### 4. What the sweep actually measured

`pre_peak_left` / `pre_peak_right` in a strip's `meters` payload are `m_prePeakLeft` / `m_prePeakRight`
(`src/core/ControlCommandsMixerStrip.cpp:268-269`), the held peak of the channel's block **before** its fader.
On the master strip that is the held maximum of the mix sum. A 3.501 reading is the fixture mix summing to
≈ +10.9 dBFS; arming the meter is what made the reading appear ("from None to 3.501"), it is not what made the
signal hot. With every meter disarmed the same project produces the same sum and the same clip light, because
no live limiter exists (see 2). The finding's expectation therefore describes a master-bus limiter that this
product does not have and never promised on this path — not a defect in the meter it names.

## Verdict

FALSE-POSITIVE. The behaviour the sweep saw is the documented, tested, passive measurement path plus a hot
fixture mix; the file and line the finding names cannot be the cause of a > 0 dBFS master, and cannot fix it
either.

Strategy: no product change (`git diff` is empty for `src/`, `include/`, `plugins/`), so there is no red/green
regression test to write — a test that asserts an unchanged, already-asserted behaviour would pass without any
"fix" and would prove nothing. The claim is carried by the code references above and by the runs below.

## Commands run, with EXIT codes

All paths below are inside the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1203-session-enable-the-loudness-meter-on-a-m-3121c182d6f2`;
logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-enable-the-loudness-meter-on-a-m-3121c182d6f2.r1/logs`.

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `cmake --build <worktree>/build --target StripMeterModeTest MixerStripTest MeterTapTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R 'StripMeterModeTest\|MixerStripTest\|MeterTapTest' --output-on-failure` | `test-1.log` | 0 (3/3 passed: MeterTapTest 0.52 s, MixerStripTest 1.19 s, StripMeterModeTest 0.84 s) |
| 3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`, all eight rows PASS, "0 changed files") |
| 4 | `cd build/tests && ctest -R '^ControlMeterCommands$' --output-on-failure` | `test-2.log` | 8 — could not run: "this build has no loadable `audiofileprocessor` module" |
| 5 | `cmake --build <worktree>/build --target audiofileprocessor -j4` | `build-2.log` | 0 |
| 6 | `cd build/tests && ctest -R '^ControlMeterCommands$' --output-on-failure` | `test-3.log` | 0 (1/1 passed, 13.82 s) |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (re-run on the committed tree: "1 changed files", the report) | `gates-2.log` | 0 (`RESULT: PASS`, all eight rows PASS) |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1203-session-enable-the-loudness-meter-on-a-m-3121c182d6f2` | `submit-1.log` | 0 (`RESULT: PASS - submit`, no FAIL row; the five ASKs are answered in the Self-check below) |

What each run establishes:

- Run 2 `MeterTapTest` — passes `feedingAnArmedTapDoesNotChangeOneByte()` and the zero-allocation feeder: an
  armed loudness tap leaves the bytes it measures untouched.
- Run 2 `MixerStripTest` — passes `theMetersAndTheClipLight()`: a channel driven to 1.8 post-fader records the
  clip flag and is not limited.
- Run 2 `StripMeterModeTest` — passes `eachStripReadsItsOwnLoudness()` (a −23 dBFS tone reads −23.0 LUFS, a
  −7 dBFS tone through a 0.5 fader reads −13.02 LUFS) and `theStripMetersAllocateNothing()`: the strip's LUFS
  meter measures the calibrated level and allocates nothing per period.
- Run 6 `ControlMeterCommands` — the socket-level proof that arms the master loudness tap on a real `zene`
  process, plays the tree's loudness fixtures, reads the live readings off the wire, and asserts that the render
  is byte-identical (sha256) with the tap armed and disarmed. Enabling the loudness meter changes no audio byte.

Run 4 failed for an environment reason (a module missing from this lane's build tree), not for a product
reason; run 5 built that module and run 6 then passed. Both runs and both exit codes are recorded above.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not
  applicable: the verdict is FALSE-POSITIVE and no product file changed (`git diff` for `src/`, `include/`,
  `plugins/` is empty; `feature_check.py` reported "0 changed files" before the report commit, run 3, and
  "1 changed files" — the report — in run 7). There is no fix to revert. The proof is a code reference plus the
  runs above; `proof.json` records kind `code-reference` for this claim.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The three unit tests that were run are
  deterministic: `StripMeterModeTest` feeds synthetic sample blocks itself (the engine's device processing is
  stopped in `initTestCase`), `MixerStripTest` and `MeterTapTest` feed fixed buffers. Nothing in them injects
  wall-clock time. `ControlMeterCommands` (run 6) is an existing registered end-to-end socket test; it is not a
  test I wrote and it is not relied on for passivity in a timing-sensitive way — its passivity assertion is a
  sha256 comparison of two renders.
- **"The fix is at the cause and complete: every caller and sibling … consistent."** No fix. For completeness of
  the verdict I did check every path into the strip meter that the finding's file defines:
  `stripmeters::setMode` (`StripMeters.cpp:131-146`, control thread, builds the meter once),
  `stripmeters::measure` (`:148-159`) and `measureSilence` (`:161-172`, worker), and their callers
  `mixerstrip::updateMeters` / `silenceMeters` (`MixerStrip.cpp:305, 347`, from `Mixer.cpp:906`), plus the
  master's separate tap (`MasterLoudnessTap`, fed by `AudioEngine`, taken `const`). Every one of them reads.
  The only gain in the strip path is `m_gainReduction` / `runVu`, which publish values and touch no sample.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** No product file changed, no data path, no save
  format, no command id, no control-command snapshot. `mixer.set_strip`'s `meter_mode` names and the saved
  `metermode` attribute (`MixerStrip.cpp:368, 415, 440`) are untouched.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Given above: `include/StripMeters.h:57-58`, `src/core/StripMeters.cpp:49-59` and `:148-159`
  (const input, scratch copy, published atomics), `src/core/MixerStrip.cpp:342` (clip reported, not limited),
  `src/core/ControlReversibilityTableMeter.cpp:60-68` and `tests/CMakeLists.txt:9229-9232` (the passivity
  contract), `tests/src/core/MeterTapTest.cpp:436-441` (the passivity test), `docs/FEATURE-LIST-0.3.0.md:181`
  (row 24 is metering), `src/core/ControlCommandsSampleEdit.cpp:168` (the float pipeline keeps values past
  0 dBFS) and `src/core/MasteringChain.cpp:181,210-215` (the only limiter is the offline mastering chain).

## Other findings

- **The live master bus has no limiter.** The sweep's invariant "the master stays at or under 0 dBFS while
  playing" cannot hold for a hot mix in a float pipeline: `src/core/MixerStrip.cpp:342` reports the overshoot
  and `src/core/ControlCommandsSampleEdit.cpp:168` states the rule. If the owner wants a live ceiling, that is
  a master-bus limiter feature (its own headroom, look-ahead, latency/PDC, undo and realtime contract), not a
  change to the strip loudness meter — the meter cannot be the cause of the peak and cannot be its remedy.
- **`ControlMeterCommands` does not run in this lane's build tree until `audiofileprocessor` is built** (run 4,
  EXIT=8, "cannot run: this build has no loadable `audiofileprocessor` module"). Not touched here beyond
  building the module so the existing registered test could run (run 5, EXIT=0).
