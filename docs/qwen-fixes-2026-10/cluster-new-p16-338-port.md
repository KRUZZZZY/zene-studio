FIXED

Verdict: **FIXED** — out-of-range interpolation factors in
`ColorHelper::interpolateInRgb` could extrapolate the alpha channel
outside `[0,1]` (and NaN factors made every channel NaN), so
`QColor::fromRgbF` returned an invalid color. The factor is now clamped
inside the helper.

## File and line evidence

- `include/ColorHelper.h:56` (before the fix, `:50`) — forwarded `t`
  unchecked into `std::lerp` per channel, then `QColor::fromRgbF(...)`
  at `:56`. The two callers pass the absolute envelope/LFO amount:
  `src/gui/instrument/EnvelopeGraph.cpp:212` and
  `src/gui/instrument/LfoGraph.cpp:148`.
- Qt 6.12 docs, `QColor::fromRgbF`: "The alpha value must be in the
  range 0.0-1.0. If any of the other values are outside the range of
  0.0-1.0 the color model will be set as ExtendedRgb." Measured on the
  system Qt 6.12 with a standalone snippet: finite RGB overshoot is
  kept as ExtendedRgb and reads back clamped (e.g. `t=-0.5` reads back
  as the start color), but alpha overshoot (`t=2`, alpha 255→0 gives
  `-1.0`) and any NaN/infinite factor yield `isValid()==false`,
  `#000000`.
- Why a NaN factor is reachable: the amount models are `[-1, 1]`
  (`src/core/EnvelopeAndLfoParameters.cpp:120` and `:127`), and
  `AutomatableModel::setValue` clamps through `fittedValue()`
  (`src/core/AutomatableModel.cpp:639`), which uses `std::clamp` — every
  comparison against NaN is false, so a NaN value is stored as given
  (documented in `tests/src/core/RemoteFeedbackRangeTest.cpp:103` and
  `src/gui/widgets/LcdFloatSpinBox.cpp:148`). Finite overshoot is also
  reachable directly at the helper's public API boundary, which the
  regression test drives.
- Sibling checked: `src/gui/shell/DesignTokens.cpp:150` `mix()` already
  does `std::clamp(t, 0.0, 1.0)`; `ColorHelper` was the outlier. The fix
  matches that contract and additionally maps NaN (which `std::clamp`
  passes through) to the start color.

## Fix

`include/ColorHelper.h:50-57`: the factor becomes
`std::isnan(t) ? 0 : std::clamp(t, 0, 1)` before the per-channel
`std::lerp`, so out-of-range takes the nearer end and NaN takes the
start (no-amount) color. In-range factors are unchanged. Header-only;
both includers (`EnvelopeGraph.cpp`, `LfoGraph.cpp`) were rebuilt via
`LfoGraphTest`, `EnvelopeGraphTest` and `zene`. No audio-thread,
undo or command surface is touched; no new product file.
`tests/upstream-modifications.txt` gains the `include/ColorHelper.h`
entry (the file is inherited LMMS).

## Regression test

`tests/src/gui/LfoGraphTest.cpp` (`outOfRangeFactorIsClampedToNearestEnd`,
`nonFiniteFactorYieldsValidColor`, `inRangeFactorInterpolatesUnchanged`,
plus the opt-in `saveNanAmountShot` visual record). Deterministic, no
timing, no `QSKIP`.

Commands and EXIT codes (logs in the run's `logs/` folder):

- RED (test before fix): `cmake --build build --target LfoGraphTest -j4`
  → `build-1.log` EXIT=0; `ctest -R LfoGraphTest --output-on-failure`
  from `build/tests` → `test-1-red.log` EXIT=8. Failures:
  `QColor::fromRgbF: invalid value -1` (alpha extrapolation, actual
  `#ff000000` vs expected `#0000ff00`) and NaN →
  `result.isValid()` false.
- GREEN (with fix): `cmake --build build --target LfoGraphTest
  EnvelopeGraphTest zene -j4` → `build-9-green.log` EXIT=0;
  `ctest -R "LfoGraphTest|EnvelopeGraphTest" --output-on-failure` →
  `test-9-green.log` EXIT=0 (both suites pass).
- 4b proof: `git diff -- include/ColorHelper.h > .../logs/fix.patch`
  EXIT=0; `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0;
  `ctest -R LfoGraphTest` → `test-8-reverted.log` EXIT=8 (fails without
  the fix); `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0;
  `ctest -R "LfoGraphTest|EnvelopeGraphTest"` → `test-9-green.log`
  EXIT=0 (passes with it).
- Screenshot: `ZENE_LFO_GRAPH_SHOTS=.../shots ./LfoGraphTest` →
  `shot-1.log` EXIT=0; `shots/lfo-nan-amount.png` (sha256
  `bd7d8f4a1c94ddf7615e8648b8678bda6c8409a1f56db2ff30a54966d13ec88e`)
  shows the LFO graph at amount 0.50 (green line) beside amount NaN,
  now painted in the no-amount color instead of an invalid black line.
- Gates: `python3 .../feature_check.py <worktree>` →
  `feature-check-2.log` EXIT=0, RESULT: PASS (all 8 gates).

## Self-check

- Test matrix: normal path (in-range 0/0.5/1 unchanged), failure path
  (NaN → start color, valid), exhaustion/reconfiguration (no state,
  pure function), audio-thread constraints (GUI paint only, no
  allocation/lock/log added), platform (Qt5 branch uses `qreal`;
  `std::clamp`/`std::isnan` are Qt-version independent).
- Old projects load exactly as before: no serialisation change; only
  the drawn line color for out-of-range factors changes, from invalid
  black to the clamped end color.
- No collateral: sibling `DesignTokens::mix` already clamped; the two
  callers pass `abs(amount)` in `[-1,1]` for finite values, so their
  rendering is unchanged except for NaN inputs.
- Realtime/undo/commands: untouched (paint-time helper only).
- Registration: inherited header noted in
  `tests/upstream-modifications.txt`; test file already registered in
  `tests/fork-sources.txt`; gates PASS above.

## Other findings

- `src/gui/shell/DesignTokens.cpp:152` `mix()` clamps with
  `std::clamp`, which passes NaN through the same way — a NaN `t` there
  would still produce an invalid color. Out of scope for this cluster;
  noted for a follow-up if Luna's patrol wants the same hardening.
