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

(filled after submit_check; see below)

## Other findings

None.
