ALREADY-FIXED

# Cluster new-p22-78-port — Port: capture_to_slot can overflow tick_t while computing length

## Verdict and evidence

**ALREADY-FIXED on this branch.** The default-length computation in
`session.capture_to_slot` already runs in 64-bit and is capped at `MaxSongLength`.
No product change was made in this job.

- `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`, so `INT32_MAX` is the
  signed tick limit the finding means.
- `src/core/ControlCommandsSessionCapture.cpp:31-32` includes `<cstdint>`; lines
  136-141 do the length arithmetic in `std::int64_t`:
  ```cpp
  const tick_t bar = std::max<tick_t>(1, Engine::getSong()->ticksPerBar());
  const int bars = args.value(QStringLiteral("bars")).toInt(0);
  const std::int64_t span = std::max<std::int64_t>(0,
      static_cast<std::int64_t>(std::max(end, c->captureEnd)) - c->start);
  c->length = bars > 0 ? bars * bar : static_cast<tick_t>(std::min<std::int64_t>(
      (span / bar + 1) * bar, MaxSongLength));
  ```
  `span` widens BEFORE the subtraction, `(span / bar + 1) * bar` is 64-bit, and the
  result is capped at `MaxSongLength` (`include/Song.h:81`,
  `9999 * DefaultTicksPerBar` = 1,919,808) before the cast back to `tick_t`.
- The landed fix is commit `87d08f66a2` ("cluster new-p16-11: round the
  retro-capture bar length in 64 bits"), which fixed both `midi.retro_capture_to_clip`
  (`src/core/ControlCommandsMidi.cpp:344-350`, `clipLengthFor`) and this sibling
  `session.capture_to_slot` path. `git merge-base --is-ancestor 87d08f66a2 HEAD`
  exited 0 this session, and `HEAD` is
  `be86a89e2f23dfaeef6f3a974ab828d89844673f`.
- Regression test already on the branch:
  `tests/src/core/RecordingPassTest.cpp:425-449`,
  `aWindowStampedPastTheTimelineClampsItsPatternLength` — stamps events at tick 0
  and `2147483631` (`INT32_MAX - 16`) through the real producer
  `RetroMidiCapture::capture(event, tick)`, pins the capture edge with
  `RetroMidiCapture::publishTick(0)`, invokes the real command, and asserts
  `length == MaxSongLength`. Its sibling for the MIDI path is
  `tests/src/core/RetroMidiCaptureCommandsTest.cpp:753-796`,
  `aWindowStampedPastTheTimelineClampsItsLengthInsteadOfWrapping`.

### Residual overflow paths checked and found safe

- Explicit `bars` path (`src/core/ControlCommandsSessionCapture.cpp:140`):
  `bars` is schema-validated to 1..64 (`:172`,
  `integerProperty(1, 64)`; validated before the handler at
  `src/core/ControlRegistry.cpp:255-259`), and `bar` is `Engine::getSong()->ticksPerBar()`
  = `TimePos::ticksPerBar(m_timeSigModel)` (`include/Song.h:251-254` =
  `192 * numerator / denominator`, `include/TimePos.h:149`), where the meter models
  clamp numerator and denominator to 1..32 (`src/core/MeterModel.cpp:35-36`,
  `m_numeratorModel(4, 1, 32, ...)`, likewise the denominator). So
  `bar <= 192 * 32 / 1 = 6144` and `bars * bar <= 64 * 6144 = 393,216 << INT32_MAX`:
  no overflow is reachable on that path, and it is byte-identical to before the
  new-p16-11 fix.
- Sibling `clipLengthFor` (`src/core/ControlCommandsMidi.cpp:336-351`): same 64-bit
  rounding, capped at `MaxSongLength`; its explicit `length` path is schema-bound
  to `integerProperty(1, MaxSongLength)` (`:413`). Its only caller is
  `midi.retro_capture_to_clip` (`:458`).
- `midi.retro_capture_status` computes a tick span but no bar rounding; unaffected.

## Commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-78-port.r2/logs`;
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-78-port`
(tests from `build/tests`).

| Step | Command | EXIT |
| --- | --- | --- |
| ancestry | `git merge-base --is-ancestor 87d08f66a2 HEAD` | 0 |
| HEAD | `git rev-parse HEAD` → `be86a89e2f23dfaeef6f3a974ab828d89844673f` | 0 |
| build both test binaries | `cmake --build build --target RecordingPassTest RetroMidiCaptureCommandsTest -j4 > LOGS/build-1.log 2>&1` | 0 |
| ctest family | `cd build/tests && ctest -R '^(RecordingPassTest\|RetroMidiCaptureCommandsTest)$' --output-on-failure > LOGS/test-1.log 2>&1` | 0 (2/2 passed) |
| single regression test | `QT_QPA_PLATFORM=offscreen ./build/tests/RecordingPassTest aWindowStampedPastTheTimelineClampsItsPatternLength > LOGS/test-single-1.log 2>&1` | 0 (`PASS : RecordingPassTest::aWindowStampedPastTheTimelineClampsItsPatternLength()`, 3 passed / 0 failed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | 0 (all 8 rows PASS, `RESULT: PASS`) |
| status | `git status --short` (clean) | 0 |

No RED/GREEN cycle was run: there is no product change to revert (step 4b needs a
product diff; the new-p16-11 report,
`docs/qwen-fixes-2026-10/cluster-new-p16-11.md`, recorded the revert-fail/pass proof
for this exact computation when it landed: with the fix reverted the session path
gave length `-2147483584`).

## Self-check

- **Decision with evidence**: ALREADY-FIXED, citing
  `src/core/ControlCommandsSessionCapture.cpp:136-141` (64-bit span and rounding,
  `MaxSongLength` cap), commit `87d08f66a2` (ancestor of HEAD, verified by
  `git merge-base --is-ancestor` EXIT 0), and the passing regression test
  `RecordingPassTest::aWindowStampedPastTheTimelineClampsItsPatternLength`
  (ctest EXIT 0 in `LOGS/test-1.log`; direct run EXIT 0 in `LOGS/test-single-1.log`).
- **Regression test**: the existing on-branch test above is deterministic (injected
  ticks 0 and `INT32_MAX - 16`, injected capture edge via `publishTick(0)`, no
  sleeps, threads or wall-clock). It asserts the reply `length` equals
  `MaxSongLength`, which the pre-fix 32-bit computation violated (negative length;
  see the new-p16-11 report). Both test families pass on this branch (2/2, EXIT 0).
- **Cause, callers and siblings**: the landed fix changed the cause in place; the
  callers are the two command handlers (`midi.retro_capture_to_clip` at
  `src/core/ControlCommandsMidi.cpp:458` and `session.capture_to_slot` at
  `src/core/ControlCommandsSessionCapture.cpp:114-157`), and both rounding sites now
  agree (64-bit, capped at `MaxSongLength`). The explicit caller-supplied paths
  (`bars` 1..64, `length` 1..`MaxSongLength`) were re-checked for overflow above and
  cannot wrap given the schema bounds and the meter clamp (1..32).
- **No collateral damage**: no product code, serialization, project loading or undo
  shape changed in this job (only this report was added). The `MaxSongLength` cap
  only replaces values that were wrapped/negative or above the command's own
  published reply bound.
- **Realtime / undo / commands**: nothing changed; the computation lives in a
  UI-thread control handler. No control command added or renamed, so the
  `commands_snapshot.json` canary is untouched.
- **Gates**: `feature_check.py` EXIT 0, all rows PASS (`LOGS/gates-1.log`).

## Other findings

- None beyond what the new-p16-11 report already recorded (its "Other findings"
  section covers `window_start` / `window_end` schema bounds in
  `midi.retro_capture_to_clip`). Not touched here: out of scope for the
  `capture_to_slot` tick_t-overflow finding.
