FIXED

# Cluster new-p18-9-port — large speed arguments silently became the current value

**QA correction:** The later QA fix bounds all four arguments to the full `int`
range, preserving the handler's previous clamping of representable inputs. The
descriptions below of the original 25..400 and nonnegative schema bounds record
the initial implementation and are superseded by that correction.

## Decision: REAL

The finding is true on this branch at the `clip.speed` handler.

- `src/core/ControlCommandsSampleTools.cpp:159-162` (before the fix) read the four
  arguments with `args.value(key).toInt(after.<field>)` — defaulting to the CURRENT
  stored value — and then clamped into range.
- `src/core/ControlCommandsSampleTools.cpp:196` (before the fix) registered all
  four as the unbounded `integerProperty()`. The schema validator
  (`src/core/ControlSchema.cpp:50-53`) accepts every whole JSON number, including
  one past `INT_MAX`, because no minimum/maximum is declared.
- Qt documents `QJsonValue::toInt(default)` as: "If type() is not Double or the
  value is not a whole number, the defaultValue will be returned" — and an
  out-of-int-range whole number is not representable as an int, so it likewise
  answers the default. Verified against the Qt 6.12 documentation
  (`qjsonvalue.html`, `toInt`). So `clip.speed {from: 3000000000}` passed validation,
  `toInt(after.speedFrom)` answered the current value, and the call returned `ok`
  while changing nothing — exactly the reported symptom. The same held for `to`,
  `fade_in` and `fade_out`.
- The pre-fix RED run proves it on this branch: the new slot failed at
  `AudioAutomationToolsTest.cpp:192` (`'!huge.ok' returned FALSE`), EXIT 8
  (`test-1-red.log`).

## The fix

Bound the schema, like every sibling integer argument in the command surface:

- `src/core/ControlCommandsSampleTools.cpp:199-200` — `from`/`to` are
  `integerProperty(25, 400)`, the exact range the handler clamps to (159-160) and
  the description already states (203-205). A value outside is now `invalid_args`
  before the handler runs (ControlSchema range check, `ControlSchema.cpp:84-100`;
  arguments are schema-validated before handlers).
- `src/core/ControlCommandsSampleTools.cpp:201-202` — `fade_in`/`fade_out` are
  `tickProperty()` (0..INT_MAX, `ControlVocabulary.cpp:117-120`). The handler
  still clamps each to the clip length (161-162), so the pre-existing behaviour
  for a too-long fade (clamp to the clip, `aSpeedFadePairMayFillTheWholeClip`)
  is unchanged; only a value the int conversion cannot represent is refused.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json:6556-6567` — the
  committed `control.commands_list` snapshot mirrors the four new bounds. No id,
  group, requirement or reversibility class changed. I did not regenerate the
  snapshot from a live instance; the four edited objects are character-for-
  character the schemas the C++ registers (same key order and values).

Why the schema and not the handler: the handler's `toInt(current)` is the
correct "field left out keeps its value" idiom used across the surface
(`ControlCommandsRecordingPass.cpp:58-59`, `ControlCommandsPluginParts.cpp:281-285`,
`ControlCommandsRackLayers.cpp:397-400`, `ControlCommandsMixerTools.cpp:388`,
`ControlCommandsTrackSpacers.cpp:64`, `ControlCommandsClipEnvelope.cpp:274`).
Every one of those siblings declares a bounded `integerProperty(min, max)` schema,
so the conversion can never see an out-of-range whole number — `clip.speed` was
the one sibling with an unbounded schema. Fixing the schema removes the whole
class for this command with no handler change and no new error path.

Sibling audit (every `toInt(default)` site in `src/core/ControlCommands*.cpp`):
bounded — `transport.record_options` (0..4 / 0..8,
`ControlCommandsRecordingPass.cpp:160-161`), `clip.set_formant` (-24..24,
`ControlCommandsClipEnvelope.cpp:317`), `clip.pre_fade` (0..3840,
`ControlCommandsW3Engine.cpp:306-307`), `track.set_delay` (0..500,
`ControlCommandsMixerTools.cpp:533`), `plugin.midi_part_add`/`plugin.midi_part_set`
(`ControlCommandsPluginParts.cpp:213-217, 350-354`),
`rack.layer_zone_set` (`ControlCommandsRackLayers.cpp:464-467`),
`track.set_spacer` (0..MaxHeight, `ControlCommandsTrackSpacers.cpp:95`).
`clip.speed` was the only unbounded one. The fixed-default reads
(`toInt(-1)`, `toInt()` at `ControlCommandsW3Engine.cpp:217`,
`ControlCommandsClipEnvelope.cpp:180,205-206,228,233`) are all behind bounded
schemas too, so they cannot see an out-of-range whole number either.

## Regression test

`tests/src/core/AudioAutomationToolsTest.cpp:190` (the existing test file for
`clip.speed`, target `AudioAutomationToolsTest` registered at
`tests/CMakeLists.txt:1191`).

`aHugeSpeedArgumentIsRefusedNotSilentlyKept` drives, in order:

- normal: `clip.speed {from:150, to:200}` is stored (150/200);
- failure/exhaustion: one call with all four arguments at 3,000,000,000 (past
  `INT_MAX`) is refused (`!ok`, `errorKind == InvalidArgs`), the stored values
  stay 150/200/0, and the undo depth is unchanged — nothing written, no step added;
- boundary/reconfiguration: `{from:25, to:400}` (the schema edges) is accepted
  and stored.

Deterministic: literals only, no sleeps, timers or threads; the command runs
synchronously through `ControlRegistry::invoke` with `ControlRegistry::setReady(true)`
in `initTestCase` (line 90). Complexity is within the gate (passed, see below).

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | `{from:150,to:200}` stored; `{from:25,to:400}` edges accepted; existing slots `aSpeedFadePairMustFitTheClip`, `aSpeedFadePairMayFillTheWholeClip` (clamp of an over-long fade) still pass |
| failure | all four arguments past `INT_MAX` → `InvalidArgs`, nothing written, no undo step |
| exhaustion | ` INT_MAX` is the boundary: `tickProperty` maximum is 2147483647; 3,000,000,000 exceeds it |
| reconfiguration | 150/200 → refused huge call → 25/400 on the same clip |
| audio thread | nothing added to a realtime path: only the registered args schema changes (control-thread metadata); `speed()` and the clamp are untouched. No allocation, lock, wait or log added. |
| supported platforms | only existing `integerProperty(min,max)` / `tickProperty()` helpers (`ControlVocabulary.h`, Qt5+Qt6); no new API, no platform header |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-9-port.r2/logs`

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test only) | `cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-1-red.log` |
| RED run (test only) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 8 | `test-1-red.log` (fails at `AudioAutomationToolsTest.cpp(192)`: `'!huge.ok' returned FALSE`; 12 passed, 1 failed) |
| GREEN build | `cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 0 | `test-2-green.log` (`100% tests passed out of 1`) |
| 4b save+revert | `git diff -- src/core/ControlCommandsSampleTools.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > .../fix.patch && git apply -R .../fix.patch` | 0 | (shell) |
| 4b rebuild reverted | `cmake --build build --target AudioAutomationToolsTest -j4` | 0 | `build-3-reverted.log` |
| 4b RED (fix reverted) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 8 | `test-3-reverted.log` |
| 4b reapply | `git apply .../fix.patch` | 0 | (shell) |
| 4b rebuild restored (`zene` + test) | `cmake --build build --target zene AudioAutomationToolsTest -j4` | 0 | `build-4-restored.log` |
| 4b GREEN (fix restored) | `cd build/tests && ctest -R '^AudioAutomationToolsTest$' --output-on-failure` | 0 | `test-4-restored.log` (`100% tests passed out of 1`) |
| Family build | `cmake --build build --target ClipTransposeTest -j4` | 0 | `build-5-family.log` |
| Family run | `cd build/tests && ctest -R '^(AudioAutomationToolsTest\|ClipTransposeTest)$' --output-on-failure` | 0 | `test-6-family.log` (2/2 passed) |
| Family, first attempt | same command before building `ClipTransposeTest` | 8 | `test-5-family.log` (`ClipTransposeTest ... Not Run` — executable not yet built in this tree; `AudioAutomationToolsTest` itself passed) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1-feature-check.log` (8 PASS, `RESULT: PASS`) |

Note: the first RED run was attempted from the worktree root and refused by the
lane guard (EXIT 97, "run ctest from <lane>/build/tests"); rerun from
`build/tests` as above. It is the `test-1-red.log` overwritten by the correct run.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  RED (no product change): `ctest -R '^AudioAutomationToolsTest$'` EXIT 8
  (`test-1-red.log`, the named slot fails at line 192). GREEN: same command EXIT 0
  (`test-2-green.log`, `test-4-restored.log`). Procedure 4b repeated both:
  reverted EXIT 8 (`test-3-reverted.log`), restored EXIT 0 (`test-4-restored.log`).
- **The test is deterministic.** No sleeps, timers, threads or wall-clock: the
  oversized values are injected as the literal `3000000000.0`, and the command is
  invoked synchronously via `ControlRegistry::invoke` (set ready in
  `initTestCase`, line 90). Engine is `Engine::init(true)` with the dummy device.
- **The fix is at the cause and complete.** The cause is the unbounded schema
  (`ControlCommandsSampleTools.cpp:196` before), which let an out-of-range whole
  number reach `toInt(current)` (159-162). The schema now bounds all four
  arguments (199-202) using the handler's own clamp range for `from`/`to` and
  `tickProperty()` for the fades. Callers of `clip.speed`:
  `src/gui/shell/ShellMenuEntries.cpp:70-79` (passes stored clip edits, always
  25..400 / 0..length — inside the new bounds) and the tests. Every sibling
  `toInt(default)` site was audited and already declares a bounded schema (list
  in "The fix" above); only `clip.speed` was unbounded. No other path writes
  `speedFrom`/`speedTo`/`speedInTicks`/`speedOutTicks` from a wire argument.
- **No collateral damage.** Saved data is untouched: `ClipEdits` fields and
  `Clip.cpp` save/load are unchanged, so old projects load exactly as before.
  Values inside the schema behave exactly as before — the handler still clamps
  `from`/`to` to 25..400 and each fade to the clip length, and the existing
  over-long-fade clamp test passes. Only whole numbers past `INT_MAX` (and, for
  `from`/`to`, values outside 25..400 that previously clamped) change behaviour,
  and the out-of-range ones are now refused instead of silently clamped/kept.
  `clip.speed` stays `TrueInverse` with its one Clip checkpoint
  (`ControlReversibilityTableDevices.cpp:201`); no command id, group or
  reversibility class changed, so the ControlCommandsSnapshot canary is unmoved
  apart from the four mirrored schema bounds.
- **Sibling commands in the changed command file** (`src/core/ControlCommandsSampleTools.cpp`):
  `sample.crop` and `sample.make_unique` take only `clip` (no integer argument);
  `clip.fade_curve` already declares `points` as `integerProperty(2, 1024)`
  (line 209 after the fix) — both untouched. `clip.speed` is the only command in
  the file whose schema changed.
- **The other `sample.*` commands** (submit-check ASK; checked one by one, none
  shares this defect): `sample.amplify` (`ControlCommandsSampleEdit.cpp:173-178`,
  `gain_db` is a `numberProperty` refused unless finite and in -60..24 at
  190-197), `sample.normalize` (223-228, `numberProperty`, same finite/range
  refusal at 242-249), `sample.reverse` (296-298, `clip` only — no numeric
  argument), `sample.fade` (341-347, `clip` + `direction` enum — no numeric
  argument), `sample.generate` (`ControlCommandsSample.cpp:218-229`,
  `position`/`length` bounded `integerProperty(0..MaxSongLength)` /
  `(1..MaxSongLength)`, `frequency`/`amplitude` numbers range-checked in the
  handler), `sample.spectrogram` (`ControlCommandsAudioAnalysis.cpp:201-202`,
  `rows` 1..1024 / `bands` 4..256 bounded), `sample.split_stereo`
  (`ControlCommandsSampleStereo.cpp:240-246`, strings only), `sample.edit_range`
  (`ControlCommandsSampleRange.cpp:300-302`, `from`/`to` are the unbounded
  `integerProperty()` and are read with `toInt()` at 217-218 — but the default
  is 0, not the current value, and a value past `INT_MAX` answers 0, so
  `to <= from` refuses it (221-226) instead of silently keeping anything;
  a representable `to` is clamped to the source size at 219. Not the reported
  defect, and not changed here.)
- **Registration:** no new product file and no inherited file changed
  (`ControlCommandsSampleTools.cpp` is already fork-NEW in
  `tests/fork-sources.txt:1986`); the gate confirms both lists reproduce
  (`gate-1-feature-check.log`: fork-sources and all-sources-reproduce PASS).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED.
  Pre-fix code cited above; the RED run on this branch proves the defect was live.

## Final state

- Gates: `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  EXIT 0, 8 PASS, `RESULT: PASS` (`gate-1-feature-check.log`).
- Completion check quoted after the commit below.

## Other findings

- The sibling `toInt(default)` idiom is safe only because every sibling schema
  is bounded. A future command that registers an unbounded `integerProperty()`
  and reads it with `toInt(current)` reintroduces this defect. Proposed
  follow-up (not done here, per scope): a gate that flags `integerProperty()`
  (no bounds) beside a `toInt(` read in the same registration. Noted here as the
  narrowly-scoped check the pattern calls for.
- `clip.fade_curve`'s `points` is read with `toInt(64)` and clamped 2..1024
  (`ControlCommandsSampleTools.cpp:120`) behind a bounded schema
  `integerProperty(2, 1024)` — safe, listed for completeness.
- `sample.edit_range`'s `from`/`to` are the other unbounded `integerProperty()`
  reads in the sample group (`ControlCommandsSampleRange.cpp:300-302`, read at
  217-218). They default to 0 rather than the current value, so an out-of-range
  whole number is refused (see the Self-check sibling list), not silently kept.
  Bounding them to `tickProperty()` would make the refusal a schema
  `invalid_args` instead of the handler's; left as its own change.
