FIXED

# cluster new-p23-19: record.route_source drops channel/tap/side when source is omitted

new-p23-19: FIXED

## Decision: REAL

- `src/core/ControlCommandsRecordTools.cpp` `routeSource` (historical line 241; `:289` in this tree) returned as soon as `source` was absent: `if (!args.contains(QStringLiteral("source"))) { return ControlResult::success(tapJson(route, before)); }`. Every later line - which reads `channel`, `tap` and `side` - was unreachable, and the reply was a success carrying the old tap.
- `source` is not required by the schema: the command is registered through `add()` (`src/core/ControlCommandsRecordTools.cpp:327`), which builds `control::objectSchema(args)` with no required list (`:330`), and the `record.route_source` properties (`:353-355`) list `route`, `source`, `channel`, `tap`, `side` all optional. So a call with `route` and `channel` but no `source` is legal and was silently ignored.
- The tap is a plain struct of four fields (`include/RecorderTaps.h:50-56`: `source`, `channelId`, `point`, `side`); `channel` and `tap` only act when `source` is `Channel`, `side` acts for `Master` and `Channel` (`src/core/RecorderTaps.cpp:183-198`).
- RED proof (`test-10.log`, final patch reverted): `omittedSourceAppliesTheOtherFields` reads back `"post_fader"` where it set `"pre_fx"`; `omittedSourceRefusesAFieldTheTapCannotTake` reports `'!channelOnInput.ok' returned FALSE. (channel without a channel source claimed success)`.

## Fix (at the cause)

- `src/core/ControlCommandsRecordTools.cpp`: a call without `source` now starts from the current tap and applies the arguments it carries (`:297-310`).
  - `sameTap` (`:249-254`) compares all four tap fields.
  - `adjustTap` (`:256-287`): `side` applies to any tap; `channel` and `tap` apply only while the tap takes a channel, and are refused with `InvalidArgs` otherwise (they would be inert on input/master - the same silent drop one level down); an unknown channel is still refused by `resolveMixerChannel` (NotFound) with the tap unchanged.
  - An undo step is recorded only when the tap actually changed, so a no-op call is not an undo step. The source-given path (`:311-324`) is untouched.
- No command was added and the command id set, args schema and description are unchanged, so the ControlCommandsSnapshot canary does not move.

Realtime: `record.route_source` is a registry handler, and handlers run on the UI thread (`include/ControlRegistry.h:108`). `recordertaps::set` is an atomic store into the pending table (`src/core/RecorderTaps.cpp:120-126`). No audio-path function changed. The test does not start or drive the audio device.

Undo: one honest step per real change; a no-op records none; undo and redo use the same `recordertaps::set` as before.

Saved data: taps are interface state and are not persisted (`include/RecorderTaps.h`), and no load or save code changed.

## Regression test (`tests/src/core/RecordRouteSourceTest.cpp`, ctest `RecordRouteSourceTest`)

- `omittedSourceAppliesTheOtherFields`: route 0 is pointed at channel A (`post_fader`, left). Then, each without `source`: `{tap: pre_fx}` changes the point and keeps channel A; `{channel: B}` retargets and keeps `pre_fx` and left; `{side: right}` changes the side. Three `control.undo` calls then put back the side, the channel and the point one at a time, proving one step per change.
- `omittedSourceRefusesAFieldTheTapCannotTake`: on an input tap, `{channel: A}` and `{tap: pre_fx}` are refused with `InvalidArgs` and the tap is unchanged. A `{side}` no-op after a master tap records no step (one undo returns to input, not to master). An unknown channel on a channel tap is refused and the tap stays on A.
- Deterministic: the test calls the registry synchronously on the test thread and reads the pending tap table, which only the UI thread writes. There are no sleeps, timers, threads or audio periods.

## Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p23-19.r1/logs/`)

| Log | Command | EXIT |
|---|---|---|
| build-1.log | `cmake --build build --target zene ControlRecordingRoutesTest -j4` (test first written in the existing file, no fix) | 0 |
| test-1.log | `cd build/tests && ctest -R ControlRecordingRoutesTest --output-on-failure` (RED) | 8 |
| build-2.log | `cmake --build build --target zene ControlRecordingRoutesTest -j4` (fix) | 0 |
| test-2.log | `ctest -R ControlRecordingRoutesTest --output-on-failure` (GREEN) | 0 |
| test-3.log | `ctest -R "RecordTools|ControlRecording" --output-on-failure` (family) | 0 |
| gate-1.log | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1: `FAIL file-length - NEW: new file over 500 lines: tests/src/core/ControlRecordingRoutesTest.cpp (545)` |
| build-7.log | `cmake --build build --target RecordRouteSourceTest -j4` (test moved to its own file) | 0 |
| test-6.log | `ctest -R RecordRouteSourceTest --output-on-failure` (GREEN) | 0 |
| fix.patch | `git diff -- src/core/ControlCommandsRecordTools.cpp > logs/fix.patch` | 0 |
| fix.patch | `git apply -R logs/fix.patch` | 0 |
| build-10.log | `cmake --build build --target zene RecordRouteSourceTest ControlRecordingRoutesTest -j4` (fix reverted) | 0 |
| test-10.log | `ctest -R RecordRouteSourceTest --output-on-failure` (RED) | 8 |
| fix.patch | `git apply logs/fix.patch` | 0 |
| build-11.log | `cmake --build build --target zene RecordRouteSourceTest ControlRecordingRoutesTest -j4` (fix reapplied) | 0 |
| test-11.log | `ctest -R "RecordRouteSourceTest|ControlRecordingRoutesTest" --output-on-failure` (GREEN) | 0 |
| test-12.log | `ctest -R "RecordTools|ControlRecording" --output-on-failure` (family, final code) | 0 |
| gate-3.log | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 |

## Gates

`gate-3.log` (final tree): all eight rows PASS - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length; `RESULT: PASS`, unpiped EXIT 0.

- The first gate run (`gate-1.log`) failed only file-length because the regression had been added to `ControlRecordingRoutesTest.cpp`, which was already at the ratchet's ceiling. The test moved to its own file, following the precedent recorded in `tests/CMakeLists.txt` for `RetroTakeDefaultPathTest.cpp`; the gate then passed.
- Registration: `tests/src/core/RecordRouteSourceTest.cpp` is in `tests/fork-sources.txt` and `tests/all-sources.txt` (the latter reproduces from its own recipe), and the ctest is registered in `tests/CMakeLists.txt`. `src/core/ControlCommandsRecordTools.cpp` was already a fork-NEW entry (`tests/fork-sources.txt:1930`). No header changed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `git apply -R fix.patch` EXIT 0, build-10 EXIT 0, `ctest -R RecordRouteSourceTest` EXIT 8 (`test-10.log`). Restored: `git apply fix.patch` EXIT 0, build-11 EXIT 0, `ctest -R "RecordRouteSourceTest|ControlRecordingRoutesTest"` EXIT 0 (`test-11.log`).
2. **Deterministic.** No wall-clock time, sleeps, threads or audio periods: the test invokes the registry synchronously on the test thread and reads `recordertaps::get`, the pending table only the UI thread writes. The engine is initialised once for the class, as in the neighbouring route tests.
3. **At the cause and complete.** The cause was the early return in `routeSource`; every argument now flows through one path and the source-given path is unchanged. Callers/siblings checked: the GUI only opens the command's dialog (`src/gui/RecordLaunchMenus.cpp:137`); `src/core/CollabPolicy.cpp:113` lists the id in a policy set; the reversibility row (`src/core/ControlReversibilityTableDevices.cpp:234`) still describes a true inverse because both paths use `addUndoStep`; `mixer.remove_channel`'s tap reset and `recordertaps::set` are unchanged. The other commands registered in this file (`transport.metronome_options`, `transport.punch_here`, `record.remaining`) have independent handlers and share no helper with `routeSource`.
4. **No collateral damage.** Taps are not saved in projects and no load/save code changed. With only `route` the reply is the same as before; with `source` the handler is byte-for-byte unchanged; no limit or check was added that other callers could exceed. The one new refusal applies only to `channel`/`tap` on a non-channel tap, which previously did nothing at all.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED, with the RED evidence above.
6. **Sibling commands in the changed command file** (`record.*` / `transport.*`): `record.route_source` is the only command whose behaviour changed. The fix adds two file-local helpers and one branch in its handler; no shared function, schema, registry or `recordertaps` writer changed. The named siblings `record.arm_track`, `record.disarm_all`, `record.disarm_track`, `record.get_state`, `record.input_get_state`, `record.input_set`, `record.journal_begin`, `record.journal_finish`, `record.journal_update`, `record.midi_capture_commit`, `record.midi_capture_status`, `record.recovery_discard`, `record.recovery_get_state`, `record.recovery_place` and `record.recovery_restore` are separate handlers (several in other files) for arming, input, journal, MIDI capture and recovery; none calls `routeSource`, `adjustTap` or `sameTap`, and none was touched. `transport.metronome_options`, `transport.punch_here` and `record.remaining` in the same file are likewise independent handlers with no shared helper.

## Other findings

- None in the product. The first gate run was red only because the existing route test file is at its 500-line ratchet; the new file is the documented pattern for that.
