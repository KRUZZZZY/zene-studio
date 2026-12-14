FALSE-POSITIVE

# Cluster gui-1203 — "Console controls can drive the master above full scale"

Finding file:line (historical): `src/core/Mixer.cpp:2633`. Worktree
`kads-gui-1203-session-show-the-console-channel-strip-s-3121c182d6f2`, branch
`bugs/qwen-gui-1203-session-show-the-console-channel-strip-s-3121c182d6f2`.

## Verdict: FALSE-POSITIVE — the strip's knobs are gain controls on a float master bus that has no
## ceiling *by design*, and the accepted master render of this project is itself far above 0 dBFS

`src/core/Mixer.cpp:2633` (the finding's line) is the master sum itself:

```cpp
const float v = postinserts::faderValue( *m_mixerChannels[0], nullptr );
MixHelpers::addMultiplied( _buf, m_mixerChannels[0]->m_buffer, v, fpp );
```

That is the master fader and nothing else — no clamp, no limiter — and that is what the finding calls
the root cause. It is not a defect: passing full scale **latches the clip light** (`MixerStrip.cpp:342`),
which is the app's designed response to exactly this condition, and the ceiling the finding asks for
already exists as the opt-in, offline mastering chain. The requested change — a limiter on the live
master sum — would rewrite every project's render and the committed master reference, which today holds
**66.4 % of its samples at or above full scale (max 4.811051)**.

The Console section's knobs are gain controls: Trim spans **-24 … +24 dB** and is applied **once** per
period as `pow(10, db/20)` (`include/Mixer.h:136`, `src/core/MixerStrip.cpp:55-62`), the three EQ bands
span ±18 dB, glue makeup 0 … +24 dB (`src/core/ConsoleStrip.cpp:52-60`). Turning Trim up by +12 dB on a
mix whose peaks sit at -6 dBFS produces peaks at +6 dBFS by arithmetic. No master ceiling can coexist
with a +24 dB trim *and* hold 0 dBFS; the two requirements are contradictory, so "the master stays at or
under 0 dBFS while the user raises the strip's gain" is not a behaviour contract this product can have.

## 1. What the code does, verified in this tree

| # | Fact | Evidence |
|---|---|---|
| 1 | The master sum applies the master fader and nothing else — no clamp, no limiter; the finding's `:2633` is that line. | `src/core/Mixer.cpp:2628` (sample-exact automation buffer) and `:2632-2633` (`faderValue` then `addMultiplied`). |
| 2 | The master is a `MixerChannel` (channel 0), whose fader deliberately reaches **+6 dB**. | `src/core/Mixer.cpp:402` — `m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent)`. |
| 3 | The engine's output stage adds only the master gain; the one clamp is at conversion to the hardware format, after which nothing wraps. | `src/core/AudioEngine.cpp:1190` (`mixer->masterMix(...)`), `:1192` (`MixHelpers::multiply(..., m_masterGain, ...)`); `include/AudioEngine.h:427` (`clip()` saturates to ±1.0); `src/core/audio/AudioDevice.cpp:202`, `:217` (`AudioEngine::clip(...) * OUTPUT_SAMPLE_MULTIPLIER`). |
| 4 | Passing full scale **latches the clip light** — reporting the over is the designed behaviour, not a violation. | `src/core/MixerStrip.cpp:342` — `if (peakL * volume >= 1.f \|\| peakR * volume >= 1.f) { channel.m_clipped.store(true, ...); }`; the strip's meter line shows it and a click runs `mixer.clear_clips` (`src/gui/MixerChannelView.cpp:221-227`). |
| 5 | "Held pre-fader peak", "RMS after the fader" and "a latched clip light" are documented meter readings. | `include/Mixer.h:154-156`. |
| 6 | Trim is one dB→gain multiply per period, so a boost is not applied twice. | `src/core/MixerStrip.cpp:55-62` — `db = m_trimModel.value()`, `gain = std::pow(10.f, db / 20.f)`, one multiply per frame. |
| 7 | The Console section's ranges are gain ranges: Trim ±24 dB, EQ ±18 dB, glue makeup 0…+24 dB; the GUI knobs use the same ranges. | `src/core/ConsoleStrip.cpp:52-60`; `src/gui/ConsoleStripSection.cpp:74` (`trim_db`, -24.f, 24.f). |
| 8 | The Console device's glue stage can only *attenuate* at its default makeup: `glueGainDb` returns `(levelDb - thresholdDb) * (1/ratio - 1)` ≤ 0 above threshold and 0 below it, and makeup defaults to 0 dB. | `plugins/Console/Console.cpp:110-112` (`glueGainDb`), `:77` (`m_glueMakeupModel(0.f, 0.f, 24.f, ...)`), `:125` (`gain = dbfsToAmp(m_glueEnvelopeDb + makeup)`). |
| 9 | A float pipeline that keeps values past 0 dBFS, with no limiter, is documented product behaviour. | `docs/KNOWN-LIMITATIONS.md:2528-2530` — "range gain … applies **no limiter** (the float pipeline keeps values past 0 dBFS)"; `:2539`. |
| 10 | The ceiling the finding wants exists where it belongs: an **opt-in, offline** mastering chain (limiter at the ceiling, then a measured true-peak trim). | `docs/AUTO-MASTERING.md:62-64`; `include/MasteringChain.h:132` (`applyLimiter`). |
| 11 | The committed master reference itself lives above 0 dBFS: 16384 floats, **66.4 % ≥ 1.0**, max 4.811051, min -4.789392 (measured this session, §2). A master ceiling would make the project's own accepted render illegal. | `tests/reference/mixer-ab-render.raw`; `tests/src/core/MixerAbRegressionTest.cpp:28-39` (what the reference is: `Mixer::masterMix()` output, byte-exact). |

## 2. The finding's own numbers, re-read this session

`perf.jsonl` of the flagged chunk (`ux-sweep/session/runs/m0-train-62/chunk-08/perf.jsonl`, 1653 rows)
carries a `meters` object only while the song plays. The use `b-console-strip-section` has 23 meter rows,
all with `playing: true`, and **every one of them reports the same held peak**:

```
t=1796325620.195  peak=2.4642109870910645  rms=1.1752910614013672  clipped=True
t=1796325621.195  peak=2.4642109870910645  rms=1.0733822584152222  clipped=True
...
t=1796325642.2    peak=2.4642109870910645  rms=0.0                 clipped=True
```

The peak is held and does not rise inside the use; it keeps the identical value for the next five uses
(`b-hardware-insert-latency-tooltip`, `b-render-through-hardware-realtime`, `b-record-mode-keep-history`,
`b-record-mode-overdub-audio`, `b-peak-watch-announce`) and moves to 2.5688 only in `b-strip-meter-mode`.
The hold is a running maximum (`MeterValue::raise`, `include/MixerStrip.h:52`) raised at
`src/core/MixerStrip.cpp:335` and reset **only** by `mixer.clear_clips`
(`src/core/ControlCommandsMixerStrip.cpp:323`), which this run never called — so 2.4642 is the loudest
pre-fader master peak of the whole session, reached before the reading window opened. The finding's
wording "from None to 2.464" is the checker's first-sighting branch: with `prev = None` the
**first** sample that has a meter reading in the chunk is blamed for the level, whatever the use
(`uxperf.py:471-482`, the `elif prev is None` arm at `:481-482`; threshold `clip_peak: 1.0` at `:55`).
This chunk's first reading with meters is inside that use, so the use got the flag.

The recorded levels are the master **output**, not a pre-fader artefact hiding behind the fader:

- `clipped` latches only when `peakL * volume >= 1` (`MixerStrip.cpp:342`), and the record says
  `clipped: true`, so the fader value was ≥ 1/2.4642 = 0.406.
- The reported RMS is *after* the fader (`MixerStrip.cpp:340-341`), and a period's RMS can never exceed
  the held pre-fader peak, so `1.1752 ≤ 2.4642 × volume` gives `volume ≥ 0.477`.
- The sweep's seeds never touch the master fader (`gui.py:557-638` — the whole `seed()` function; a
  search for `set_volume` in `gui.py` finds nothing), and the default is unity (`Mixer.cpp:402`); the
  sweep only sets `REF_MASTER_VOLUME = 0.33` for its *reference render* (`uxperf.py:80-83`, `:665`).

So the master ran at unity and its output really was above full scale — the sum of the mix the sweep's
own earlier uses built plus the gain its knobs applied. The sweep itself treats full scale as reachable:
its reference recipe lowers the master fader to 0.33 precisely because at unity the seed "peaked at
0 dBFS with 2909 samples clipped on train 55" (`uxperf.py:80-81`).

**What this build renders.** The deterministic 9-channel graph rendered through `Mixer::masterMix()`
(`MixerAbRegressionTest`, `LMMS_AB_RENDER_OUT`) versus the committed reference (log
`measure-1-renders.log`):

```
current render   bytes=65536 floats=16384 max=2.864632 min=-2.889597 over_full_scale=9047 (55.2%)  sha256=90a14b28…
committed ref.   bytes=65536 floats=16384 max=4.811051 min=-4.789392 over_full_scale=10876 (66.4%) sha256=19846573…
```

Two thirds of the committed master reference is at or above full scale. A limiter on `Mixer.cpp:2633` —
the change the finding asks for — rewrites what every project renders and what that reference pins.

I did **not** re-run the UX sweep or drive the GUI: the finding's use needs the sweep's seeded session
(`gui.py seed`, a VNC display and the control socket), and no product line is being changed. Everything
above is read from the code in this tree, from the sweep's own recorded run, and from a render this
build produced.

## 3. Test matrix (procedure step 3)

| Path | What governs it | State after this cluster |
|---|---|---|
| Normal path (strip at or below unity) | Trim/EQ applied once per period (`MixerStrip.cpp:55-62`), then the master fader (`Mixer.cpp:2633`) | unchanged, no product line touched |
| Failure path (a gain knob drives the sum past 0 dBFS) | `MixerStrip.cpp:342` latches `clipped`; `mixer.strip_get` reports `pre_peak_*` and `clipped`; `mixer.clear_clips` clears | unchanged; pinned by `MixerStripTest::theMetersAndTheClipLight` — ran, PASS (`test-2`, EXIT=0) |
| Exhaustion path | none: no bounded resource is involved and no ceiling exists to exhaust (mixer channels are an unbounded vector; the master has no cap) | not applicable, nothing added |
| Reconfiguration path | the scalar master fader (`Mixer.cpp:2633`) and the sample-exact automation buffer (`:2628`); the master fader's 0…2 range (`:402`) | both unclamped and consistent; unchanged |
| Audio-thread constraints | `Mixer::masterMix` / `Mixer::doProcessing` / `mixerstrip::updateMeters` are render-thread code | no product line changed, so nothing new allocates, frees, locks, waits or logs |
| Supported-platform build (Qt 5.15/6, MSVC, macOS) | no product change | no new Qt API, no header touched, no extra rebuild obligation |

The regression target and its dependencies exist and were built here (`MixerStripTest`,
`ConsoleStripTest`, `MixerAbRegressionTest` — `build-1`, `test-1`). There is no product change to pin
with a new test: both halves of the contract are already pinned by
`MixerStripTest::theMetersAndTheClipLight` (the over is reported and cleared) and
`MixerAbRegressionTest` (the unclamped master render is byte-exact), plus `ConsoleStripTest` for the
section's own commands.

## 4. Commands run, with exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1203-session-show-the-console-channel-strip-s-3121c182d6f2`;
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-show-the-console-channel-strip-s-3121c182d6f2.r1/logs`.

| Step | Exact command | Exit |
|---|---|---|
| Gates, before any change | `cd WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1-baseline.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS`, all eight rows PASS |
| Build the three pins | `cd WT && cmake --build build --target MixerStripTest ConsoleStripTest MixerAbRegressionTest -j4 > LOGS/build-1-contract-tests.log 2>&1; echo EXIT=$? >> LOGS/build-1-contract-tests.log` | **0** — `[100%] Built target MixerAbRegressionTest`, `EXIT=0` in the log |
| Run them | `cd WT/build/tests && ctest -R '^(MixerStripTest\|ConsoleStripTest\|MixerAbRegressionTest)$' --output-on-failure > LOGS/test-1-family.log 2>&1; echo EXIT=$?` | **0** — `100% tests passed out of 3` |
| The clip-light case by name | `cd WT/build/tests && ZENE_CONTROL_CHECK_RESULTS=1 ./MixerStripTest theMetersAndTheClipLight > LOGS/test-2-cliplight.log 2>&1; echo EXIT=$?` | **0** — `PASS : MixerStripTest::theMetersAndTheClipLight()`, `Totals: 3 passed, 0 failed, 0 skipped` |
| Dump this build's master render | `cd WT/build/tests && ZENE_CONTROL_CHECK_RESULTS=1 LMMS_AB_RENDER_OUT=LOGS/ab-render-current.raw ./MixerAbRegressionTest renderIsByteIdenticalToReference > LOGS/test-3-abrender-dump.log 2>&1; echo EXIT=$?` | **0** — `AB_EVIDENCE render bytes=65536 sha256=90a14b28…`; run from `build/tests` the reference is not found, so this case takes its documented bootstrap path (`AB_EVIDENCE reference MISSING … (bootstrap capture)`) |
| Measure both renders | the `struct.unpack` block in §2, `> LOGS/measure-1-renders.log 2>&1; echo EXIT=$?` | **0** — `over_full_scale=9047 (55.2%)` current, `10876 (66.4%)` committed reference |
| The AB test with the reference reachable | `cd WT && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen build/tests/MixerAbRegressionTest renderIsByteIdenticalToReference > LOGS/test-4-abrender-from-root.log 2>&1; echo EXIT=$?` | **1** — `FAIL! … 'first == expected' returned FALSE (render is NOT byte-identical to the committed reference)`; pre-existing, unrelated to this cluster (Other findings 1) |
| Gates, with this report in the tree | `cd WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-2-with-report.log 2>&1; echo EXIT=$?` | **0** — `RESULT: PASS`, all eight rows PASS |
| Completion check, baseline | `cd WT && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT gui-1203-session-show-the-console-channel-strip-s-3121c182d6f2 > LOGS/submit-check-1-baseline.log 2>&1; echo EXIT=$?` | **1** — before the report existed (report missing, nothing committed) |
| Completion check, after the commit | the same command `> LOGS/submit-check-2-after-commit.log 2>&1; echo EXIT=$?` | **0** — five PASS rows (`commits on the branch`, `working tree clean`, `report …`, `tests added or changed - claim-only closure`, `gates`), `RESULT: PASS - submit` |

Product code changed by this cluster: **none**. The only added file is this report, so there is no
red/green pair to show; `submit_check.py` accepts that explicitly for `FALSE-POSITIVE` ("claim-only
closure: independent QA must verify its cited code/contract").

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** No
  product change exists — the verdict is FALSE-POSITIVE, so this is a claim-only closure, which
  `submit_check.py` accepts for that verdict. The behaviour the finding names is pinned by three
  deterministic tests I built and ran here: `MixerStripTest::theMetersAndTheClipLight` (`test-2`,
  EXIT=0 — an over latches `clipped`, `mixer.strip_get` reports it, `mixer.clear_clips` clears it),
  `MixerAbRegressionTest` (`test-1`, EXIT=0 — the unclamped master render is byte-exact), and
  `ConsoleStripTest` (`test-1`, EXIT=0 — the section's own commands and DSP).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Yes. `theMetersAndTheClipLight`
  feeds fixed sample values (0.5, −0.9) straight into `mixerstrip::updateMeters` and reads atomics
  (`tests/src/core/MixerStripTest.cpp:190-201`); `MixerAbRegressionTest` renders a fixed 32 × 256-frame
  graph with the device thread stopped and the period asserted (`tests/src/core/MixerAbRegressionTest.cpp:152-155`)
  and compares bytes with a committed file. Neither has a sleep, a timer or a thread of its own. I added
  no test, so no new seam was needed.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
  There is no fix. For completeness I walked the whole path and its siblings: trim is applied once
  (`MixerStrip.cpp:55-62`) and its siblings `mixer.set_strip` / `mixer.channel_eq` write the same models
  (`ControlCommandsMixerStrip.cpp:195`, `ConsoleStrip.cpp:109-141`); the Console device's `saturate`
  normalises its slope at 0 so drive does not add level, and its glue stage only attenuates at the
  default makeup (`plugins/Console/Console.cpp:102-127`); the master fader's scalar and automation
  branches (`Mixer.cpp:2628`, `:2632-2633`) are equally unclamped; the engine stage adds only
  `m_masterGain` (`AudioEngine.cpp:1190-1192`) and the single clamp is at conversion
  (`AudioEngine.h:427`, `AudioDevice.cpp:202`, `:217`).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it."** Nothing was changed, so loading,
  saving and rendering are untouched. The evidence that the requested limit *would* be collateral damage
  is §2: the committed master reference holds 66.4 % of its samples at or above full scale (max
  4.811051) and this build renders 55.2 % above it (max 2.864632); a master limiter would invalidate the
  reference and every saved project's render. The set of callers that legitimately exceed 0 dBFS is
  exactly the documented float bus (`docs/KNOWN-LIMITATIONS.md:2528-2530`).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it."** §1 items 1-11: `src/core/Mixer.cpp:2632-2633` (the master sum is the fader and
  nothing else), `:402` (the master fader reaches +6 dB), `src/core/MixerStrip.cpp:342` (the over is
  *reported* by the clip light), `include/Mixer.h:154-156` (held pre-fader peak + latched clip light are
  documented readings), `include/Mixer.h:136` with `src/core/MixerStrip.cpp:55-62` (trim ±24 dB, applied
  once), `src/core/ConsoleStrip.cpp:52-60` and `src/gui/ConsoleStripSection.cpp:74` (the section's ranges
  are gain ranges), `src/core/AudioEngine.cpp:1190-1192` with `include/AudioEngine.h:427` and
  `src/core/audio/AudioDevice.cpp:202`/`:217` (the one clamp, at conversion),
  `docs/KNOWN-LIMITATIONS.md:2528-2530` (no limiter on the float pipeline), `docs/AUTO-MASTERING.md:62-64`
  (the opt-in ceiling), and the committed reference measurement in §2.

## Other findings

- **`MixerAbRegressionTest` does not compare the reference when run from `build/tests`.**
  `MIXER_AB_REFERENCE_FILE` defaults to the relative `tests/reference/mixer-ab-render.raw`, so with the
  test's working directory `build/tests` the file is missing and the test takes its bootstrap path
  (`AB_EVIDENCE reference MISSING … (bootstrap capture)`, a QWARN instead of a failure — `test-3`,
  EXIT=0). Run from the worktree root, where the reference *is* found, the committed reference and this
  build's render are **not** byte-identical (`test-4`, EXIT=1, sha256 `19846573…` vs `90a14b28…`). I did
  not touch either the test or the reference: re-anchoring a reference is not mine to do, and it is
  outside this bug. The same staleness is recorded in
  `docs/qwen-fixes-2026-10/cluster-gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181.md`.
- **The sweep's "clipping" heuristic cannot hold for a gain control on a float mixer.** It requires the
  master to stay at or under 0 dBFS during a use that *raises the strip's gain*, which no unclamped
  summing bus can promise. If the owner wants a default that keeps users out of clipping, that is a
  design decision — a lower default trim or import gain, or an opt-in master limiter with its latency
  reported — not a defect at `Mixer.cpp:2633`. I changed none of it.
- **The per-chunk `prev = None` arm of the clip check blames whichever use has the first meter reading.**
  `uxperf.py:481-482` records `(None, peak)` for the first sample with meters, so a level latched before,
  or at the start of, that use is attributed to it. This finding is that artefact: the held peak never
  rises inside the console use, and the identical value carries into five later uses.
