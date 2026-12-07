FIXED

Verdict: REAL, fixed. A stored zero downmix gain could not be replayed through the
generated `mixer.downmix_options` inverse.

Evidence (before fix):
- `src/core/ControlCommandsMixerSurround.cpp:59` (pre-fix): `toDb(0)` returned
  -144.0 dB, while `readDownmix` accepted only -60..6 / -60..12 dB
  (pre-fix lines 252-254) and the args schema advertised -60 minimums
  (pre-fix lines 334-335). Schema validation runs before the handler
  (`src/core/ControlRegistry.cpp:255`), so a -144 inverse was refused.
- A zero gain is a legitimate stored state: `surround::loadMixer`
  (`src/core/MixerSurround.cpp:456,459`) clamps saved linear gains to
  0..2 (centre/surround) and 0..4 (LFE), so a project can carry exactly 0.
- `downmixArgs` (`src/core/ControlCommandsMixerSurround.cpp:263` post-fix) is
  the transaction inverse emitted at lines 279-280; with a zero `before`
  state it contained `center_db: -144`, which the command refused.

Fix (all in `src/core/ControlCommandsMixerSurround.cpp`):
- `SilenceDb = -144.0` constant (line 61); `toDb` (line 65) clamps at that
  floor and returns it for gain <= 0; `fromDb` (line 70) maps the floor to
  exact 0.f, so -144 dB round-trips to a stored zero, not 6.3e-8.
- `readDownmix` lows changed -60 -> `SilenceDb` (lines 258-260) and the
  args-schema `rangeProperty` minimums likewise (lines 341-342), with the
  command description stating -144 dB is silence. Upper bounds, defaults,
  `lfe`/`reset` handling and one-undo-step behaviour are unchanged.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json`: the three
  `mixer.downmix_options` minimums and description synced to the new schema.
- Siblings checked: `downmixJson` reports the same `toDb` values (now
  replayable); the LFE path shares `low` via the same constant; no other
  caller rejects below -60 for these gains. Gains louder than before are
  unaffected; values below -144 dB are still refused, as are non-finite
  through the existing schema. Project save/load format is untouched, so
  old projects load exactly as before. No new command was added and nothing
  changed on the audio/render path (command handler only).

Regression test:
- `tests/src/core/SurroundTest.cpp` slot
  `aZeroDownmixGainReplaysThroughItsInverse` (declaration), defined in the
  registered companion `tests/src/core/SurroundZeroDownmixTest.h` (split to
  keep SurroundTest.cpp at the 500-code-line ratchet; one pre-existing tiny
  slot, `aValidFormatRejectsANullOutput`, moved there with its assertion
  unchanged). The test loads a zero-gain downmix through
  `surround::loadMixer`, moves away via `mixer.downmix_options`, replays the
  recorded transaction inverse from `ControlRegistry::lastTransaction()`,
  and requires exact state equality with the zero options; it also
  checks -144 dB directly yields zero and -200 dB is still `InvalidArgs`.

Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-31.r1/logs/):
- RED build: `cmake --build build --target SurroundTest -j4` > build-2.log — EXIT=0
- RED test: `ctest -R SurroundTest --output-on-failure` (from build/tests) > test-2.log — EXIT=8
  (`'replay.ok' returned FALSE. (center_db: -144 is below the minimum -60)`, Totals: 15 passed, 1 failed)
- GREEN build: `cmake --build build --target zene SurroundTest -j4` > build-8.log — EXIT=0
- GREEN test: `ctest -R SurroundTest --output-on-failure` > test-9.log — EXIT=0 (100% passed)
- Snapshot: `ctest -R ControlCommandsSnapshot --output-on-failure` > test-10.log — EXIT=0
- 4b proof: `git diff -- src/core/ControlCommandsMixerSurround.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > .../logs/fix.patch` — EXIT=0;
  `git apply -R .../logs/fix.patch` — EXIT=0; rebuild > build-7.log — EXIT=0;
  `ctest -R SurroundTest` > test-8.log — EXIT=8 (same replay.ok failure);
  `git apply .../logs/fix.patch` — EXIT=0; rebuild > build-8.log — EXIT=0;
  `ctest -R SurroundTest` > test-9.log — EXIT=0.

## Self-check

- Regression test fails without / passes with the fix: with the product
  patch reversed (`git apply -R logs/fix.patch`, EXIT=0, rebuild EXIT=0) the
  test failed, `ctest -R SurroundTest` EXIT=8 (test-8.log:
  `'replay.ok' returned FALSE. (center_db: -144 is below the minimum -60)`);
  with it re-applied (`git apply`, EXIT=0, rebuild EXIT=0) EXIT=0
  (test-9.log: 100% passed). Same pair as the initial RED (test-2.log,
  EXIT=8) / GREEN runs above.
- Deterministic: no timing, sleeps or races. The test injects the stored
  state through the project-load seam `surround::loadMixer` with explicit
  zero linear gains, drives commands in-process via
  `ControlRegistry::invoke` on the test thread, and reads the recorded
  inverse from `ControlRegistry::lastTransaction()`; all values are fixed
  constants (-144.0, -200.0).
- Fix at the cause, complete: the cause was the mismatch between the
  -144 dB silence sentinel produced by `toDb` and the -60 dB floors in both
  `readDownmix` (ControlCommandsMixerSurround.cpp:258-260) and the args
  schema (lines 341-342; schema validation precedes the handler,
  ControlRegistry.cpp:255). All three gain paths (centre, surround, LFE)
  share the `SilenceDb` constant; `downmixJson`/`downmixArgs` both emit via
  `toDb` (lines 63-65) and `fromDb` (lines 68-70) maps the floor to exact
  zero, so reported state and generated inverse now replay. The committed
  commands snapshot was synced for the three minimums/description and
  `ControlCommandsSnapshot` passes (test-10.log, EXIT=0).
- No collateral damage: the project save/load format is untouched
  (MixerSurround.cpp load/save clamps unchanged; zero gains already
  loaded), so old projects load as before. The only limit change widens
  the accepted dB floor from -60 to -144 (values below -144 still
  `InvalidArgs`, exercised by the test); no caller that legitimately
  exceeded -60 is newly rejected, upper bounds/defaults/undo behaviour are
  unchanged, and no code was added to the audio/render path.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED, REAL bug,
  evidence above).

## Other findings

None.
