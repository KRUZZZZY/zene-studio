FALSE-POSITIVE

# Cluster gui-1203 — "Recorded instrument notes can drive the master above full scale"

Finding file:line (historical): `src/core/AudioEngine.cpp:1192`. The finding asks for a peak ceiling on the
master path. The master is a float bus by contract: an over is *reported* (held pre-fader peak plus a latched
clip light) and clamped exactly once, at conversion to the hardware or file sample format. MIDI take
recording adds no audio of its own, so there is no recording-specific defect behind the 1.179 either.

## 1. Evidence (all lines read in this tree, this session)

| # | Fact | Evidence |
|---|---|---|
| 1 | After the mix the engine applies only the master gain; there is deliberately no ceiling here. | `src/core/AudioEngine.cpp:1190-1192` (`mixer->masterMix(...)`, then `MixHelpers::multiply(..., m_masterGain, ...)`). |
| 2 | The master mixdown is a plain float sum at the master fader (no clamp, scalar and automation variants alike). | `src/core/Mixer.cpp:2628` (`addMultipliedByBuffer`) and `:2633` (`addMultiplied`). |
| 3 | The master's own fader range reaches 2.0 (+6 dB), so unity is not the intended top of the master. | `src/core/Mixer.cpp:402` (`m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent)`, the class channel 0 is built from). |
| 4 | Reaching full scale sets the latched clip light, the designed response to the sweep's condition. It is channel-agnostic, so it covers the master. | `src/core/MixerStrip.cpp:341` (`if (peakL * volume >= 1.f \|\| peakR * volume >= 1.f) { channel.m_clipped.store(true, ...); }`). |
| 5 | The clip light and held peak are readable and clearable on the agent surface. | `src/core/ControlCommandsMixerStrip.cpp:383` (`clear_clips`: "Clear every channel's latched clip light and held pre-fader peak"). |
| 6 | The one clamp in the chain is at format conversion: `AudioEngine::clip` saturates to ±1.0. | `include/AudioEngine.h:427-437`; used at `src/core/audio/AudioDevice.cpp:202`, `:217`, `src/core/audio/AudioFileWave.cpp:76`, `:282`, `src/core/audio/AudioSndio.cpp:151`, `src/core/ExportNoiseShaper.cpp:60`. So no sample ever wraps on the device or in an export. |
| 7 | A float pipeline that keeps values past 0 dBFS, with no limiter, is documented product behaviour. | `src/core/ControlCommandsSampleEdit.cpp:168`, `docs/KNOWN-LIMITATIONS.md:2529`. |
| 8 | MIDI take recording is a silent tap, so it cannot raise the master by itself. `processInEvent` hands the external event to `m_midiTakeCapture.capture(event)` and then continues down the normal live-note path unchanged. `capture()` only pushes a `MidiTakeEvent` onto a queue and returns; it never starts a note or touches an audio buffer. | `src/tracks/InstrumentTrack.cpp:563`; `src/core/MidiTakeCapture.cpp:72-84`. |
| 9 | The committed master reference render itself runs far above full scale (max 4.811, 10876 of 16384 samples with magnitude > 1.0), i.e. the product's own reference contains overs. | Measured this session: `python3 -I` over `tests/reference/mixer-ab-render.raw` printed `16384 4.811051368713379 -4.789392471313477 10876`. |

Conclusion: the sweep saw a phrase of ordinary live instrument notes (a default TripleOscillator summing
several simultaneous voices) pass 1.0 on the float master (1.179 is +1.4 dBFS). The product reports that over
(held pre-fader peak, clip light) and saturates it once at the output. The sweep's "expected: at or under
0 dBFS" is a request for an automatic master limiter. A limiter is a product design change (attack/release,
latency reporting, bit-exact rendering of existing projects), not the repair of a defect. Adding a clamp or
limiter at `AudioEngine.cpp:1192` would also change what every existing project renders and exports, and
would disagree with the clamp-at-conversion contract of item 6.

Not verified (said plainly): I did not re-run the UX sweep or the on-screen-keyboard scenario. The sweep's
`perf.jsonl` (`.../m0-train-61/chunk-07/perf.jsonl`) carries no peak field (keys: `t, use, rss_mb, threads, cpu,
ping_s, playing, busy, engine_cpu, late`), so I could not decode where 1.179 came from; the number is the
sweep's own measurement. Nothing in the take path (item 8) can add audio, so the rise is the live notes'
ordinary summing, and no recording-specific cause was found.

## 2. Test matrix (procedure step 3)

| Path | What governs it | State |
|---|---|---|
| Normal path (mix at or below full scale) | master gain multiply, `AudioEngine.cpp:1192` | unchanged |
| Failure path (mix over full scale) | clip light latch `MixerStrip.cpp:341`; clear by `mixer.clear_clips` | unchanged; pinned by `MixerStripTest::theMetersAndTheClipLight` (PASS below) |
| Exhaustion path | none: no bounded resource involved, no limit added | not applicable |
| Reconfiguration path | fader moves, master automation (`Mixer.cpp:2628` vs `:2633`) | unchanged, both stay unclamped and consistent |
| Take recording path | `InstrumentTrack.cpp:563` tap, `MidiTakeCapture.cpp:72-84` | unchanged; `MidiTakeMenuTest` PASS below |
| Audio-thread constraints | `renderStageMix` / `masterMix` are render-thread code | no product line changed: nothing new allocates, locks, waits or logs |
| Platform build | no product change | no new Qt API, no header touched |

No regression test is added, because a FALSE-POSITIVE has no fix to revert (the red/green pair of step 4b
does not apply). The contract is pinned by the existing `MixerStripTest::theMetersAndTheClipLight`.

## 3. Commands run, with exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-turn-on-midi-take-recording-for--3b4bd1c257a9.r1/logs/` (`LOGS`). Worktree: `WT`. Run by the Haiku assistant; I read the logs and the exit codes it reported.

| Step | Command | Exit |
|---|---|---|
| Build | `cmake --build build --target MixerStripTest -j4 > LOGS/build-MixerStripTest.log 2>&1` | 0 (`Built target MixerStripTest`) |
| Test, from `build/tests` | `ctest -R '^MixerStripTest$' --output-on-failure -V > LOGS/test-MixerStripTest.log 2>&1` | 0 (`Totals: 26 passed, 0 failed, 0 skipped`; `PASS : MixerStripTest::theMetersAndTheClipLight()`) |
| Build | `cmake --build build --target MidiTakeMenuTest -j4 > LOGS/build-MidiTakeMenuTest.log 2>&1` | 0 |
| Test, from `build/tests` | `ctest -R '^MidiTakeMenuTest$' --output-on-failure -V > LOGS/test-MidiTakeMenuTest.log 2>&1` | 0 (`Totals: 3 passed, 0 failed, 0 skipped`) |
| Build | `cmake --build build --target MixerAbRegressionTest -j4 > LOGS/build-MixerAbRegressionTest.log 2>&1` | 0 |
| Test, from `build/tests` | `ctest -R '^MixerAbRegressionTest$' --output-on-failure -V > LOGS/test-MixerAbRegressionTest.log 2>&1` | 0, but see below: it ran in "bootstrap capture" mode (reference path not found from `build/tests`) so it proves nothing about the reference |
| Test, from the worktree root | `./build/tests/MixerAbRegressionTest > LOGS/test-abreg-fromroot.log 2>&1` | **1**: `renderIsByteIdenticalToReference` FAILED (render sha256 `90a14b28...`, reference sha256 `19846573...`) |

Product code changed by this cluster: none.

## Self-check

- **Regression test fails without the fix and passes with it?** There is no fix (FALSE-POSITIVE), so there is no red/green pair. The behaviour the finding names (a master over is reported, not clamped) is pinned by the existing `MixerStripTest::theMetersAndTheClipLight`, run here, exit 0.
- **Deterministic?** I added no test. The cited existing test feeds fixed sample values through `mixerstrip::updateMeters`, with no clock, sleep or thread.
- **Fix at the cause, siblings checked?** No fix. I walked the path and its siblings: engine stage (`AudioEngine.cpp:1190-1192`), master mixdown both variants (`Mixer.cpp:2628`, `:2633`), meter and clip light (`MixerStrip.cpp:341`), the single clamp and every converter that shares it (item 6), and the take-capture tap (item 8).
- **No collateral damage?** Nothing was changed. A new master limiter would change every project's render and export, and would conflict with `AudioEngine::clip` as the single clamp point.
- **Not-real verdict cites code/contract?** Yes, items 1-9 above with file:line.
- **Realtime/undo/commands?** No product line touched; no control command added; no undo path involved.
- **Honest caveat:** `MixerAbRegressionTest` fails from the worktree root (exit 1) and runs in bootstrap mode under `ctest`, so I do not claim the master render is byte-identical to the committed reference. The claim I rely on is only that the committed reference file itself contains samples above 1.0 (item 9). The mismatch is pre-existing and was reported by the sibling cluster gui-1201 as well.
- **Same finding class elsewhere:** the sibling clusters gui-1129, gui-1201 (two worktrees) and gui-1202 reached FALSE-POSITIVE for the same "no master ceiling" expectation (`docs/qwen-fixes-2026-10/cluster-gui-1129-...md`, `cluster-gui-1201-...md`).

Delegation: Haiku built and ran MixerStripTest, MidiTakeMenuTest and MixerAbRegressionTest and reported exit codes (I re-read the logs and re-ran the AB test from the worktree root myself). I did the code reading, the verdict and this report.

## Other findings

- `MixerAbRegressionTest::renderIsByteIdenticalToReference` fails when run from the worktree root (exit 1) and silently runs in bootstrap mode under `ctest` from `build/tests`, because the reference path is relative. Not touched here.
- The sweep's `perf.jsonl` has no master-peak field, so a master-over finding cannot be traced to a number from the evidence folder.
