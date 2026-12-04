FALSE-POSITIVE

# gui-1203: VU mode keeps vertical bars instead of drawing a needle

The observed behaviour is accurate (VU mode feeds the strip's level bars; the meter line reads `VU x.x`), but it is the
documented contract, not a defect. No product code was changed.

## Evidence (intended contract)

- `src/gui/MixerViewOptions.cpp:449-455`: the VU branch of `feedMeter` is written as "The needle as the bars: a steady
  sine shows its peak level, so 0 VU sits at the reference's dBFS." It feeds `m_vuLeft/m_vuRight` (the damped VU
  reading) into the fader's bar peaks on purpose.
- `docs/050-features/Q050-108.md:21`: "the strip's bars follow its own mode (VU needle, momentary loudness as a level)
  and its meter line reads "VU x.x" or "S x.x LUFS TP y.y"". "VU needle" names the 300 ms ballistics
  (`docs/050-features/Q050-108.md:13`, `docs/METER-SURFACE.md:164-165`: "vu gives a 300 ms VU needle against
  `meter.set_reference`"), not a drawn pointer. `Q050-108.md:46` states "The bars still fall by the view's fall-off".
- `tests/src/gui/MixerStripFeaturesTest.cpp:299-339` (`theStripMenuSetsThatStripsMeterMode`) pins this contract: after
  Strip > Meter Mode > VU, a steady -18 dBFS sine settles the bar at -18 dB (line 328) and the meter line reads "VU 0.0"
  (line 330); after LUFS the line contains "LUFS" (line 338). It passes on this branch (below).
- No needle renderer exists anywhere in the tree (a search for "needle" finds only the VU ballistics in
  `src/core/StripMeters.cpp:87-96` and docs); drawing one would be a new feature (a new paint mode in `Fader`), not a
  fix, and the documents above list no such feature.
- The LUFS `-inf` reading in the finding was taken after playback stopped; momentary/short-term loudness decay to -inf
  with no input (`MixerViewOptions.cpp:460-461`), and Luna's own note says this is not a failure. The repro in the
  finding already says to keep playback running.

## Commands run

- `cmake --build build --target MixerStripFeaturesTest -j4 > logs/build-1.log 2>&1` : EXIT=0
- `cd build/tests && ctest -R MixerStripFeaturesTest --output-on-failure > logs/test-1.log 2>&1` : EXIT=0
  (`Test #531: MixerStripFeaturesTest ... Passed`, 100% tests passed out of 1; I read the tail of the log myself.)

No regression test was added: nothing was fixed. No `src/gui` change, so no screenshot is required.

## Other findings

- If product wants a drawn VU needle (an analogue-style pointer in the strip), that is a feature request: a new
  needle paint mode in `Fader::paintEvent` (`src/gui/widgets/Fader.cpp:624`), plus an update to
  `Q050-108.md`, `METER-SURFACE.md` and the test above. The sweep's expectation text ("strip bars change to a VU
  needle") reads that way, so the sweep script and the docs disagree on what "needle" means.

## Self-check

- Regression test fails without / passes with the fix: not applicable, no fix (FALSE-POSITIVE). The existing
  `MixerStripFeaturesTest` passes unchanged (EXIT=0, test-1.log).
- Deterministic: nothing new added; the existing test feeds a fixed synthetic sine block through `mixerstrip::updateMeters`
  and calls `feedMeter` directly, with no sleeps or timers.
- Cause and siblings: no change made. The sibling modes (LUFS, RMS, pre-fader) in `feedMeter` use the same bar path by design
  (`MixerViewOptions.cpp:456-464`).
- Collateral damage: none, no product or saved-data change.
- Verdict evidence: `MixerViewOptions.cpp:449-455`, `docs/050-features/Q050-108.md:21`, `docs/METER-SURFACE.md:164-165`,
  `tests/src/gui/MixerStripFeaturesTest.cpp:299-339`; see Evidence above.

Delegation: Haiku built `MixerStripFeaturesTest` and ran it under ctest (build-1.log, test-1.log); I read the log tails to
confirm exit codes and the pass. The search, the decision and this report were mine.
