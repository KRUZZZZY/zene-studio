FIXED

# Cluster new-p18-9-port — large speed arguments silently became the current value

Round 3 rework (supersedes the round-2 schema approach and the QA full-int-range
correction at `676467f59a`): the fix is now the source-lane handler port
`2aaec3d3f6` (`fix(clip.speed): clamp a speed argument past int range instead of
silently keeping the current value`), adapted to this branch's fade-pair fit
check and tick-typed length. The schema is back to the unbounded
`integerProperty()` the handler had before any of this, so the handler clamp is
the single conversion point and representable values clamp exactly as they did
before (the round-2 reviewer's blocking point).

## Decision: REAL

The finding is true on this branch at the `clip.speed` handler.

- `src/core/ControlCommandsSampleTools.cpp:160-163` (pre-fix handler) read the
  four arguments with `args.value(key).toInt(after.<field>)` — defaulting to the
  CURRENT stored value — and then clamped into range.
- Qt documents `QJsonValue::toInt(default)` as: "If type() is not Double or the
  value is not a whole number, the defaultValue will be returned" — and a whole
  number outside int's range cannot be represented as an int, so it likewise
  answers the default (Qt 6.12 `qjsonvalue.html`, `toInt`; verified in round 2).
  So `{from: 3000000000}` on a clip at 100% clamped the current 100 and answered
  `ok` with nothing changed — the reported symptom, on all four arguments.
- The schema validator (`src/core/ControlSchema.cpp:50-53`) admits every whole
  JSON number, including one past `INT_MAX`, so the out-of-range value reaches
  the handler. That is the design the port uses: the handler owns the clamp.

What the rounds before this did with that: round 2 bounded the schema to the
handler's clamp ranges (25..400 / 0..length), which refused representable
values the handler used to clamp (401, 24, -1) — sent back by the reviewer.
The QA pass widened the schema to the full int range, which preserved clamping
but refused values past `INT_MAX` instead of clamping them. This round ports
the source fix verbatim in approach: clamp in the handler, in double, so every
whole number — representable or not — lands on the limit, and nothing the
handler used to clamp is refused.

## The fix

- `src/core/ControlCommandsSampleTools.cpp:138-144` — `boundedInt(args, key,
  fallback, low, high)`: reads the request as the double the wire carries
  (`toDouble()` when it is a double, else the fallback), returns the fallback
  for a NaN (casting NaN to int is undefined; the schema's integer check already
  rejects non-whole numbers, so a NaN can only arrive off-schema), and otherwise
  `static_cast<int>(std::clamp(requested, low, high))` in double. A value past
  either limit lands on the limit; the fallback path is preserved for a missing
  or non-numeric argument, exactly as `toInt(default)` behaved for those.
- `src/core/ControlCommandsSampleTools.cpp:175-178` — all four arguments go
  through it: `from`/`to` clamp 25..400 (with `to` following `from` when only
  `from` is given, as before), `fade_in`/`fade_out` clamp 0..clip length
  (`tick_t length` at :174; `tick_t` is `std::int32_t`, `include/LmmsTypes.h:35`,
  so the double clamp bounds are exact). The fade-pair fit refusal at :183-189
  is unchanged and still runs after clamping.
- `src/core/ControlCommandsSampleTools.cpp:212-216` — the four arguments are
  back to the unbounded `integerProperty()`, with a comment recording why: the
  handler's `boundedInt` clamp is the single conversion point (the landing
  port's design). The now-unused `<limits>` include from the QA pass was
  removed.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` — the four
  `clip.speed` argument objects lose their `minimum`/`maximum`, matching the
  registered schema character-for-character (verified below against a live
  capture). Regenerated from a live instance with
  `tools/mcp-zene-control/snapshot_commands.py` (see Commands), then narrowed:
  the full live regeneration also carried unrelated drift from other lanes'
  landed command text (941 ids unchanged; description/schema text for
  `app.task_cancel`, `app.tasks`, `control.transactions`, `groove.quantize`,
  `modulator.trigger_set`, `record.journal_begin`, `stem.model_download`,
  `transport.get_state` and the `captured_at` stamp), which does not belong to
  this fix's change, so only the four `clip.speed` bounds were kept from the
  capture. The full live diff is kept for the record as
  `snapshot-live-full.diff` in the log folder; the kept hunk is identical to
  what the live instance answered.

Sibling audit: `clip.speed` is the only handler that reads whole-number
arguments with a `toInt(currentValue)` default behind an unbounded schema.
Every other `toInt(default)` site in `src/core/ControlCommands*.cpp` declares a
bounded `integerProperty(min, max)` schema, so the conversion can never see an
out-of-range whole number there (`transport.record_options`,
`clip.set_formant`, `clip.pre_fade`, `track.set_delay`,
`plugin.midi_part_add`/`plugin.midi_part_set`, `rack.layer_zone_set`,
`track.set_spacer`; list in round 2, re-verified this round by the same greps).
The `sample.*` group: `sample.amplify`/`sample.normalize` take numbers refused
unless finite and in range in the handler; `sample.reverse`/`sample.fade`/
`sample.split_stereo` take no numeric argument; `sample.generate` bounds its
integers in the schema; `sample.spectrogram` bounds `rows`/`bands`;
`sample.edit_range` reads `from`/`to` with `toInt()` (default 0, not the
current value) behind an unbounded schema and refuses on `to <= from` — an
out-of-range whole number answers 0 and is refused, not silently kept. None of
them is changed here.

## Regression tests

`tests/src/core/AudioAutomationToolsTest.cpp` (the existing test file for
`clip.speed`), replacing round 2's refusal slot with the source lane's clamp
slots, adapted to this branch's fit check:

- `:181` `aHugeSpeedPercentClampsToTheLimit` — `{from: 3000000000}` is `ok`,
  `speedFrom`/`speedTo` are 400 (to follows from), the undo depth grew (one
  checkpoint — the clamp is a real edit); `{from: -3000000000}` then clamps to 25.
- `:199` `aHugeSpeedFadeClampsToTheClipLength` — `{to: 3000000000, fade_in:
  3000000000}` is `ok`, `speedTo` 400, `speedInTicks` the clip length,
  `speedFrom` untouched at 100; then `{fade_in: 0, fade_out: 3000000000}` puts
  `speedOutTicks` at the clip length. One huge fade at a time: both at the clip
  length would overlap and hit this branch's fit refusal (:184-189), which the
  source lane did not have.
- `:220` `representableSpeedArgumentsStillClamp` — the reviewer's blocking
  case: `{from: 401, to: 24, fade_in: -1, fade_out: -1}` is `ok` and stores
  400/25/0/0, exactly the pre-fix handler behaviour.
- `:233` `aFractionalSpeedIsRejected` — `{from: 100.5}` stays `invalid_args`
  (the schema owns "is this an integer") and writes nothing.

Deterministic: literals only, no sleeps, timers or threads; the command runs
synchronously through `ControlRegistry::invoke` (ready in `initTestCase`,
line 90). RED (before the fix, against the QA full-int schema) EXIT 8: the two
huge slots failed at `AudioAutomationToolsTest.cpp(187)` / `(207)` with
"above the maximum 2.14748e+09"; the representable and fractional slots passed,
pinning the behaviour this fix must preserve.

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | existing slots (`aSpeedFadePairMustFitTheClip`, `aSpeedFadePairMayFillTheWholeClip`, `aNoOpSpeedEditDoesNotAddUndoCheckpoint`) still pass; `{from: 150}`-style writes unchanged |
| failure | fractional `from` → `invalid_args`, nothing written; overlapping fade pair → refused by the unchanged fit check |
| exhaustion | `±3000000000` (past `INT_MAX`) clamps to 400/25 percent and to the clip length in ticks, for all four arguments |
| reconfiguration | huge `from` then huge negative `from` on the same clip (400 then 25); huge `fade_in` then `fade_out` on the same clip |
| compatibility | representable out-of-range values (401, 24, -1) clamp exactly as before the fix |
| audio thread | nothing added to a realtime path: `boundedInt` runs on the control thread inside the command handler; no allocation, lock, wait or log added |
| supported platforms | only `std::clamp`, `std::isnan` and `QJsonValue::toDouble/isDouble` (Qt5+Qt6); no new API, no platform header |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-9-port.r3/logs`.
All builds run with `CCACHE_DISABLE=1` (the r1 review showed ccache serving a
stale object); ctest run from `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (tests only) | `CCACHE_DISABLE=1 cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 8 | `test-1-red.log` (huge slots fail at :187/:207 "above the maximum 2.14748e+09"; 14 passed, 2 failed) |
| GREEN build | `CCACHE_DISABLE=1 cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-2-green1.log` |
| GREEN run | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 0 | `test-2-green1.log` |
| `zene` build (for the live snapshot) | `CCACHE_DISABLE=1 cmake --build build --target zene -j4` | 0 | `build-3-zene.log` |
| Live instance ping | headless `zene --control-socket` (dummy audio, offscreen), `control.ping` until `engine_ready` | 0 | `snapshot-ping.log` (`READY`, engine_ready true) |
| Snapshot capture | `ZENE_CONTROL_BINARY=$PWD/build/zene python3 tools/mcp-zene-control/snapshot_commands.py --socket <sock> --lane $PWD` | 0 | `snapshot-1.log` (941 commands; kept only the four `clip.speed` bound removals, see The fix) |
| Snapshot verify | python json parse + print the `clip.speed` properties | 0 | `snapshot-verify.log` (941 commands, four bare `{"type":"integer"}`) |
| GREEN rerun (snapshot applied) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 0 | `test-3-green2.log` |
| 4b save+revert | `git diff -- src/core/ControlCommandsSampleTools.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > .../fix.patch && git apply -R .../fix.patch` | 0 | (shell) |
| 4b rebuild reverted | `CCACHE_DISABLE=1 cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-4-reverted.log` |
| 4b RED (fix reverted) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 8 | `test-4-reverted.log` |
| 4b reapply | `git apply .../fix.patch` | 0 | (shell) |
| 4b rebuild restored | `CCACHE_DISABLE=1 cmake --build build --target zene AudioAutomationToolsTest ClipTransposeTest -j4` | 0 | `build-5-restored.log` |
| 4b GREEN (fix restored) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 0 | `test-5-restored.log` |
| Family | `cd build/tests && ctest -R '^(AudioAutomationToolsTest\|ClipTransposeTest)$' --output-on-failure` | 0 | `test-6-family.log` (2/2 passed) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1-feature-check.log` (8 PASS, `RESULT: PASS`) |

## Self-check

- **The regression tests FAIL with the product change reverted and PASS with it.**
  RED (QA schema, no handler fix): `ctest -R '^AudioAutomationToolsTest$'` EXIT 8
  (`test-1-red.log`). GREEN, same command, EXIT 0 (`test-2-green1.log`,
  `test-3-green2.log`). Procedure 4b repeated both against this round's diff:
  reverted EXIT 8 (`test-4-reverted.log`), restored EXIT 0 (`test-5-restored.log`).
- **The tests are deterministic.** No sleeps, timers, threads or wall-clock: the
  oversized values are injected as the literals `3000000000.0` /
  `-3000000000.0`, invoked synchronously via `ControlRegistry::invoke` (ready in
  `initTestCase`, line 90). Engine is `Engine::init(true)` with the dummy device.
- **The fix is at the cause and complete.** The cause is the `toInt(current)`
  conversion at the old `:160-163`, which answers the current value for a
  whole number outside int's range. `boundedInt` (`:138-144`) is the single
  conversion point for all four arguments (`:175-178`), and the schema declares
  no bounds (`:212-216`) so nothing representable is refused upstream of the
  clamp. Callers of `clip.speed`: `src/gui/shell/ShellMenuEntries.cpp:70-79`
  (passes stored clip edits — inside the clamp ranges, unchanged) and the
  tests. Every sibling `toInt(default)` site was audited (list in The fix);
  each already declares a bounded schema, so none can see an out-of-range whole
  number. `sample.edit_range` is the one other unbounded read and refuses rather
  than silently keeping (default 0, `to <= from` refusal); not changed here.
- **No collateral damage.** Saved data is untouched: `ClipEdits` fields and
  `Clip.cpp` save/load are unchanged, so old projects load exactly as before.
  Representable values behave exactly as before the fix — the compatibility
  slot asserts 401→400, 24→25, -1→0, and the existing over-long-fade clamp and
  fit-refusal slots pass. The only behaviour change is for whole numbers past
  `INT_MAX`, which previously succeeded silently with the current value kept
  and now clamp to the limit asked for. `clip.speed` stays `TrueInverse` with
  its one Clip checkpoint (`ControlReversibilityTableDevices.cpp:201`); no
  command id, group or reversibility class changed. The snapshot change is the
  four `clip.speed` bound removals from the live capture (941 ids, same surface);
  the unrelated drift in that capture was not kept (see The fix).
- **Sibling commands in the changed command file** (`src/core/ControlCommandsSampleTools.cpp`):
  `sample.crop` and `sample.make_unique` take only `clip` (no integer argument);
  `clip.fade_curve` declares `points` as `integerProperty(2, 1024)` (:223) and
  reads it with `toInt(64)` clamped 2..1024 (:120) — bounded, untouched.
  `clip.speed` is the only command whose conversion changed.
- **The other `sample.*` commands:** `sample.amplify`
  (`ControlCommandsSampleEdit.cpp:173-178`, handler range refusal at 190-197),
  `sample.normalize` (223-228, refusal at 242-249), `sample.reverse` (296-298,
  no numeric argument), `sample.fade` (341-347, enum only), `sample.generate`
  (`ControlCommandsSample.cpp:218-229`, schema-bounded integers),
  `sample.spectrogram` (`ControlCommandsAudioAnalysis.cpp:201-202`, bounded),
  `sample.split_stereo` (`ControlCommandsSampleStereo.cpp:240-246`, strings
  only), `sample.edit_range` (`ControlCommandsSampleRange.cpp:300-302`,
  unbounded but default-0 and refused on `to <= from`; see The fix). None
  shares the silent-keep defect; none is changed.
- **Registration:** no new or inherited product file changed
  (`ControlCommandsSampleTools.cpp` is already fork-NEW in
  `tests/fork-sources.txt`); the gate confirms both lists reproduce
  (`gate-1-feature-check.log`: fork-sources and all-sources-reproduce PASS).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED.
  Pre-fix code cited above; the RED runs on this branch prove the defect was live.

## Final state

- Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT 0, 8 PASS, `RESULT: PASS` (`gate-1-feature-check.log`).
- Completion check quoted after the commit below.

## Other findings

- The live `commands_snapshot.json` regeneration carries drift from other
  lanes' landed command text (941 ids unchanged; descriptions/schemas for
  `app.task_cancel`, `app.tasks`, `control.transactions`, `groove.quantize`,
  `modulator.trigger_set`, `record.journal_begin`, `stem.model_download`,
  `transport.get_state` changed since the committed snapshot). Kept out of this
  fix (full diff in `snapshot-live-full.diff`); the snapshot owner should land
  the regeneration separately.
- `sample.edit_range`'s unbounded `from`/`to` (`ControlCommandsSampleRange.cpp:300-302`)
  refuse out-of-range whole numbers via the default-0 read rather than silently
  keeping a current value, so they are not this defect; bounding them would be
  its own change.
