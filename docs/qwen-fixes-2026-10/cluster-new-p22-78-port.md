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
- Round 3 (sent-back resubmission; product code left unchanged) added one new slot
  covering the edge the earlier test did not: `tests/src/core/RecordingPassTest.cpp:451-483`,
  `aCaptureEdgeAtTheTopOfTickTRoundsThePatternLengthIntoMaxSongLength`. Here the
  window itself is tiny (one note at ticks 0..48, flushed by `capture.ring().capacity()`
  controller events at tick 0), but the published capture edge is held at
  `std::numeric_limits<tick_t>::max()` via an RAII `qScopeGuard` for the duration of
  the `session.capture_to_slot` call (`:470-472`), and the slot asserts the reply
  `length == MaxSongLength` (`:476`), that the cell points at the new pattern
  (`numOfPatterns() + 1`, `patternId()`), and that one `control.undo` restores the
  empty slot. With the pre-fix 32-bit line temporarily restored it fails with
  length `-2147483584` (EXIT 1); with the shipped 64-bit computation it passes
  (EXIT 0) — see the commands table.
- Round 4: the slot's formatting was compressed by `bf1bae6ce0`
  ("qa-fix(new-p22-78-port): keep regression test within file-length gate") so
  `tests/src/core/RecordingPassTest.cpp` is back at 500 code lines; all assertions
  are kept (`bash tests/file-length-gate.sh --check` EXIT 0 in round 4, and the
  RED/GREEN proof below was re-run on this final text). Line numbers in this report
  are those after that formatting change.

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

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-78-port.r4/logs` (the
round-2 and round-3 evidence in `new-p22-78-port.r2/logs` / `.r3/logs` is unchanged);
worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-78-port`
(tests from `build/tests`). Round 4 re-proves the regression on the final,
gate-formatted test text: file-length gate, GREEN on the shipped code, RED with the
pre-fix line restored, restore, GREEN family.

| Step | Command | EXIT |
| --- | --- | --- |
| file-length gate | `bash tests/file-length-gate.sh --check > LOGS/gate-filelength-1.log 2>&1` | 0 (`PASS (check mode: no regressions; baseline not written)`; `RecordingPassTest.cpp` no longer listed over 500) |
| build (final text, shipped product) | `cmake --build build --target RecordingPassTest -j4 > LOGS/build-1.log 2>&1` | 0 |
| GREEN (final text, shipped 64-bit code) | `QT_QPA_PLATFORM=offscreen ./build/tests/RecordingPassTest aCaptureEdgeAtTheTopOfTickTRoundsThePatternLengthIntoMaxSongLength > LOGS/test-green-1.log 2>&1` | 0 (`PASS`, 3 passed / 0 failed) |
| save revert patch | `git diff -- src/core/ControlCommandsSessionCapture.cpp > LOGS/revert.patch` | 0 |
| RED build (pre-fix 32-bit line restored) | `cmake --build build --target RecordingPassTest -j4 > LOGS/build-red-1.log 2>&1` | 0 |
| RED run (pre-fix line) | `QT_QPA_PLATFORM=offscreen ./build/tests/RecordingPassTest aCaptureEdgeAtTheTopOfTickTRoundsThePatternLengthIntoMaxSongLength > LOGS/test-red-1.log 2>&1` | 1 (`FAIL! … length … -2147483584 … Expected … 1919808 … RecordingPassTest.cpp(476)`) |
| restore shipped code | `git apply -R LOGS/revert.patch` | 0 (`git diff` on the product file empty afterwards; tree clean) |
| GREEN build (restored) | `cmake --build build --target RecordingPassTest zene -j4 > LOGS/build-green-1.log 2>&1` | 0 |
| GREEN ctest family (restored) | `cd build/tests && ctest -R '^RecordingPassTest$' --output-on-failure > LOGS/test-family-1.log 2>&1` | 0 (`1/1 Test #309: RecordingPassTest … Passed`) |
| GREEN single (restored) | `QT_QPA_PLATFORM=offscreen ./build/tests/RecordingPassTest aCaptureEdgeAtTheTopOfTickTRoundsThePatternLengthIntoMaxSongLength > LOGS/test-green-2.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | 0 (all 8 rows PASS, `RESULT: PASS`) |

The RED step is the procedure's 4b proof adapted to an already-fixed branch: the
"fix" already landed inside `87d08f66a2`, so the saved patch is the inverse of the
shipped code (restoring the exact pre-fix lines
`const tick_t span = std::max(end, c->captureEnd) - c->start;` /
`c->length = bars > 0 ? bars * bar : (span / bar + 1) * bar;` from
`87d08f66a2^:src/core/ControlCommandsSessionCapture.cpp`), and applying it in
reverse restores the branch to a byte-clean product tree (`git diff` on the product
file empty). No product bytes differ from the shipped tree in the committed state.
Round 3 recorded the same RED twice on the pre-formatting text (EXIT 1,
`new-p22-78-port.r3/logs/test-red-1.log` / `test-red-2.log`); round 4 re-runs it on
the final text.

## Self-check

- **Decision with evidence**: ALREADY-FIXED, citing
  `src/core/ControlCommandsSessionCapture.cpp:136-141` (64-bit span and rounding,
  `MaxSongLength` cap), commit `87d08f66a2` (ancestor of HEAD), and the passing
  regression tests `RecordingPassTest::aWindowStampedPastTheTimelineClampsItsPatternLength`
  (event-side edge, round 2) and
  `RecordingPassTest::aCaptureEdgeAtTheTopOfTickTRoundsThePatternLengthIntoMaxSongLength`
  (capture-edge side, round 3; `tests/src/core/RecordingPassTest.cpp:451-483` after
  the round-4 formatting pass).
- **Regression test FAILS without the fix and PASSES with it**: with the pre-fix
  32-bit line restored on the final test text, the slot fails (EXIT 1;
  `LOGS/test-red-1.log`: actual length `-2147483584`, expected `1919808`, at
  `RecordingPassTest.cpp(476)`). With the shipped 64-bit computation it passes
  (EXIT 0; `LOGS/test-green-1.log`, `test-green-2.log`, and the full
  `RecordingPassTest` family green, `LOGS/test-family-1.log`). Round 3 recorded the
  same RED value twice on the pre-formatting text.
- **Deterministic**: the seam is the public producer `RetroMidiCapture::capture(event, tick)`
  with fixed ticks (0 and 48), plus `RetroMidiCapture::publishTick(std::numeric_limits<tick_t>::max())`
  held by an RAII `qScopeGuard` that restores the previous edge on every exit path —
  the same pattern this file already uses for the meter (line 374). No wall-clock
  time, sleeps, threads or races; the same RED value reproduced across rounds.
- **Cause, callers and siblings**: the landed fix changed the cause in place; the
  callers are the two command handlers (`midi.retro_capture_to_clip` at
  `src/core/ControlCommandsMidi.cpp:458` and `session.capture_to_slot` at
  `src/core/ControlCommandsSessionCapture.cpp:114-157`), and both rounding sites now
  agree (64-bit, capped at `MaxSongLength`). The explicit caller-supplied paths
  (`bars` 1..64, `length` 1..`MaxSongLength`) were re-checked for overflow above and
  cannot wrap given the schema bounds and the meter clamp (1..32).
- **No collateral damage**: product code is byte-identical to the shipped tree
  (the temporary revert was fully reversed; `git diff` on the product file is
  empty). No serialization, project loading or undo shape changed. The
  `MaxSongLength` cap only replaces values that were wrapped/negative or above the
  command's own published reply bound.
- **Realtime / undo / commands**: nothing changed; the computation lives in a
  UI-thread control handler. No control command added or renamed, so the
  `commands_snapshot.json` canary is untouched. The new test only drives the public
  command surface and the capture seam from the test thread.
- **Gates**: `feature_check.py` EXIT 0, all rows PASS (`LOGS/gates-1.log`), including
  `file-length` — `tests/src/core/RecordingPassTest.cpp` is back within the gate
  after the round-4 formatting pass (`LOGS/gate-filelength-1.log` EXIT 0; the file
  no longer appears in the over-500 list). Linux was tested this session; other CI
  platforms were not run.

## Other findings

- None beyond what the new-p16-11 report already recorded (its "Other findings"
  section covers `window_start` / `window_end` schema bounds in
  `midi.retro_capture_to_clip`). Not touched here: out of scope for the
  `capture_to_slot` tick_t-overflow finding.
