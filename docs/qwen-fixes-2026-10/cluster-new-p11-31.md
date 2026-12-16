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
- Standalone binary `tests/src/core/SurroundDownmixZeroGainTest.cpp`, slot
  `aZeroDownmixGainReplaysThroughItsInverse`, registered in
  `tests/CMakeLists.txt` (LMMS_TESTS list and the offscreen-properties list)
  and in `tests/fork-sources.txt` / `tests/all-sources.txt`. It is a
  separate binary so `tests/src/core/SurroundTest.cpp` stays byte-identical
  to base `8e48d6bd35` (`git diff 8e48d6bd35 -- tests/src/core/SurroundTest.cpp`
  is empty): round 1 had moved one pre-existing slot's assertion out of that
  file to satisfy the 500-code-line ratchet, which the external weakening
  check rightly flagged; the assertion is back in place and the regression
  lives in its own file instead. The test loads a zero-gain downmix through
  `surround::loadMixer`, moves away via `mixer.downmix_options`, replays the
  recorded transaction inverse from `ControlRegistry::lastTransaction()`,
  and requires exact state equality with the zero options; it also
  checks -144 dB directly yields zero and -200 dB is still `InvalidArgs`.

Commands run (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-31.r2/logs/):
- GREEN (fix present) build: `cmake --build build --target SurroundDownmixZeroGainTest SurroundTest -j4` > build-4.log — EXIT=0
- GREEN test: `ctest -R 'SurroundDownmixZeroGainTest|SurroundTest' --output-on-failure` (from build/tests) > test-5.log — EXIT=0
- 4b proof: `git diff 8e48d6bd35 -- src/core/ControlCommandsMixerSurround.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > .../logs/fix.patch` — EXIT=0;
  `git apply -R .../logs/fix.patch` — EXIT=0; rebuild > build-5.log — EXIT=0;
  `ctest -R SurroundDownmixZeroGainTest` > test-6.log — EXIT=8
  (`'replay.ok' returned FALSE. (center_db: -144 is below the minimum -60)`);
  `git apply .../logs/fix.patch` — EXIT=0; rebuild > build-6.log — EXIT=0;
  `ctest -R 'SurroundDownmixZeroGainTest|SurroundTest'` > test-7.log — EXIT=0.
- Snapshot: `ctest -R ControlCommandsSnapshot --output-on-failure` > test-8.log — EXIT=0
- Gates: `feature_check.py` > feature-check-1.log — EXIT=0, RESULT: PASS (all 8 gates).

## Self-check

- Regression test fails without / passes with the fix: with the product
  patch reversed (`git apply -R logs/fix.patch`, EXIT=0, rebuild EXIT=0) the
  test failed, `ctest -R SurroundDownmixZeroGainTest` EXIT=8 (test-6.log:
  `'replay.ok' returned FALSE. (center_db: -144 is below the minimum -60)`);
  with it re-applied (`git apply`, EXIT=0, rebuild EXIT=0) EXIT=0
  (test-7.log: both SurroundDownmixZeroGainTest and SurroundTest passed,
  100%).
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
  `ControlCommandsSnapshot` passes (test-8.log, EXIT=0). No existing test
  assertion was moved or removed: `tests/src/core/SurroundTest.cpp` is
  byte-identical to base (empty diff vs 8e48d6bd35), so its
  `aValidFormatRejectsANullOutput` QVERIFY is intact in place.
- No collateral damage: the project save/load format is untouched
  (MixerSurround.cpp load/save clamps unchanged; zero gains already
  loaded), so old projects load as before. The only limit change widens
  the accepted dB floor from -60 to -144 (values below -144 still
  `InvalidArgs`, exercised by the test); no caller that legitimately
  exceeded -60 is newly rejected, upper bounds/defaults/undo behaviour are
  unchanged, and no code was added to the audio/render path.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED, REAL bug,
  evidence above).

Round-3 self-check (reviewer send-back):

- Regression fails without / passes with the fix: with only
  `src/core/ControlCommandsMixerSurround.cpp` reverted (`git apply -R
  logs/fix3.patch`, EXIT=0; rebuild EXIT=0) the test failed, EXIT=8
  (test-4b-red.log: both new slots fail - `lfe_db: 12.0412 is above the
  maximum 12` for the upper-bound slot in the pre-fix RED run,
  test-red3.log EXIT=8, and `replayed inverse did not restore the stored
  gains` for the tiny-gain slot); re-applied (EXIT=0; rebuild EXIT=0)
  EXIT=0 (test-4b-green.log; family test-snap3.log EXIT=0).
- Deterministic: same seam as above (`surround::loadMixer` with explicit
  stored gains "0"/"2"/"4" and "1e-8"/"1e-12", in-process
  `ControlRegistry::invoke`, recorded inverse from `lastTransaction()`);
  no timing, sleeps or races; all expected values are fixed constants.
- Fix at the cause, complete: causes were the -144 clamp/`<=` in
  `toDb`/`fromDb` and the 6/12 dB maxima below the loader image; all are
  fixed in the one file (lines 63-83, 267-315, schema ~line 380) and every
  sibling checked: `readDownmix` and the args schema share the new bounds,
  `downmixJson`/`downmixArgs` both emit via `toDb`, gain precedence is
  applied to all three gains, and the commands snapshot was synced
  (`ControlCommandsSnapshot` EXIT=0). `tests/src/core/SurroundTest.cpp`
  and `src/core/MixerSurround.cpp` load/save are byte-untouched this round.
- No collateral damage: project save/load format unchanged (loader clamps
  0..2 / 0..4 untouched, so old projects load as before and every stored
  float is now replayable); widened dB bounds only accept values the old
  schema wrongly refused (maxima) or old values' true dB below -144 down
  to -192, still refusing -200; gain args are additional optional args
  (0..2 / 0..4), breaking no existing caller; no new command added, no
  audio/render-path change, one undo step unchanged.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED).

## Round 3 (reviewer send-back addressed)

The round-2 fix left two holes for mixed stored gains, both in
`src/core/ControlCommandsMixerSurround.cpp`:

1. A stored gain at the loader's maximum (2 centre/surround, 4 LFE;
   `src/core/MixerSurround.cpp:456` region) serializes as approx. 6.0206 /
   12.0412 dB, above the round-2 schema/read maxima of 6 / 12 dB, so a
   generated inverse mixing a zero gain with a maximum gain was rejected.
2. `toDb` clamped at -144 dB and `fromDb` mapped everything <= -144 dB to
   zero, so replaying the inverse of a valid tiny positive stored gain
   (e.g. 1e-8 = -160 dB) silently converted it to silence.

Fix (this round, same file plus snapshot and test only;
`tests/src/core/SurroundTest.cpp` and `src/core/MixerSurround.cpp` are
untouched - empty diff vs HEAD):

- `toDb` (line ~77) no longer clamps: positive gains report their true dB;
  `SilenceDb = -144` is returned only for gain <= 0. `fromDb` maps only the
  exact `-144` to zero.
- dB bounds in both `readDownmix` (lines 286-288) and the args schema are
  now the loader's exact linear image: centre/surround high
  6.020599913279624 (20*log10(2), line 72), LFE high 12.041199826559248
  (20*log10(4)), low -192 (accepts -160 dB for float 1e-8, still refuses
  -200, so the round-2 slot's verbatim assertion stands).
- New linear args `center_gain`/`surround_gain` (0..2) and `lfe_gain`
  (0..4) in the schema; `readGain` (line 267) mirrors `readDb` and a given
  gain takes precedence over its dB form in `readDownmix`.
- `downmixArgs` (line ~300) always emits the three exact `*_gain` values
  and emits each `*_db` only when within [-192, maxDb] (via `addDbArg`,
  line 294; zero still emits -144), so a generated inverse is always
  schema-valid and replays every float in the loader domain exactly
  through the gain path. `downmixJson` also emits `lfe_gain` (line 97)
  alongside the existing `center_gain`/`surround_gain`.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json`:
  `mixer.downmix_options` entry synced (new minimums/maximums, the three
  gain properties, updated description); `ControlCommandsSnapshot` passes
  against the rebuilt binary (test-snap3.log, EXIT=0).

Test additions in `tests/src/core/SurroundDownmixZeroGainTest.cpp` (the
round-2 slot `aZeroDownmixGainReplaysThroughItsInverse` is verbatim):
helpers `loadStored`/`replayInverse`, plus
`theLoaderUpperBoundsReplayThroughTheirInverse` (centre 0, surround 2,
lfe 4, lfeOn via `loadMixer`; move away, replay, exact equality; inverse
gains 0/2/4) and `verySmallPositiveGainsReplayExactly` (centre 1e-8,
surround 1e-12, lfe 1e-8; replay restores the exact non-zero floats).

Commands run (logs in .../runs/new-p11-31.r3/logs/):
- RED build: `cmake --build build --target SurroundDownmixZeroGainTest -j4`
  > build-red3.log — EXIT=0 (after an initial EXIT=2 compile fix to the
  helper's `QTest::qFail` calls, same log overwritten).
- RED test: `ctest -R SurroundDownmixZeroGainTest --output-on-failure`
  (from build/tests) > test-red3.log — EXIT=8
  (`lfe_db: 12.0412 is above the maximum 12`;
  `replayed inverse did not restore the stored gains`).
- GREEN build: `cmake --build build --target SurroundDownmixZeroGainTest zene -j4`
  > build-green3.log — EXIT=0; GREEN test > test-green3.log — EXIT=0.
- 4b proof: `git diff -- src/core/ControlCommandsMixerSurround.cpp >
  .../logs/fix3.patch` + `git apply -R` — EXIT=0; rebuild > build-4b-red.log
  — EXIT=0; `ctest -R SurroundDownmixZeroGainTest` > test-4b-red.log —
  EXIT=8 (both new slots fail); `git apply .../fix3.patch` — EXIT=0;
  rebuild > build-4b-green.log — EXIT=0; test > test-4b-green.log — EXIT=0.
- Family + snapshot: `ctest -R
  'ControlCommandsSnapshot|SurroundTest|SurroundDownmixZeroGainTest'` >
  test-snap3.log — EXIT=0 (3 passed).
- Gates: `feature_check.py` > feature3.log — EXIT=0, RESULT: PASS.

## Other findings

None.
