FIXED

# Cluster new-p18-89 — the knob CC range included MIDI's channel-mode messages

## Decision: REAL

The finding is true on this branch at the line it names, and the range was wrong at both places
that state it.

- `src/core/RemoteControls.cpp:94` (before the fix)
  `remote->m_firstCc = std::clamp(firstCc, 0, 127 - Knobs + 1);` with `Knobs == 8`
  (`include/RemoteControls.h:56`) is `std::clamp(firstCc, 0, 120)`, so `firstCc == 120` was accepted.
- `src/core/RemoteControls.cpp:173` `sendPage()` transmits `m_firstCc + knob` as a
  `MidiControlChange` for all eight knobs, so that page sends CC 120, 121, 122, 123, 124, 125, 126
  and 127 — All Sound Off, Reset All Controllers, Local Control, All Notes Off, Omni Off, Omni On,
  Mono Mode On and Poly Mode On. That is the reported symptom, at the reported caller.
- `src/core/RemoteControls.cpp:157` `decode()` accepts the mirror image: `controllerNumber() -
  m_firstCc` inside `0..7`, so an incoming CC 123 (All Notes Off) was applied as knob 3 and moved the
  device parameter the page showed.
- `src/core/ControlCommandsRemote.cpp:112` (before the fix) independently declared `first_cc` as
  `integerProperty(0, 120)`, so the agent surface advertised and accepted the same bad range; the
  handler passes it straight to the clamp (`ControlCommandsRemote.cpp:51-53`).

CC 120-127 are channel-mode messages by the MIDI specification, not controller values, so a page
cannot end past CC 119. `127 - Knobs + 1` forgot that the eight knobs span `Knobs - 1` CCs and that
the last ordinary controller is 119, not 127.

## The fix

One bound, shared by both paths:

- `include/RemoteControls.h:57-62` — `LastOrdinaryCc = 119` and
  `MaxFirstCc = LastOrdinaryCc - (Knobs - 1)` (112), with the reason in the comment.
- `src/core/RemoteControls.cpp:94` — `std::clamp(firstCc, 0, MaxFirstCc)` for direct C++ callers.
- `src/core/ControlCommandsRemote.cpp:112` — the command schema is
  `integerProperty(0, RemoteControls::MaxFirstCc)`, so `remote.connect` refuses 113-127 *and* the
  old 120 with `invalid_args` before the handler runs (`ControlRegistry.cpp:255-259`), and
  `ControlCommandsRemote.cpp:107` states the range in the description.
- `tools/mcp-zene-control/zene_control/commands_snapshot.json` — the committed snapshot of
  `control.commands_list` mirrors the two fields that moved for `remote.connect` (`first_cc.maximum`
  112, the description text). No id, group, requirement or reversibility class changed. I did not
  regenerate the snapshot from a live instance (that needs a running `zene`); I checked the JSON
  still parses and that the snapshot description is character-for-character the string the C++
  registers.

`sendPage()` and `decode()` did not need a second guard: both read `m_firstCc`, whose only writer is
`connect()`, so the invariant now holds on the wire in both directions.

## Regression test

`tests/src/core/MidiSurfaceInputTest.cpp:130` `remoteKnobsStayOffTheChannelModeControllers` (the
file of the `MidiSurfaceInput` base the remote page is built on; the per-file length ratchet
forbids growing `DeviceCopyTest.cpp`, where the `remote.*` commands are covered, past 500 lines —
see the first gate run below).

It drives, in this order:

- the command path: `remote.connect` with `first_cc` 113, 120, 127 and -1 is `invalid_args` and
  connects nothing (failure/exhaustion paths);
- the highest valid page: `first_cc` 112 is accepted and reported as 112, the default 16 and a
  mid-range 20 are unchanged, and reconnecting from 112 to 20 reconfigures the page (normal and
  reconfiguration paths);
- the direct-C++ path around the schema: `RemoteControls::connect(..., 120|127)` is clamped to 112,
  112 stays 112, 20 stays 20, -5 is clamped to 0;
- the decoder: from the clamped page, CC 112 is knob 0, CC 119 is knob 7, CC 120/123/127 are not
  knob turns, and a knob CC still decodes afterwards.

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-89.r1/logs`

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| First placement (DeviceCopyTest) build | `cmake --build build --target DeviceCopyTest -j4` | 0 | `build-1-red-test.log` |
| First placement, pre-fix run | `cd build/tests && ctest -R '^DeviceCopyTest$' --output-on-failure` | 8 | `test-1-red.log` (`FAIL! : DeviceCopyTest::remoteKnobsStayOffTheChannelModeControllers`, actual errorKind 0, expected 3) |
| Gates after the fix | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gate-1-feature-check.log` (`FAIL file-length NEW: new file over 500 lines: tests/src/core/DeviceCopyTest.cpp (519)` — my test pushed that file over the ratchet) |
| Final placement build | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-10-surface-test.log` |
| Final placement, with the fix | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 0 | `test-8-surface-green.log` |
| Save the product diff | `git diff -- include/RemoteControls.h src/core/RemoteControls.cpp src/core/ControlCommandsRemote.cpp > .../fix.patch` | 0 | `proof-4b-revert3.log` |
| Reverse it | `git apply -R .../fix.patch` | 0 | `proof-4b-revert3.log` |
| Rebuild without the fix | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-11-surface-reverted.log` |
| RED: run without the fix | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 8 | `test-9-surface-reverted.log` (`FAIL! : MidiSurfaceInputTest::remoteKnobsStayOffTheChannelModeControllers` at `MidiSurfaceInputTest.cpp(137)`: actual errorKind 0, expected 3; `0% tests passed`) |
| Reapply the fix | `git apply .../fix.patch` | 0 | `proof-4b-restore3.log` |
| Rebuild with the fix (`zene` plus the test) | `cmake --build build --target zene MidiSurfaceInputTest -j4` | 0 | `build-12-surface-restored.log` |
| GREEN: run with the fix | `ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 0 | `test-10-surface-restored.log` (`100% tests passed out of 1`) |
| Every other target that includes the changed header | `cmake --build build --target DeviceCopyTest DevicePanelTest -j4` | 0 | `build-13-includers.log` |
| Family (`remote.*` consumers, GUI path, the surface base) | `ctest -R '^(DeviceCopyTest\|DevicePanelTest\|MidiSurfaceInputTest)$' --output-on-failure` | 0 | `test-11-family.log` (3/3 passed) |
| Gates, final | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-4-feature-check.log` (8 PASS, `RESULT: PASS`) |
| Registration only | `bash tests/all-sources-reproduce.sh` / `bash tests/fork-sources-gate.sh` | 0 / 0 | `gate-2-all-sources.log`, `gate-3-fork-sources.log` |

The full pre-commit check before this report existed (`submit-1-preflight.log`) is expected to fail
on the missing report/commit; the post-commit run is quoted in `## Final state`. The early
`DeviceCopyTest` cycle (build-3/4/5/6, test-3/4/6/7) is the same red/green proof from the first
placement, kept in the log folder for the record.

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | `remote.connect` with the default 16 and with 20; direct `connect(..., 20)`; CC 112 and 119 decode as knob 0 and 7 |
| failure | `remote.connect` with `first_cc` 113, 120, 127, -1 → `invalid_args`, nothing connected |
| exhaustion | the highest allowed page, 112..119, is the boundary: 112 accepted, 119 is the last knob, 120 is refused/ignored |
| reconfiguration | `remote.connect` 112 → 20 keeps 20; `connect(..., 120)` → `connect(..., 20)` re-clamps independently |
| audio thread | nothing added to a realtime path: `connect()` and `state()` run on the UI thread, `decode()` is unchanged and the bound is a constant. No allocation, lock, wait or log added. |
| supported platforms | only `std::clamp` (already used at this site) and `static constexpr int` members (implicitly inline in C++17); no Qt-6-only API, no platform header, no `std::filesystem` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED
  `ctest -R '^MidiSurfaceInputTest$'` EXIT 8 (`test-9-surface-reverted.log`, the named slot fails at
  line 137: actual `errorKind` 0, expected 3). GREEN, same command, EXIT 0
  (`test-10-surface-restored.log`). The same slot also failed in its first home before the fix
  (`test-1-red.log`, EXIT 8) and passed there after it (`test-2-green.log`, the slot PASS while the
  unrelated no-effect case failed in that build before its plugins were built).
- **The test is deterministic.** No sleeps, timers or threads: the values are injected as literals
  (`first_cc` 112/113/120/127/-1; CC 112/119/120/123/127), and the MIDI-thread → UI-thread handoff
  uses `MidiSurfaceInput::drainPending()` (`include/MidiSurfaceInput.h:103`), the documented seam
  that drains the lock-free inbox synchronously instead of waiting for the 15 ms timer. The engine is
  `Engine::init(true)` with the dummy device, torn down by `EngineForOneSlot` on every exit path.
- **The fix is at the cause and complete.** One constant (`RemoteControls::MaxFirstCc`) feeds the
  clamp (`src/core/RemoteControls.cpp:94`) and the command schema
  (`src/core/ControlCommandsRemote.cpp:112`); the decoder reads the same `m_firstCc`
  (`src/core/RemoteControls.cpp:157`), so input and output cannot disagree. Callers of
  `RemoteControls::connect`: `ControlCommandsRemote.cpp:51` (the command, schema and clamp now
  agree) and the tests. The other path into the page, `followSelection` → `setTarget` →
  `sendPage`, uses the same member and is unchanged. Sibling commands in the touched command file:
  `remote.connect` (fixed), `remote.disconnect` (has no `first_cc`), `remote.target` (target and
  follow only), `remote.page` (page index only), `remote.state` (reports the clamped `first_cc`,
  `RemoteControls.cpp:191`). None of them writes or re-advertises the old range.
- **No collateral damage.** `first_cc` is session state, never written to a project file: nothing in
  the save/load path reads `RemoteControls`, so old projects load exactly as before. Values 0..112
  behave exactly as they did (the test asserts 16, 20 and 112 are stored unchanged, and -5 still
  clamps to 0); only 113..120 change behaviour, and those were the defect. The command is
  non-mutating (`ControlReversibilityTableDevices.cpp:60-62`) and this fix adds no journal step and
  no command id.
- **Sibling commands in the command file I changed** (`remote.*`, all in
  `src/core/ControlCommandsRemote.cpp`): `remote.connect` — the fixed path, schema and clamp now both
  bound `first_cc` to 112. `remote.disconnect` — takes no `first_cc` and only resets the surface.
  `remote.target` — sets the target and `follow`, never `first_cc`. `remote.page` — only the page
  index (0..1024, clamped to the pages there are), which is independent of the CC bound.
  `remote.state` — reads `m_firstCc` and now reports 0..112 (`RemoteControls.cpp:191`); it writes
  nothing. All five stay non-mutating and keep their reversibility classes
  (`ControlReversibilityTableDevices.cpp:60-66`).
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED. The pre-fix code is cited
  above (`RemoteControls.cpp:94` at base `3436a808b`, `ControlCommandsRemote.cpp:112`).

## Final state

- `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p18-89` — every checked
  item PASS (commits on the branch, working tree clean, report, tests changed, gates), no FAIL
  (`submit-3-final.log`, EXIT 0).

## Other findings

- The lane's build guard refuses configuration (`cmake -S . -B build` → exit 97, "configuring is the
  parent's job; the lane build tree is already configured"), so a *new* ctest target cannot be
  registered here: `cmake --build build --target RemoteControlsTest` → exit 2, "No rule to make
  target" (`build-7-newtest.log`, `build-8-configure.log`). The regression test therefore lives in
  the existing `MidiSurfaceInputTest` target instead of a new `RemoteControlsTest.cpp`.
- `DeviceCopyTest::aChainIsBypassedAndCleaned` failed in this build tree until the built-in effect
  plugins were built (`test-1-red.log`, `test-2-green.log`: "this build loads no effect"); after
  `cmake --build build --target DeviceCopyTest DevicePanelTest` the whole family passes
  (`test-11-family.log`). Environment, not this change.
- Not fixed here: `RemoteControls` has no `close()` on `Engine::destroy()` (unlike `McuSurface`),
  so a connected remote surface can outlive the MIDI client. Unrelated to this finding.
