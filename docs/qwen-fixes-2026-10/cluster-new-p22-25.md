FALSE-POSITIVE

# Cluster new-p22-25: "Meter live readout divides by zero when sample rate is 0"

`new-p22-25: FALSE-POSITIVE`

## Decision

The division the finding names is real code with no guard
(`src/core/ControlCommandsMeter.cpp:130-131`), but its denominator cannot be zero on
this branch. `live.sampleRate` is not an audio-device rate: it is the engine's
PROCESSING rate, fixed when the `MasterLoudnessTap` is constructed once, in the
`AudioEngine` constructor, from `m_baseSampleRate`, which is floored at 44100. No
product path constructs a tap with any other rate, and `meter.get_state` refuses
before it reaches the JSON when there is no engine. So the finding's "when" -
`meter.get_state` before the audio device is initialised, NaN/inf in the JSON -
cannot happen: before the device exists the tap still carries 44100/48000/... and
`frames_fed` is 0, which prints as `0`, not NaN.

## Evidence, by file:line

- `src/core/ControlCommandsMeter.cpp:120` - `liveJson(const MasterLoudnessTap& tap)`,
  `:122` the snapshot, `:130-131` the unguarded
  `seconds_fed = framesFed / sampleRate`. This is the line the finding cites (its
  historical 122-123 have moved to 130-131).
- `src/core/ControlCommandsMeter.cpp:166-174` - `handleGetState()`: when
  `engineTap()` is null (`:102-106`) it returns a typed `Refused` and no numbers at
  all. The division is only reachable with an engine present.
- `src/core/ControlCommandsMeter.cpp:234` - the only other caller (`handleArm`) also
  passes `engineTap()`; `liveStateJson` has exactly these two call sites (`:174`,
  `:234`).
- `src/core/MasterLoudnessTap.cpp:202-206` - `snapshot().sampleRate =
  m_meter.sampleRate()`. `LufsMeter::setSampleRate` is private
  (`include/LufsMeter.h:227`) and `MasterLoudnessTap` exposes no rate setter, so the
  value is the constructor argument for the object's lifetime.
- `src/core/AudioEngine.cpp:537` - `m_masterLoudness =
  std::make_unique<MasterLoudnessTap>(m_baseSampleRate, DEFAULT_CHANNELS)`: the ONLY
  construction of a tap in the product (searched for `make_unique<MasterLoudnessTap>`,
  `new MasterLoudnessTap` and `MasterLoudnessTap{`; the `make_unique` spelling is the
  only hit).
- `src/core/AudioEngine.cpp:492-493` - `m_baseSampleRate =
  std::max(ConfigManager ... "samplerate".toInt(), SUPPORTED_SAMPLERATES.front())`.
- `include/AudioEngine.h:86` - `SUPPORTED_SAMPLERATES = {44100, 48000, 88200, 96000,
  192000}`: the floor is 44100, so `m_baseSampleRate >= 44100` for every config,
  including an absent or zero `samplerate` key.
- `include/MasterLoudnessTap.h:131` - the only other way to obtain a tap is the
  default argument, 48000.
- `include/LmmsTypes.h:42` - `sample_rate_t = std::uint32_t`, so the rate cannot be
  negative; 0 is the only degenerate value, and the clamp above excludes it.
- Consistency with the group's other half: the file reader refuses a nonpositive
  rate before it divides - `src/core/ControlCommandsMeterFile.cpp:232-236`
  (`frames <= 0 || samplerate <= 0` -> `Refused`) ahead of
  `:292-293` (`duration_seconds = frames / samplerate`). The group's contract is
  "a readout's rate is positive; a source that cannot supply one is refused". The
  live source is the engine, which always supplies one.
- Runtime, in the real user path: the registered socket test `ControlMeterCommands`
  asserts the live readout's rate on an UNARMED tap before anything is played -
  `tests/control-meter-commands.py:331`: `tap.get("sample_rate") in (44100, 48000)
  and tap.get("channels") == 2`, in `check_default_state` (`:322`), the first
  scenario after registration (`:639`). That is exactly the finding's "meter
  .get_state before engine running" moment, and the rate is nonzero. It passes on
  this tree (`logs/test-2.log`, EXIT=0).

## Why there is no fix and no regression test

- There is nothing to fix: the trigger is unreachable, so a guard at
  `ControlCommandsMeter.cpp:130-131` would be a branch no program can take.
  Definition-of-done item 2 requires a test that FAILS without the change; on this
  path a test would pass with and without a guard, which the same item calls a wrong
  test. Inventing a seam that builds a zero-rate engine tap would add product API
  for a non-defect, and changing `LufsMeter::setSampleRate` to clamp would alter
  every other `LufsMeter` caller (`LoudnessReport`, the render path) for a value they
  never pass.
- The sample-rate floor is the intended contract, not an accident: `baseSampleRate()`
  (`include/AudioEngine.h:401`) is the value the engine publishes, and
  `docs/qwen-fixes-2026-10/cluster-new-p10-342-port.md` used the same fact in its own
  reasoning ("the engine's own rate is always positive (`m_baseSampleRate` is at least
  `SUPPORTED_SAMPLERATES.front()` = 44100)").
- Precedent for a claim-only closure on constants: `docs/qwen-fixes-2026-10/cluster-new-p12-150.md`
  (FALSE-POSITIVE, no product code and no test; it cited the same supported-rate set
  when it declined to call the set unbounded).

## Commands run, with their EXIT codes

All commands from the worktree root unless a directory is named; logs in
`~/.config/kads/zene/state/runs/new-p22-25.r1/logs/`.

- `cd build/tests && ctest -R "^ControlMeterCommands$" --output-on-failure >
  .../logs/test-1.log 2>&1; echo EXIT=$?` - **EXIT=8**. The test refused to run:
  "this build has no loadable `audiofileprocessor` module, and every generated
  fixture plays through it". That is the build tree missing a plugin, not the meter.
- `cmake --build build --target audiofileprocessor -j4 > .../logs/build-1.log 2>&1;
  echo EXIT=$?` - **EXIT=0** ("[100%] Built target audiofileprocessor"; the module
  lands at `build/plugins/libaudiofileprocessor.so`).
- `cd build/tests && ctest -R "^ControlMeterCommands$" --output-on-failure >
  .../logs/test-2.log 2>&1; echo EXIT=$?` - **EXIT=0**, "1/1 Test #993:
  ControlMeterCommands ... Passed 14.58 sec", "100% tests passed out of 1". This run
  includes the `sample_rate in (44100, 48000)` assertion on the unarmed tap quoted
  above and the whole live readout (`blocks_fed`, `frames_fed`, the null readings).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-25 >
  .../logs/gate-1.log 2>&1; echo EXIT=$?` - **EXIT=0**. Every gate PASS:
  `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
  `check-namespace`, `no-tautology`, `doc-figures`, `complexity` ("no new item in
  your files"), `file-length` ("no new item in your files"); `RESULT: PASS`.
  Rerun on the committed tree: `... > .../logs/gate-2.log 2>&1; echo GATE_EXIT=$?` -
  **GATE_EXIT=0**, the same eight PASS rows, `RESULT: PASS`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-25 new-p22-25 >
  .../logs/submit-1.log 2>&1; echo EXIT=$?` - **EXIT=0**: no FAIL row ("commits on the
  branch", "working tree clean", the report, "claim-only closure", "gates" all PASS),
  `RESULT: PASS - submit`; the five ASK items are answered in `## Self-check` below.
  Rerun on the committed tree: `... > .../logs/submit-2.log 2>&1; echo SUBMIT_EXIT=$?` -
  **SUBMIT_EXIT=0**, the same five PASS rows, `RESULT: PASS - submit`.

No product code, header, test or registration list was changed, so there is no
reverse-patch step (procedure 4b) to run and no build of a changed target.

## Other findings

- `ControlCommandsMeterFile.cpp:292-293` divides `frames / samplerate` for
  `duration_seconds`, guarded at `:232-236` (`frames <= 0 || samplerate <= 0` ->
  `Refused`). Same shape as the live half, and already safe by its own check.
- `LufsMeter::setSampleRate` (`src/core/LufsMeter.cpp:95-102`) stores whatever rate it
  is given, including 0, but nothing inside the meter divides by it: the K-weighting
  design clamps (`const double fs = std::max<double>(sampleRate, 1.0)`,
  `src/core/LufsMeter.cpp:119`) and `subBlockFrames` is at least 1. The only place a
  reported rate becomes a divisor in this group is the two readouts cited above, so a
  zero-rate `LufsMeter` would be odd but causes no division by zero inside the meter.
- `m_baseSampleRate` has a floor but no ceiling (`src/core/AudioEngine.cpp:492-493`);
  a hand-edited config above the supported set is accepted. Reported, not changed
  (same observation as cluster-new-p12-150).

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it
  (exit codes)."** Not applicable and deliberately so: the verdict is FALSE-POSITIVE,
  no product change exists, and a test for this line would pass both with and without
  a guard because `sample_rate` is fixed at construction (`src/core/AudioEngine.cpp:537`)
  and floored at 44100 (`include/AudioEngine.h:86`). The evidence is the file:line
  chain above plus the passing socket test `ControlMeterCommands` (EXIT=0, test-2.log),
  which reads the rate off the real `meter.get_state` payload before any playback.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The
  supporting test I ran is the existing registered `ControlMeterCommands`, which is
  not mine and does use waits; my verdict does not rest on timing. The decisive
  evidence is static: the rate is a constructor argument, set once in the engine's
  constructor and never rewritten.
- **"The fix is at the cause and complete: every caller and sibling ... checked."**
  No fix was made, so nothing was changed and no caller can drift. I checked the two
  callers of `liveStateJson` (`ControlCommandsMeter.cpp:174`, `:234`), both fed by
  `engineTap()` (`:102-106`), the single tap construction (`AudioEngine.cpp:537`), the
  tap's snapshot (`MasterLoudnessTap.cpp:202-206`), and the group's siblings: the file
  half refuses a nonpositive rate before dividing (`ControlCommandsMeterFile.cpp:232-236`,
  `:292-293`), and `ControlCommandsMeterSpeech.cpp` / `include/ControlMeterSupport.h`
  contain no rate division at all (searched for `sampleRate`, `sample_rate`, `seconds`:
  no matches).
- **"No collateral damage: old projects and saved data still load as before, and any
  limit or check you added does not hit other callers."** No limit, check or product
  change was added: this report is the only file in the diff, so project loading,
  saving and the wire payload are byte-for-byte what they were.
- **Sibling commands in the command files changed** - none: no
  `ControlCommands*`/`ControlReversibilityTable*` file is in the diff, so the sibling
  list is empty. For the record, `meter.get_state` and `meter.arm` both read
  `liveJson` and both use the engine's tap; `meter.measure_file` fills the same key
  names from the file reader, which refuses a zero rate.
- **Verdict evidence for FALSE-POSITIVE** (the item the checker names): the code
  citations above, principally `include/AudioEngine.h:86` (44100 floor),
  `src/core/AudioEngine.cpp:492-493` (the clamp) and `:537` (the only construction),
  with `ControlCommandsMeter.cpp:166-174` (no engine -> `Refused`, no numbers) and
  `tests/control-meter-commands.py:331` (the wire assertion, passing).
