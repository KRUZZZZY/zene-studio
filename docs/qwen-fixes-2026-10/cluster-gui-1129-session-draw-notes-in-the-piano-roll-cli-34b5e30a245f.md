FALSE-POSITIVE

# Cluster gui-1129 — Piano Roll playback exceeds the master full-scale ceiling

**Verdict: FALSE-POSITIVE.** `src/core/Mixer.cpp:2569` does what the finding says it does — the master's
summed signal reaches the output with no clamp and no limiter — and that is the intended contract, not a
defect. The master is a float bus: an over is *reported* (a held pre-fader peak and a latched clip
light) and clamped exactly once, at the conversion to the hardware sample format. The product's own
frozen master reference render peaks at **4.811 (+13.6 dBFS)** and `MixerAbRegressionTest` asserts the
render stays **byte-identical** to it, so the clamp the finding asks for would change the output of every
existing project.

## 1. What the finding claims, and what the code actually does

| # | Fact | Evidence (this tree) |
|---|---|---|
| 1 | The master mixdown applies the master fader and nothing else: no clamp, no limiter, no limiter hook. | `src/core/Mixer.cpp:2568-2569` (`faderValue` then `MixHelpers::addMultiplied`); the automation sibling at `:2564` (`addMultipliedByBuffer`) is equally unclamped — both must stay that way for a project with master automation to render like one without. |
| 2 | The master's own volume range deliberately reaches **2.0 (+6 dB)**, so the product intends the master to be able to run past unity. | `src/core/Mixer.cpp:390` — `m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent)` in `MixerChannel`'s constructor, which is the class the master (channel 0) is built from. |
| 3 | "Held pre-fader peak" is a documented meter reading, not a ceiling violation. | `include/Mixer.h:154-156`: "the meters beyond the post-fader peak … pre-fader peak (held), RMS after the fader, a latched clip light". Computed at `src/core/Mixer.cpp:1029-1031` (`std::max` hold over the pre-fader buffer). |
| 4 | Passing full scale **sets the latched clip light** — the designed response to the sweep's condition. | `src/core/MixerStrip.cpp:341`: `if (peakL * volume >= 1.f \|\| peakR * volume >= 1.f) { channel.m_clipped.store(true, …); }`. Channel-agnostic: it runs for the master exactly as for a track strip. |
| 5 | The clip state is readable and clearable through the agent surface. | `src/core/ControlCommandsMixerStrip.cpp:271` (`"clipped"`), `:319-323` (`mixer.clear_clips`). |
| 6 | The GUI shows that clip light on every strip, master included, and a click clears it. | `src/gui/MixerChannelView.cpp:220-230` ("the meter line — gain reduction, and a clip light a click clears"). |
| 7 | The engine's output stage keeps the float mix as mixed; it adds only the master gain. | `src/core/AudioEngine.cpp:1189-1192` — `mixer->masterMix(...)` then `MixHelpers::multiply(..., m_masterGain, ...)`. |
| 8 | The one clamp in the chain is at hardware conversion, after which nothing can wrap. | `include/AudioEngine.h:427-437` (`clip()` saturates to ±1.0); `src/core/audio/AudioDevice.cpp:202` and `:217` (`AudioEngine::clip(...) * OUTPUT_SAMPLE_MULTIPLIER`). |
| 9 | Every sibling converter shares that single clamp point. | `src/core/audio/AudioFileWave.cpp:76`, `:282`; `src/core/audio/AudioSndio.cpp:151`; `src/core/audio/OssSampleConversion.h:30`; `src/core/ExportNoiseShaper.cpp:60`. |
| 10 | A float pipeline that keeps values past 0 dBFS is documented product behaviour. | `src/core/ControlCommandsSampleEdit.cpp:168` ("No limiter is applied (the float pipeline keeps values past 0 dBFS)"); `docs/KNOWN-LIMITATIONS.md:2488`. |
| 11 | The ceiling the finding wants exists, where it belongs: an **opt-in, offline** mastering chain (limiter at the ceiling, then a measured true-peak trim). | `docs/AUTO-MASTERING.md:62-70`; chain files `include/MasteringChain.h`, `src/core/MasteringChain.cpp`. Its async ack is a by-design contract (`AGENTS.md` "Verified facts"). |

So the sweep observed two things, and both are the product working: the pre-fader peak meter rose past
1.0 (item 1, 3), and/or the clip light came on (item 4). The finding's "expected: the master stays at or
under 0 dBFS" is a request for an automatic master limiter — a product change with its own design
questions (attack/release, latency reporting, bit-exact rendering) — not the repair of a defect.

## 2. The decisive artifact: the committed master reference runs above full scale

`tests/src/core/MixerAbRegressionTest.cpp:203-212` reads `tests/reference/mixer-ab-render.raw` and
`QVERIFY2(first == expected, "render is NOT byte-identical to the committed reference")`. Measuring that
frozen reference (64 KiB of interleaved `float`, produced by `Mixer::masterMix`, `:283`):

```
$ python3 - <<'EOF'
import struct
data = open('tests/reference/mixer-ab-render.raw','rb').read()
vals = struct.unpack('<%df' % (len(data)//4), data)
print('floats=%d max=%.6f min=%.6f samples_over_full_scale=%d' % (len(vals), max(vals), min(vals), sum(1 for v in vals if abs(v) > 1.0)))
EOF
floats=16384 max=4.811051 min=-4.789392 samples_over_full_scale=10876
```

Two thirds of the committed master render's samples are above full scale, up to +13.6 dBFS, and the test
pins them byte-for-byte. A clamp or limiter on this path — the exact change the finding asks for — turns
`MixerAbRegressionTest` red and, more importantly, rewrites what every existing project renders.

## 3. Test matrix (procedure step 3)

| Path | What governs it | State after this cluster |
|---|---|---|
| Normal path (mix at or below full scale) | master fader multiply, `Mixer.cpp:2568-2569` | unchanged; `MixerAbRegressionTest` (byte-exact master render) PASS, `MixerStripTest` PASS |
| Failure path (mix over full scale) | `MixerStrip.cpp:341` latches `m_clipped`; `mixer.strip_get` reports `clipped`; `mixer.clear_clips` clears | unchanged; `MixerStripTest::theMetersAndTheClipLight` PASS (0.9 × 2 = 1.8 → clipped, then cleared) |
| Exhaustion path | none: no bounded resource is involved, no limit is added (mixer channels are an unbounded vector; no master ceiling exists to exhaust) | not applicable, nothing added |
| Reconfiguration path | fader moves and master automation (`Mixer.cpp:2564` automation buffer vs `:2569` scalar) | unchanged; both remain unclamped and consistent |
| Audio-thread constraints | `Mixer::masterMix` / `AudioEngine::renderStageMix` are render-thread code | no product line changed, so nothing new allocates, locks, waits or logs |
| Supported-platform build (Qt 5.15 / 6, MSVC, macOS) | no product change | no new Qt API, no platform-specific code, no header touched → no extra rebuild obligation |

The regression target exists and is already built in this tree (`MixerAbRegressionTest`, `MixerStripTest`).
There is no product change to pin with a new test: the two halves of the contract are already pinned by
`MixerAbRegressionTest` (unclamped master output, byte-exact) and
`MixerStripTest::theMetersAndTheClipLight` (the clip light reports an over). Both were run here — see §4.

## 4. Commands run, with exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-draw-notes-in-the-piano-roll-cli-34b5e30a245f.r1/logs/`
(`LOGS`). Worktree: `WT`.

| Step | Exact command | Exit |
|---|---|---|
| Gates, before any change | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1-baseline.log 2>&1; echo EXIT=$? >> LOGS/gate-1-baseline.log` | **0** — `RESULT: PASS`, all eight rows PASS (`gate-1-baseline.log`) |
| Build the contract pin | `cmake --build WT/build --target MixerStripTest -j4 > LOGS/build-1-mixerstrip.log 2>&1; echo EXIT=$? >> LOGS/build-1-mixerstrip.log` | **0** (`[100%] Built target MixerStripTest`) |
| Run it from `build/tests` | `ctest -R '^MixerStripTest$' --output-on-failure -V > LOGS/test-1-mixerstrip.log 2>&1; echo EXIT=$? >> LOGS/test-1-mixerstrip.log` | **0** — `Totals: 26 passed, 0 failed, 0 skipped, 0 blacklisted`; `PASS : MixerStripTest::theMetersAndTheClipLight()` |
| Build the byte-exact master pin | `cmake --build WT/build --target MixerAbRegressionTest -j4 > LOGS/build-2-abregression.log 2>&1; echo EXIT=$? >> LOGS/build-2-abregression.log` | **0** (`[100%] Built target MixerAbRegressionTest`) |
| Run it from `build/tests` | `ctest -R '^MixerAbRegressionTest$' --output-on-failure -V > LOGS/test-2-abregression.log 2>&1; echo EXIT=$? >> LOGS/test-2-abregression.log` | **0** — `Totals: 3 passed, 0 failed, 0 skipped`; the committed master reference matched byte-for-byte |
| Reference measurement | the `python3` block in §2, run in `WT` | **0** — `max=4.811051 … samples_over_full_scale=10876` |
| Gates, with the report in the tree | `python3 …/feature_check.py WT > LOGS/gate-2-final.log 2>&1; echo EXIT=$? >> LOGS/gate-2-final.log` | **0** — `RESULT: PASS` (`gate-2-final.log`) |
| Gates, final tree | `python3 …/feature_check.py WT > LOGS/gate-3-final.log 2>&1; echo EXIT=$? >> LOGS/gate-3-final.log` | **0** — `RESULT: PASS`, all eight rows PASS (`gate-3-final.log`) |
| Completion check | `python3 …/submit_check.py WT gui-1129-session-draw-notes-in-the-piano-roll-cli-34b5e30a245f > LOGS/submit-check-2.log 2>&1; echo EXIT=$? >> LOGS/submit-check-2.log` | **0** — five PASS rows, `RESULT: PASS - submit` |

Product code changed by this cluster: **none**. `git diff --stat <base>..HEAD` lists this report
(`docs/…`) and nothing else; restricted to `-- src include plugins tests` the diff is empty. There is
therefore no red/green pair to show: a FALSE-POSITIVE has no fix to revert.

What I did **not** do: I did not re-run the UX sweep or the Piano Roll scenario, and I could not decode the
perf sample that produced 0.812 → 1.095 from `perf.jsonl` (its lines carry no peak field). The mechanism is
proven from the code and the committed reference above; the sweep's exact number is Luna's measurement, not
mine. The rise itself is ordinary summing: +2.6 dB from 0.812 is about one more note added to the same bus.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it."** There is no
  product change: the verdict is FALSE-POSITIVE, so this is a claim-only closure (`submit_check.py`'s
  "tests added or changed" row accepts it explicitly). The behaviour the finding names is pinned by two
  existing tests that I ran: `MixerAbRegressionTest` (master render, byte-exact against a reference that
  peaks at 4.811) and `MixerStripTest::theMetersAndTheClipLight` (an over latches `clipped`, and
  `mixer.clear_clips` clears it) — `test-1-mixerstrip.log` (exit 0), `test-2-abregression.log` (exit 0).
- **"The test is deterministic."** Yes: `MixerAbRegressionTest` compares bytes against a committed file
  and `theMetersAndTheClipLight` feeds fixed sample values (0.5, -0.9) through `mixerstrip::updateMeters`;
  neither has a sleep, a wall clock, a thread or a race. I added no test, so no new seam was needed.
- **"The fix is at the cause and complete: every caller and sibling checked."** There is no fix. For
  completeness I walked the whole path and its siblings: the scalar fader (`Mixer.cpp:2569`) and the
  automation fader (`:2564`) are consistent; the engine stage (`AudioEngine.cpp:1189-1192`) adds only the
  master gain; the single clamp is at conversion (`AudioEngine.h:427-437`, `AudioDevice.cpp:202`/`:217`),
  shared by every other converter (`AudioFileWave.cpp:76`/`:282`, `AudioSndio.cpp:151`,
  `OssSampleConversion.h:30`, `ExportNoiseShaper.cpp:60`); the over is reported channel-agnostically
  (`MixerStrip.cpp:341`) and exposed on the agent surface (`ControlCommandsMixerStrip.cpp:271`, `:319-323`).
  Clamping at `Mixer.cpp:2569` alone would make the master disagree with every conversion downstream and
  with the committed reference.
- **"No collateral damage: old projects and saved data load as before, and any limit added does not hit
  other callers."** Nothing was changed, so loading and rendering are untouched. The evidence that the
  proposed limit *would* be collateral damage is §2: the frozen master reference already contains 10876 of
  16384 samples above full scale, and `MixerAbRegressionTest` requires them byte-for-byte.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it."** §1 items 1-11 and §2: `src/core/Mixer.cpp:2568-2569` (no clamp by design),
  `src/core/Mixer.cpp:390` (the master fader reaches +6 dB), `include/Mixer.h:154-156` (held pre-fader peak
  + latched clip light are the documented readings), `src/core/MixerStrip.cpp:341` (the over sets the clip
  light), `include/AudioEngine.h:427-437` with `src/core/audio/AudioDevice.cpp:202`/`:217` (the one clamp,
  at conversion), `docs/AUTO-MASTERING.md:62-70` (the opt-in ceiling), and the committed reference
  `tests/reference/mixer-ab-render.raw` with `tests/src/core/MixerAbRegressionTest.cpp:203-212`.
- **Realtime / undo / commands.** No product line changed: nothing on the audio thread, no undo step, no
  control command and no `ControlCommandsSnapshot` movement. The report is the only added file.
- **Registration and gates.** No source file added or changed, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` need no entry (the fork-sources gate scans `src/`, `include/`,
  `plugins/`, `tests/`, `tools/`, `modules/` — not `docs/`). `feature_check.py` is `RESULT: PASS`, exit 0.

## Other findings

- The UX sweep's "clipping" heuristic (master peak must stay at or under 0 dBFS during ordinary playback)
  cannot hold for any float-summing mixer at unity with several notes. If the team wants a *default* that
  keeps new users out of clipping, that is a design decision — lower default instrument gain, a default
  master trim, or an opt-in master limiter with its latency reported — not a bug fix at `Mixer.cpp:2569`.
  I did not change any of it.
- `docs/qwen-fixes-2026-10/` has 2164 reports and 166 of them are listed in `tests/fork-sources.txt`; the
  convention is inconsistent, but the gate does not scan `docs/`, so this report follows the majority and
  adds no list entry.
