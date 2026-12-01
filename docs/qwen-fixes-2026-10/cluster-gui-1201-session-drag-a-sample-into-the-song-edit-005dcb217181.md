FALSE-POSITIVE

# Cluster gui-1201 — "Overlapping full-level kicks exceed 0 dBFS" (drag a sample into the Song Editor)

Finding file:line (historical): `src/core/MixerStrip.cpp:341`. Worktree
`kads-gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181`, branch
`bugs/qwen-gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181`.

## Verdict: FALSE-POSITIVE — the recorded 1.548 is exactly two copies of the sweep's own kick, summed

The action the sweep took (drag `kick.wav` onto an empty row at bar 1 while a kick already sat at bar 1)
adds **one** clip, at unity gain, next to an existing one, and the master bus is a float bus that sums
them. The sweep's own fixture makes the number reproducible to three decimals:

```
fixtures/kick.wav          22050 frames, mono, 16-bit, 44100 Hz
peak                       0.773895   (-2.23 dBFS)
two coherent copies        1.547791   -> the sweep's recorded 1.548
```

Nothing doubles the clip, nothing skips a gain stage and nothing drops a clamp: two identical
−2.23 dBFS samples playing at the same position on two lanes is +3.79 dBFS of ordinary summing. The
"expected: the master stays at or under 0 dBFS" in the finding is a request for an automatic master
limiter — a product change — and `src/core/MixerStrip.cpp:341` only *reports* the over, which is what it
is there to do.

## 1. What the code does, verified in this tree

| # | Fact | Evidence |
|---|---|---|
| 1 | The drag adds exactly one clip, where it was dropped. Both drag routes end in the same command. | `src/gui/ArrangerFileDrop.cpp:120` (`clip.import_file`) and `src/gui/tracks/SampleTrackView.cpp:237-243` (the browser's `samplefile` drag, same call); `src/core/ControlReversibilityTableDevices.cpp:186`: "it adds one clip (and, with no track named, the track)". |
| 2 | The GUI test for that route asserts the clip count is 1 and the clip sits at the drop tick. | `tests/src/gui/ArrangerFileDropTest.cpp:251-266`, `:259` `QCOMPARE(m_sample->numOfClips(), 1)`, `:262` `QCOMPARE(clip->startPosition().getTicks(), 4 * Bar)`. Ran here: EXIT=0 (§4, `test-3`). |
| 3 | `clip.import_file` places one clip at the asked position; it is one undo step. | `tests/src/core/ClipImportFileTest.cpp:261-269`; `ControlReversibilityTableDevices.cpp:186` (`RC::TrueInverse`). |
| 4 | The master mix applies the master fader and nothing else: no clamp, no limiter. | `src/core/Mixer.cpp:2557` (`faderBuffer`), `:2564` (`addMultipliedByBuffer`), `:2568-2569` (`faderValue` then `addMultiplied`). The automation sibling at `:2564` is equally unclamped, so an automated master renders like a static one. |
| 5 | The master fader's own range deliberately reaches +6 dB, so the master is meant to be able to run past unity. | `src/core/Mixer.cpp:390` — `m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent)` in `MixerChannel`, the class the master (channel 0) is built from. |
| 6 | The engine's output stage adds only the master gain. | `src/core/AudioEngine.cpp:1190-1192` — `mixer->masterMix(...)` then `MixHelpers::multiply(..., m_masterGain, ...)`. |
| 7 | "Held pre-fader peak" is a documented meter reading, not a ceiling violation. | `include/Mixer.h:154-163`: "the meters beyond the post-fader peak … pre-fader peak (held), RMS after the fader, a latched clip light"; raised at `src/core/MixerStrip.cpp:334-335`. |
| 8 | Passing full scale latches the clip light — the designed response to the sweep's condition. | `src/core/MixerStrip.cpp:341`; `tests/src/core/MixerStripTest.cpp:190-201` (`theMetersAndTheClipLight`: 0.9 × 2 sets `clipped`, `mixer.strip_get` reports it, `mixer.clear_clips` clears it). |
| 9 | The clip state is readable and clearable on the agent surface, and the GUI shows it on every strip. | `src/core/ControlCommandsMixerStrip.cpp:268-271` (`pre_peak_left/right`, `clipped`), `:317-327` (`mixer.clear_clips`); `src/gui/MixerChannelView.cpp:221-229` ("the meter line — gain reduction, and a clip light a click clears"). |
| 10 | The one clamp in the chain is at conversion to the hardware format, after which nothing can wrap. | `include/AudioEngine.h:427-438` (`clip()` saturates to ±1.0); `src/core/audio/AudioDevice.cpp:202` and `:217` (`AudioEngine::clip(...) * OUTPUT_SAMPLE_MULTIPLIER`). |
| 11 | Every sibling converter shares that single clamp point. | `src/core/audio/AudioFileWave.cpp:76`, `:282`; `src/core/audio/AudioSndio.cpp:151`; `src/core/audio/OssSampleConversion.h:30`; `src/core/ExportNoiseShaper.cpp:60`. |
| 12 | A float pipeline that keeps values past 0 dBFS, with no limiter, is documented product behaviour. | `docs/KNOWN-LIMITATIONS.md:2529-2530` ("range gain multiplies the selected frames and applies **no limiter** (the float pipeline keeps values past 0 dBFS)"). |
| 13 | The ceiling the finding wants exists, where it belongs: an **opt-in, offline** mastering chain (limiter at the ceiling, then a measured true-peak trim). | `docs/AUTO-MASTERING.md:62-70`; `src/core/MasteringChain.cpp`. Its threading table (`docs/AUTO-MASTERING.md:74-78`) says the audio callback is untouched by it. |

## 2. The decisive measurements (this session)

**The sweep's own input.** `ux-sweep/fixtures/kick.wav`, measured with `wave`/`struct`:

```
frames=22050 ch=1 sw=2 sr=44100
peak=0.773895 (-2.23 dBFS)
two coherent copies sum to 1.547791
```

1.547791 is the finding's "rose above 0 dBFS … from 0 to 1.548". The finding's own observation is the
sum of the clip the drag added and the clip already at bar 1 — not a gain defect and not a missing clamp.

**What the master renders in this build.** The AB graph's master mix, dumped by
`MixerAbRegressionTest` (`LMMS_AB_RENDER_OUT`, §4 `test-8`), is 16384 interleaved floats:

```
current render (exit 0):  max=2.864632  min=-2.889597  over_full_scale=55.2%   sha256 90a14b28…
committed reference:      max=4.811051  min=-4.789392  over_full_scale=66.4%   sha256 19846573…
```

Two thirds of the committed master reference is above full scale, and today's build renders 55 % of its
frames above it. A clamp or limiter on `Mixer.cpp:2569` — the change the finding asks for — rewrites what
every project renders and what that render is compared against.

I did **not** read a peak out of the sweep's `perf.jsonl`: its lines carry
`t, use, rss_mb, threads, cpu, ping_s, playing, busy, engine_cpu, late` and no level field. The 1.548
number is the finding's; the arithmetic above reproduces it from the sweep's own fixture.

## 3. Test matrix (procedure step 3)

| Path | What governs it | State after this cluster |
|---|---|---|
| Normal path (one clip at unity, under full scale) | sample clip → track → mixer fader → master fader (`Mixer.cpp:2568-2569`) | unchanged, no product line touched |
| Failure path (two full-scale copies at one position) | float sum reaches 1.548; `MixerStrip.cpp:341` latches `clipped`; `mixer.strip_get` reports the held pre-fader peak; `mixer.clear_clips` clears it (`ControlCommandsMixerStrip.cpp:317-327`) | unchanged; `MixerStripTest::theMetersAndTheClipLight` PASS (`test-4`, EXIT=0) |
| Exhaustion path | none: no bounded resource is involved and no limit is added (mixer channels are an unbounded vector; the master has no ceiling to exhaust) | not applicable, nothing added |
| Reconfiguration path | the scalar master fader (`Mixer.cpp:2568-2569`) and the automation buffer (`:2564`); the master fader's 0..2 range (`:390`) | both unclamped and consistent; unchanged |
| Audio-thread constraints | `Mixer::masterMix`, `MixerStrip.cpp:updateMeters` are render-thread code | no product line changed, so nothing new allocates, locks, waits or logs |
| Supported-platform build (Qt 5.15/6, MSVC, macOS) | no product change | no new Qt API, no header touched, no extra rebuild obligation |

The regression target and its dependencies exist and were built here (`MixerStripTest`,
`MixerAbRegressionTest`, `ArrangerFileDropTest`, §4 `test-0`). There is no product change to pin with a
new test: both halves of the contract are already pinned by `MixerStripTest::theMetersAndTheClipLight`
(the over is reported and cleared) and `ArrangerFileDropTest::anAudioFileDroppedOnASampleLaneBecomes-
ASampleClipAndSurvivesItsDeletion` (a drop adds exactly one clip).

## 4. Commands run, with exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181`;
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181.r1/logs`.

| Step | Exact command | Exit |
|---|---|---|
| Build the three pins | `cd WT && cmake --build build --target MixerStripTest MixerAbRegressionTest ArrangerFileDropTest -j4 > LOGS/build-1-contract-tests.log 2>&1; echo EXIT=$? >> LOGS/build-1-contract-tests.log` | **0** (`build-1-contract-tests.log`, `[100%] Built target ArrangerFileDropTest`, `EXIT=0`) |
| Run it | `cd WT/build/tests && ctest -R '^MixerStripTest$' --output-on-failure > LOGS/test-1-mixerstrip.log 2>&1; echo EXIT=$? >> LOGS/test-1-mixerstrip.log` | **0** — `1/1 Test #291: MixerStripTest ... Passed` |
| Run it | `cd WT/build/tests && ctest -R '^MixerAbRegressionTest$' --output-on-failure > LOGS/test-2-abregression.log 2>&1; echo EXIT=$? >> LOGS/test-2-abregression.log` | **0** — 1/1 passed, but in **bootstrap mode** (see §5 item 2 and Other findings 2) |
| Run it | `cd WT/build/tests && ctest -R '^ArrangerFileDropTest$' --output-on-failure > LOGS/test-3-arrangerdrop.log 2>&1; echo EXIT=$? >> LOGS/test-3-arrangerdrop.log` | **0** — `1/1 Test #529: ArrangerFileDropTest ... Passed` |
| The clip-light case by name | `cd WT/build/tests && ZENE_CONTROL_CHECK_RESULTS=1 ./MixerStripTest theMetersAndTheClipLight > LOGS/test-4-cliplight-case.log 2>&1; echo EXIT=$? >> LOGS/test-4-cliplight-case.log` | **0** — `PASS : MixerStripTest::theMetersAndTheClipLight()`, `Totals: 3 passed, 0 failed, 0 skipped` |
| The AB test verbosely (what ctest actually runs) | `cd WT/build/tests && ctest -R '^MixerAbRegressionTest$' -V > LOGS/test-6-abcaselog-verbose.log 2>&1; echo EXIT=$? >> LOGS/test-6-abcaselog-verbose.log` | **0** — and line 22: `AB_EVIDENCE reference MISSING at tests/reference/mixer-ab-render.raw (bootstrap capture)` |
| The AB test with the reference reachable (worktree root) | `cd WT && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen build/tests/MixerAbRegressionTest renderIsByteIdenticalToReference > LOGS/test-7-abcaselog-from-root.log 2>&1; echo EXIT=$? >> LOGS/test-7-abcaselog-from-root.log` | **1** — `FAIL! … 'first == expected' returned FALSE (render is NOT byte-identical to the committed reference)`; pre-existing, see Other findings 2 |
| Dump this build's master render and measure it | `cd WT/build/tests && ZENE_CONTROL_CHECK_RESULTS=1 LMMS_AB_RENDER_OUT=LOGS/ab-render-current.raw ./MixerAbRegressionTest renderIsByteIdenticalToReference > LOGS/test-8-abrender-dump.log 2>&1; echo EXIT=$? >> LOGS/test-8-abrender-dump.log`, then the `struct.unpack` measurement quoted in §2 | **0** — `Totals: 3 passed`; render `max=2.864632 … over_full_scale=55.2%` |
| Fixture measurement | the `wave`/`struct` block in §2, run in the shell | **0** — `peak=0.773895`, `two coherent copies sum to 1.547791` |
| Reference measurement | the `struct.unpack` block in §2 over `tests/reference/mixer-ab-render.raw` | **0** — `max=4.811051 min=-4.789392 over=66%` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1-baseline.log 2>&1; echo EXIT=$? >> LOGS/gate-1-baseline.log` | **0** — `RESULT: PASS`, all eight rows PASS |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT gui-1201-session-drag-a-sample-into-the-song-edit-005dcb217181 > LOGS/submit-check-2.log 2>&1; echo EXIT=$? >> LOGS/submit-check-2.log` | **0** — five PASS rows (`commits on the branch`, `working tree clean`, `report …`, `tests added or changed - claim-only closure`, `gates`), `RESULT: PASS - submit` |

Product code changed by this cluster: **none**. The only added file is this report; there is therefore no
red/green pair to show, which `submit_check.py` accepts explicitly for a FALSE-POSITIVE ("claim-only
closure").

What I did **not** do: I did not re-run the UX sweep or drive the GUI myself, and I did not decode a
peak from the sweep's `perf.jsonl` (it has no level field). The mechanism is proven from the code, the
sweep's own fixture and the render this build produces.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** No
  product change exists: the verdict is FALSE-POSITIVE, so this is a claim-only closure, which
  `submit_check.py` accepts for that verdict. The behaviour the finding names is already pinned by two
  deterministic tests I ran: `MixerStripTest::theMetersAndTheClipLight` (`test-4`, EXIT=0 — an over sets
  `clipped`, `mixer.strip_get` reports it, `mixer.clear_clips` clears it) and
  `ArrangerFileDropTest::anAudioFileDroppedOnASampleLaneBecomesASampleClipAndSurvivesItsDeletion`
  (`test-3`, EXIT=0 — `numOfClips() == 1` at the drop tick).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** Yes. `theMetersAndTheClipLight`
  feeds fixed sample values (0.5, −0.9) straight into `mixerstrip::updateMeters` and reads atomics; the
  drop test builds a fixed graph and drives one synthetic `QDropEvent`; the AB render is a fixed
  256-frame period driven synchronously with the device thread stopped
  (`tests/src/core/MixerAbRegressionTest.cpp:150-158`). No sleeps, no timers, no threads of their own. I
  added no test, so no new seam was needed.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
  There is no fix. For completeness I walked the whole path and its siblings: the scalar master fader
  (`Mixer.cpp:2568-2569`) and the automation fader (`:2564`) are consistent; the engine stage
  (`AudioEngine.cpp:1190-1192`) adds only the master gain; the single clamp is at conversion
  (`AudioEngine.h:427-438`, `AudioDevice.cpp:202`/`:217`) and is shared by every other converter
  (`AudioFileWave.cpp:76`/`:282`, `AudioSndio.cpp:151`, `OssSampleConversion.h:30`,
  `ExportNoiseShaper.cpp:60`); the over is reported channel-agnostically (`MixerStrip.cpp:341`) and
  exposed on the agent surface (`ControlCommandsMixerStrip.cpp:268-271`, `:317-327`). Both drag routes
  into a sample lane (`ArrangerFileDrop.cpp:120`, `SampleTrackView.cpp:237-243`) end in one
  `clip.import_file` call. Clamping `Mixer.cpp:2569` alone would make the master disagree with every
  conversion downstream and with the committed reference.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers."** Nothing was changed, so loading, saving and rendering are
  untouched. The evidence that the requested limit *would* be collateral damage is §2: the committed
  master reference holds 66 % of its samples above full scale (max 4.811051) and today's build renders
  55.2 % above it (max 2.864632) — a master limiter would rewrite both.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
  that shows it."** §1 items 1-13 and §2: `src/core/MixerStrip.cpp:341` (the over is *reported*),
  `src/core/Mixer.cpp:2557-2569` (the master mix is the fader and nothing else), `src/core/Mixer.cpp:390`
  (the master fader reaches +6 dB), `include/Mixer.h:154-163` (held pre-fader peak + latched clip light
  are documented readings), `src/core/AudioEngine.cpp:1190-1192` with `include/AudioEngine.h:427-438`
  and `src/core/audio/AudioDevice.cpp:202`/`:217` (the one clamp, at conversion),
  `docs/KNOWN-LIMITATIONS.md:2529-2530` (no limiter on the float pipeline),
  `docs/AUTO-MASTERING.md:62-70` (the opt-in ceiling), and the sweep's own fixture arithmetic in §2.

## Other findings

- **The sweep's "clipping" heuristic cannot hold for a float mixer at unity.** It requires the master to
  stay at or under 0 dBFS during ordinary use, which no unclamped summing bus can promise once two
  full-scale clips overlap. If the owner wants a default that keeps new users out of clipping, that is a
  design decision — a lower default import gain, a default master trim, or an opt-in master limiter with
  its latency reported — not a defect at `MixerStrip.cpp:341`. I did not change any of it.
- **`MixerAbRegressionTest` does not compare the reference when run through ctest from `build/tests`.**
  `MIXER_AB_REFERENCE_FILE` defaults to the relative `tests/reference/mixer-ab-render.raw`
  (`tests/src/core/MixerAbRegressionTest.cpp:10671-10672`), so with the test's working directory
  `build/tests` the file is missing and the test takes its bootstrap path:
  `AB_EVIDENCE reference MISSING … (bootstrap capture)` and a QWARN instead of a failure
  (`test-6`, EXIT=0). Run from the worktree root, where the reference *is* found, the committed
  reference and this build's render are not byte-identical (`test-7`, EXIT=1, sha256
  `19846573…` vs `90a14b28…`) — a pre-existing staleness on this branch, unrelated to this cluster. I
  fixed neither the working directory nor the reference: both are outside this bug and re-anchoring a
  reference is not mine to do.
- **Consequence for the sister report** `docs/qwen-fixes-2026-10/cluster-gui-1129-session-draw-notes-in-
  the-piano-roll-cli-34b5e30a245f.md:38`: it cites `MixerAbRegressionTest` as passing byte-exact against
  the committed reference. In this tree that test only ran in bootstrap mode from `build/tests`; its
  conclusion (an unclamped master by design) is unaffected, but the citation should be re-checked before
  it is relied on.
