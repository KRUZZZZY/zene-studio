FALSE-POSITIVE

# Cluster gui-1202-session-enable-the-loudness-meter-on-a-m-6df5d524a1d5 — enabling the loudness meter does not (and must not) change the master level

Finding (Luna patrol, gui-1202, `src/core/Mixer.cpp:2573`, sweep m0-train-59):

> Enabling the loudness meter does not prevent master clipping
> expected: while "Open a mixer channel menu, choose the loudness meter option, and play the project."
> runs: the master stays at or under 0 dBFS
> observed: the master's held pre-fader peak rose above 0 dBFS (> 1.0) … from None to 3.106, or its clip light came on
> root cause (Luna): the master mix applies the fader gain to the accumulated float signal with no ceiling or
> limiter; the loudness meter measures but does not reduce.

## Verdict: FALSE-POSITIVE

The finding's own root cause describes intended behaviour. A loudness meter is an observer; the product has no
master limiter, and the sweep's expectation ("the meter keeps the master under 0 dBFS") asks for a feature
(a master ceiling) that does not exist, would change the audio of every existing project, and would contradict the
meter's registered passivity proof. The use itself ("a-loudness-meter-channel") was recorded by the same sweep as
PASS: the header readout went from `- / -` to numeric values during playback.

Line numbers have moved: `Mixer.cpp:2573` is now a comment inside the muted-channel branch of `Mixer::masterMix`
(a sidechain-tap note, unrelated). The master fader code Luna describes is `Mixer.cpp:2620-2634`.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | The master fader is a plain gain stage, in float, by design | `src/core/Mixer.cpp:2620-2634` | `addMultipliedByBuffer(... volBuf ...)` / `addMultiplied(_buf, m_buffer, v, fpp)`; the same code runs whether or not the meter is armed and nothing in it reads the tap |
| E2 | `meter.arm` only toggles the tap | `src/core/ControlCommandsMeter.cpp:184-202` | `handleArm()` resolves the tap and calls `tap->setEnabled(requested)`; no gain, model or DSP |
| E3 | The menu entry the sweep drove is that command | `src/gui/shell/ShellCommandMenus.cpp:462` | `choices(menu, "Loudness Meter", "meter.arm", "enabled", {})` |
| E4 | The tap is fed after the mix and the master gain, read-only | `src/core/AudioEngine.cpp:1190-1208` | `masterMix(...)`, `MixHelpers::multiply(..., m_masterGain, ...)`, then `m_masterLoudness->feed(...)`; the comment says "PASSIVE … read only, in place, with no copy" |
| E5 | `feed()` takes the frames `const` and its sample-peak loop only reads | `src/core/MasterLoudnessTap.cpp:125`, `:134-144` | "no allocation, no lock and no write to the samples"; the peak is measured **even while the meter is disarmed** (Q050-100), so the held peak the sweep saw does not depend on arming |
| E6 | The class contract is "a meter and nothing else" | `include/MasterLoudnessTap.h:43-65` | "This class is that observation point and nothing else … only READS the frames … the bytes that reach the device … are the bytes that were measured, unchanged" |
| E7 | The registered proof of that contract | `tests/src/core/MeterTapTest.cpp:382-397` | `feedingAnArmedTapDoesNotChangeOneByte` hashes the buffer before/after an armed feed. Making the meter limit would require weakening it |
| E8 | The feature is metering | `docs/FEATURE-LIST-0.3.0.md:181` | row 24 "LUFS / loudness metering" |
| E9 | The engine's actual bound on level is at the output, not the mix | `src/core/audio/AudioDevice.cpp:202`, `src/core/audio/AudioFileWave.cpp:76` | `AudioEngine::clip(...)` in the S16 conversions; the float master legitimately carries > 1.0 until then |
| E10 | The peak is the same with the meter off — measured this session | `logs/probe-1-run.log`, source `logs/probe-1-source.cpp` | the finding's 3.106 peak (96000-frame stereo sine) through a **disarmed** tap: `samplePeak=3.106000 blocksFed=0`, buffer hash before = after (`fabdb0740554d3ab`); through an **armed** tap: `samplePeak=3.106000 blocksFed=188`, hash before = after (`fabdb0740554d3ab`). Arming neither raised nor lowered the level and wrote no byte |
| E11 | The project's master is hot irrespective of the meter | sweep `…/m0-train-59/chunk-03/final.md` (read this session) | the earlier use `a-loudness-report-export` (a render, no live meter) reported "true peak 9.86 dBTP", i.e. the same project exceeds 0 dBFS with the meter not involved |

The sweep's `perf.jsonl` (847 rows) carries only `rss_mb`, `cpu`, `late`, `playing` and similar fields, no peak field,
so the 3.106 figure itself was not independently re-read; I reproduced the number's relationship to the tap instead (E10).
The meter's own warning path (true peak, WARN verdict in loudness reports) is how a hot master is reported.

## Why it cannot be implemented as a fix

1. Holding the master at or under 0 dBFS needs a write to the master samples, which E6/E7 forbid and the registered
   test exists to catch; satisfying the sweep would mean weakening `feedingAnArmedTapDoesNotChangeOneByte`.
2. A master ceiling would change the rendered audio of every existing project (collateral damage) and is a new
   feature, not row 24's metering. The sibling cluster gui-1201 (same finding, different cited file) reached the
   same verdict: `docs/qwen-fixes-2026-10/cluster-gui-1201-session-enable-the-loudness-meter-on-a-m-e7d694fc07a6.md`.
3. A meter that hid an overload would be the worse defect.

## Test matrix

| Case | Result |
|---|---|
| Normal path | armed and disarmed tap fed the 3.106 peak: same reported peak, buffer bit-identical (E10) |
| Failure / exhaustion / reconfiguration | n/a, no product code changed; arming/disarming is covered by the registered `MeterTapTest` (not re-run this session) |
| Audio-thread constraints | unchanged, no product code touched |
| Platforms | n/a |

## Commands and EXIT codes

| Command | EXIT | Log |
|---|---|---|
| `/usr/bin/c++ -std=c++20 -O2 -DNDEBUG -DLMMS_STATIC_DEFINE -DLMMS_TESTING -I<wt>/build/src -I<wt>/build -I<wt>/build/include -I<wt> -I<wt>/include logs/probe-1-source.cpp src/core/MasterLoudnessTap.cpp src/core/LufsMeter.cpp -o <scratch>/probe` | 0 | `logs/probe-1-build.log` |
| `<scratch>/probe` | 0 | `logs/probe-1-run.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `logs/gates-1.log` — all 8 rows PASS, `RESULT: PASS` |

The probe is a throwaway outside the repository; the scratch binary was deleted.

## Product change: none

This report is the only file in the commit. No regression test was added: it would have to assert that the meter
must limit, which the registered proof forbids. `git apply -R` step 4b was not run (no product diff).

## Self-check

| ASK item | Answer with evidence |
|---|---|
| The regression test FAILS with your product change reverted and PASSES with it (exit codes). | Not applicable: verdict is FALSE-POSITIVE and no product code changed, so there is no red/green pair and no `fix.patch`. The demonstration is `logs/probe-1-run.log` (EXIT=0): the finding's 3.106 peak through a disarmed and an armed tap gives the same peak and an unchanged buffer hash. A regression test would have to assert that the meter limits, which `tests/src/core/MeterTapTest.cpp:382-397` forbids. |
| The test is deterministic: no wall-clock timing, sleeps or races. | No test added. The probe uses a fixed generated signal and FNV-1a hashes; nothing depends on time or thread order. |
| The fix is at the cause and complete: every caller and sibling checked and consistent. | No code changed. For the verdict: `feed()` has one caller (`src/core/AudioEngine.cpp:1208`), `setEnabled()` is reached from `src/core/ControlCommandsMeter.cpp:196`; neither touches gain. The master gain stage is `src/core/Mixer.cpp:2620-2634` plus `AudioEngine.cpp:1192` and is independent of the meter. |
| No collateral damage: old projects and saved data load as before; no limit or check added. | No product code, limit or check was added, so loading and saved data cannot change. The only tree change is this report. |
| ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or intended contract. | `include/MasterLoudnessTap.h:43-65` (meter only; bytes unchanged), `src/core/MasterLoudnessTap.cpp:125,134-144` (const frames, peak measured even disarmed), `src/core/ControlCommandsMeter.cpp:184-202` (arm only toggles the tap), `src/core/AudioEngine.cpp:1190-1208`, `src/core/Mixer.cpp:2620-2634`, registered proof `tests/src/core/MeterTapTest.cpp:382-397`, `docs/FEATURE-LIST-0.3.0.md:181`. Run under the finding's own number: E10. |

## Other findings

1. The float master can exceed 0 dBFS and the only hard bounds are the S16 device conversion and the export writers (E9).
   A master limiter / true-peak ceiling would be a feature request, not a bug in the meter.

Delegation: Haiku compiled and ran the probe (`probe-1-source.cpp`) and reported both exit codes; I verified the run log myself. Everything else (reading, verdict, report) was done by me.
