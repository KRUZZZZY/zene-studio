FALSE-POSITIVE

# Cluster gui-1202 — Overlapping bar-one kicks exceed unity in the float mix

**Verdict: FALSE-POSITIVE.** Two kick clips overlapping at bar 1 are summed by the master, and the master is a
float bus that is deliberately not clamped. An over-unity mix is *reported* (held pre-fader peak, latched clip
light) and clamped once, at hardware/file sample-format conversion. The sweep's 1.548 peak is the stacked mix
of the two clips, as Luna's own note said. The same contract was already ruled on in
`docs/qwen-fixes-2026-10/cluster-gui-1129-session-draw-notes-in-the-piano-roll-cli-34b5e30a245f.md`.

## Evidence (all re-read this session; line numbers are current on this branch)

| Fact | Where |
|---|---|
| Master mix is `addMultiplied` / `addMultipliedByBuffer` with the master fader, no clamp or limiter | `src/core/Mixer.cpp:2628` (fader buffer) and `:2633` (fader value) |
| Track buffers are summed into the target channel the same way, unclamped | `src/core/Mixer.cpp:969-994` |
| The master's own volume range reaches 2.0 (+6 dB), so the product intends it to run past unity | `src/core/Mixer.cpp:402` (`m_volumeModel(1.f, 0.f, 2.f, 0.001f, _parent)`) |
| Passing unity sets the latched clip light - the designed response to this condition, channel-agnostic | `src/core/MixerStrip.cpp:342` |
| The light is clearable via `mixer.clear_clips` | `src/core/ControlCommandsMixerStrip.cpp:322` |
| The committed master reference render is itself over full scale and must stay byte-identical | `tests/src/core/MixerAbRegressionTest.cpp:210-212` |

I measured the reference: `tests/reference/mixer-ab-render.raw` (65536 bytes of float) has a peak of
**4.811051368713379** (+13.6 dBFS) (python `struct.unpack`, EXIT=0). A master clamp, which is what the
finding's expectation ("the master stays at or under 0 dBFS") would need, would change the output of that
reference and of every existing project. That is a product decision (an automatic master limiter: attack/release,
latency, bit-exact render), not a defect repair. The opt-in ceiling lives in the offline mastering chain
(`docs/AUTO-MASTERING.md`, `src/core/MasteringChain.cpp`).

The repro in the finding confirms the cause: the new kick is added on a second row at the same position as an
existing kick, so two clips legitimately play together; "remove or offset the existing clip for a single-kick
check" gives a single-kick mix. Nothing in the drop path duplicates audio. No product code was changed, so no
regression test was added.

## Commands run

```
cmake --build build --target MixerAbRegressionTest -j4 > logs/build-1.log 2>&1      EXIT=0
(build/tests) ctest -R MixerAbRegression --output-on-failure > logs/test-1.log 2>&1 EXIT=0
   -> "100% tests passed out of 1", MixerAbRegressionTest Passed 0.79 sec
python3 -I (struct.unpack of tests/reference/mixer-ab-render.raw; max abs)          EXIT=0, 4.811051368713379
```

## Self-check

- Regression test red/green: not applicable - FALSE-POSITIVE, no product change. The existing contract test `MixerAbRegressionTest` passes (EXIT=0).
- Determinism: no new test; the existing test compares a rendered buffer to a committed reference (no timing).
- Fix at the cause / siblings: nothing changed; every master/track sum site is unclamped by design (`Mixer.cpp:969-994`, `:2628`, `:2633`).
- Collateral damage: none, nothing changed. Adding a master clamp would break the byte-identical reference (peak 4.811) and existing projects.
- Contract evidence: `src/core/Mixer.cpp:402` (master volume up to 2.0), `src/core/MixerStrip.cpp:342` (clip light), `tests/src/core/MixerAbRegressionTest.cpp:212`.

No product change; the verdict rests on code-references plus a measured reference render. I did not drive the
GUI sweep itself (not reproduced under the sweep's load); the claim is about the mixer contract, which the
frozen reference and the passing test pin.

Delegation: Haiku built MixerAbRegressionTest and ran its ctest (both EXIT=0, which I confirmed from the log tail); I did the code reading, the reference measurement, and wrote this report.
