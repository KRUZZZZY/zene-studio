FIXED

## new-p22-69 — VERDICT: FIXED (REAL)

Finding: "session.set_slot warp_bpm is unbounded and accepts NaN"
(src/core/ControlCommandsSession.cpp, historical line 197; today line 215).

### Why it is real (code evidence, before the change)

- `src/core/ControlCommandsSession.cpp:215` — `applySlotShape` wrote
  `args.value("warp_bpm").toDouble()` straight into the slot.
- `include/SessionModel.h:185` — `void setWarpBpm( double bpm ) { m_warpBpm = bpm; }`
  is a plain assignment: there is no check on the way in anywhere.
- `src/core/ControlSchema.cpp:49` — the schema's `number` type is `value.isDouble()`
  and nothing else; `checkRange` (`src/core/ControlSchema.cpp:83-101`) only applies a
  `minimum`/`maximum` the property declares, and `warp_bpm` is declared with a bare
  `numberProperty()` (`src/core/ControlCommandsSession.cpp:527`). A NaN or infinite
  `QJsonValue` is a Double, so the registry's pre-dispatch validation
  (`src/core/ControlRegistry.cpp:255`) passes it through to the handler.
- `src/core/SessionAudioBake.cpp:45` — `params.warpSpeed = tempo / slot.warpBpm()`:
  the stored value is a divisor. NaN fails the `> 0.0` guard, so the cell silently
  plays unwarped; 1e30 makes the ratio ~0 (a standstill); 0 or a negative silently
  switches warping off.
- `src/core/SessionModelPrivate.h:91-97` (`bpmAttribute`) — the project *reader*
  keeps only a finite value in (0, 4096] and restores 120 for anything else, so a
  1e30 the command accepted came back as a different clip after save and reload.
- RED run, product code untouched, test added: `FAIL! '!reply.ok' returned FALSE.
  (warp_bpm 0 was accepted)` — `logs/test-1.log`, EXIT=8.

### The fix

- `src/core/ControlCommandsSession.cpp:411-430` — `MaxWarpBpm` (4096.0, the reader's
  own limit) and `slotWarpBpmValid()`: an absent key passes; a supplied value must
  be finite and in (0, 4096]. Same shape as `sceneTempoValid`
  (`src/core/ControlCommandsSession.cpp:398-407`) for a scene's tempo.
- `src/core/ControlCommandsSession.cpp:543` — the check runs in the
  `session.set_slot` handler after the grid/pattern checks and **before**
  `captureSession` / `recordSessionEdit`, so a refusal writes nothing and records no
  undo step.
- Completeness: `applySlotShape`'s only caller is that handler, and `setWarpBpm`'s
  only product caller is `applySlotShape` (the GUI's "Playback and Warp" form
  submits `session.set_slot` args built from the slot's own, already validated
  values; the GUI reset sends the 120 default). The other ingress of the same field,
  the project reader, already enforces (0, 4096], so the command's accepted set is a
  subset of what a save/reload keeps and no now-accepted value can regress.
- No schema or description change, so `tools/mcp-zene-control/commands_snapshot.json`
  and the ControlCommandsSnapshot canary are untouched. No new control command.
  No new product file, so no registration change (`src/core/ControlCommandsSession.cpp`
  tests/fork-sources.txt:1946, `tests/src/core/SessionCommandArgsTest.cpp` :3067).

### The regression test

`tests/src/core/SessionCommandArgsTest.cpp:431`
`aWarpBpmOutsideTheClipsTempoRangeIsRefused`, with helpers `cellStateAt` (:72) and
`transactionCount` (:90). Matrix:

- normal path — 1.0, 97.5 and 4096.0 accepted and read back through
  `session.get_state`;
- failure — 0, -120, NaN, +inf, -inf, 1e30 and 4096.5 refused as InvalidArgs, plus
  `{"warp": false, "warp_bpm": 1e30}` (the value is stored whether or not warping is
  on, so it is refused either way);
- exhaustion — both ends of the range: 0 refused / 1.0 accepted, 4096.0 accepted /
  4096.5 refused;
- reconfiguration and undo — after the refusals the cell still holds 4096.0, the
  registry's transaction count has not grown, a later 90.0 is one undo step, and one
  `control.undo` restores 4096.0;
- determinism — in-process `ControlRegistry::invoke` on fixed values; no clock,
  sleep, thread or ordering dependence;
- realtime — the check is in a command handler (control thread). The audio thread
  never calls `setWarpBpm`; nothing new allocates, locks, waits or logs per period;
- platform — plain C++20 `<cmath>` `std::isfinite` plus QtCore; no Qt-6-only API and
  no platform-specific code, so the Qt 5 / MSVC hosted build sees the same code.

### Commands, with EXIT codes (all seen this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-69.r1/logs`.
Builds and ctests ran as background processes so a shared-build-guard wait could not
be cut short by a shell timeout; each wrote its own log and echoed `EXIT=<code>`,
which is what the table quotes.

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target SessionCommandArgsTest -j4` > `build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R SessionCommandArgsTest --output-on-failure` > `test-1.log` | 8 |
| GREEN build (fix in) | `cmake --build build --target SessionCommandArgsTest -j4` > `build-2.log` | 0 |
| GREEN run, first attempt | same ctest > `test-2.log` (an assertion of mine was wrong: `warpbpm` is only saved when `warp` is on, `src/core/SessionClip.cpp:174-177`, so the undo restore legitimately answers 120; the test now keeps `warp: true`) | 8 |
| GREEN build (test fixed) | `cmake --build build --target SessionCommandArgsTest -j4` > `build-3.log` | 0 |
| GREEN run | same ctest > `test-3.log` (1/1 passed) | 0 |
| Family build | `cmake --build build --target zene SessionMalformedAttributeTest SessionAudioCellPlaybackTest SessionCellPlaybackMenuTest SessionTransitionsTest SessionModelTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest ControlSessionRecordLandPlaybackTest MidiCommandBindingsTest -j4` > `build-4.log` | 0 |
| Family run | `cd build/tests && ctest -R 'SessionCommandArgsTest\|SessionMalformedAttributeTest\|SessionAudioCellPlaybackTest\|SessionCellPlaybackMenuTest\|SessionTransitionsTest\|SessionModelTest\|ControlSessionRecordLand\|MidiCommandBindingsTest' --output-on-failure` > `test-4.log` (10/10 passed) | 0 |
| 4b patch | `git diff -- src/core/ControlCommandsSession.cpp > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target SessionCommandArgsTest -j4` > `build-5.log` | 0 |
| 4b RED run | `ctest -R SessionCommandArgsTest` > `test-5.log` (`warp_bpm 0 was accepted`) | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target SessionCommandArgsTest -j4` > `build-6.log` | 0 |
| 4b GREEN run | `ctest -R SessionCommandArgsTest` > `test-6.log` (1/1 passed) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `gates-1.log` | 0 (`RESULT: PASS`, 8/8 PASS) |

## Self-check

- Verdict is REAL with file:line evidence above, and the RED run reproduces it
  through the public command surface (`warp_bpm 0 was accepted`, `test-1.log`).
- The test fails without the product change and passes with it: `test-5.log` EXIT=8
  (patch reverted, rebuilt), `test-6.log` EXIT=0 (patch re-applied, rebuilt). Same
  assertions in both runs; no skip, no weakened check.
- Cause and completeness: every caller and sibling of the changed field was checked
  (`applySlotShape` callers, `setWarpBpm` callers, the project reader, the GUI form,
  the schema). The command's accepted range is the reader's range, so nothing the
  command now accepts can later be replaced on load.
- No collateral: the 10-test session family passes (`test-4.log`), including
  `SessionMalformedAttributeTest` (the reader's 4096 boundary) and
  `SessionCellPlaybackMenuTest` (the GUI form still writes 97.5/98.5/132.0). Old
  projects are unaffected: the reader is unchanged, so every previously saved
  `warpbpm` loads exactly as before.
- Realtime and undo: no audio-thread code touched, no allocation/lock on the render
  path, one edit is still one journal step, and a refusal records none (asserted
  through `control.transactions`' own `count`).
- Registration and gates: PASS (`gates-1.log`), no new files, no schema change, no
  new control command.
- ALREADY-FIXED / FALSE-POSITIVE question: N/A — the verdict is FIXED (REAL), proven
  by the RED run above (`test-1.log`, `test-5.log`) rather than by citation alone.
- `git status` clean after the commit (verified below with the commit's own
  `git status --short`).

## Other findings

- Same handler, same class of defect, different field: `gain_db` still reaches
  `ClipSlot::setGainDb` unbounded (`src/core/ControlCommandsSession.cpp:210`), while
  the reader clamps it to [-60, 24] (`sessionSerialization::gainDbAttribute`,
  `src/core/SessionModelPrivate.h:83-89`). Already reported as an "Other finding" in
  `docs/qwen-fixes-2026-10/cluster-new-p14-299.md`; not fixed here to keep this
  change to the reported bug.
- `loop_start`/`loop_length` and `transpose`/`detune` are schema-bounded only; that is
  the same as the reader's behaviour for those integers, so no divergence.
