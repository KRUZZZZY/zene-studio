FIXED

# Cluster new-p12-199 — "any channel" input sent the page feedback on channel 0

## Decision: REAL

The finding is true on this branch. The reported line 171 is the `value` line of `sendPage()`; the
feedback write it describes is the next line, `:172`, in the same function (the pre-fix file has
197 lines and `sendPage()` starts at `:163`; quoted from `git show HEAD:src/core/RemoteControls.cpp`):

- `src/core/RemoteControls.cpp:172` (before the fix)
  `send(MidiEvent(MidiControlChange, static_cast<int8_t>(std::max(0, m_channel)), ...)`.
  With `m_channel == -1` ("any") `std::max(0, -1)` is `0`, so all eight page CCs went out on
  channel 0 whatever channel the controller used.
- `src/core/RemoteControls.cpp:159` (before the fix) `*out = RemoteTurn{knob, event.controllerValue()};`
  and `include/RemoteControls.h:37-41` (before the fix) `struct RemoteTurn { int knob; int value; }`:
  the channel the CC arrived on was decoded and thrown away, so nothing downstream could use it.
- The contract the code states: `include/RemoteControls.h:44-45` "A controller's eight knobs (CCs
  'first_cc' .. 'first_cc' + 7 on one MIDI channel, or any channel)" and
  `src/core/ControlCommandsRemote.cpp:106` "'channel' (0-15; any when left out)". When the channel is
  left out the surface accepts the controller's channel - so the answer belongs on that channel, and
  a controller listening on channel 9 ignores channel 0.

Reproduced before any product change: `remote.connect` with an output and no `channel`, a CC on
channel 9 applied (`events_in` grows), then `remote.page`: the recording MIDI client is handed
`0 0 0 0 0 0 0 0` (`test-1-red.log`, `test-11-4b3-red.log`).

**Sibling of the same cause, measured in the same test: the port's own out-event filter.** A
`MidiPort` starts at output channel 1 (`src/core/midi/MidiPort.cpp:64`, 1-based, i.e. MIDI channel
0), and `MidiPort::processOutEvent` (`src/core/midi/MidiPort.cpp:206`) hands the client only an
event whose channel is that one, or any of them when it is 0 ("--"). So with a *configured* channel
(`remote.connect "channel": 5`) the feedback on channel 5 was dropped inside the port and never
reached the MIDI client at all: the same test slot saw zero events (`""`) before the fix. Sending
the retained channel without pointing the port at it would have made the any-channel case worse (no
feedback instead of wrong-channel feedback), so both halves are part of the one cause.

## The fix

| file:line | what it now does |
| --- | --- |
| `include/RemoteControls.h:41` | `RemoteTurn` carries the wire channel (0..15) the CC arrived on. |
| `src/core/RemoteControls.cpp:160` | `decode()` fills it, clamped into `0..MidiChannelCount-1` (still the MIDI thread: two more ints in a stack struct, no allocation, no lock). |
| `include/RemoteControls.h:87-94` | `apply()` (UI thread, from `MidiSurfaceInput::drain`) records that channel when `m_channel < 0`; a configured channel is never overridden. |
| `include/RemoteControls.h:102`, `:111` | `feedbackChannel()` = the configured channel, or the channel of the last knob turn (0 until one arrives - the pre-fix answer, preserved). |
| `src/core/RemoteControls.cpp:184` | `sendPage()` sends on `feedbackChannel()` instead of `std::max(0, m_channel)`. |
| `src/core/RemoteControls.cpp:95-96`, `:164-172` | `connect()` calls `configureFeedback()` after `open()`: the surface's port is pointed at `m_channel + 1` (configured) or 0 ("--", every channel - the retained channel varies per controller). |
| `include/MidiSurfaceInput.h:90` | `port()`: the port the surface opened, or nullptr when there is none (no engine). |
| `include/MidiPort.h:155-167` | `pointOutputChannelAt(oneBased)`: the same assignment `setOutputChannel()` makes, with `journal = false`. The port is built by `MidiSurfaceInput::open()` for the session only (parent `nullptr`, no project holds it), so a journal step for it would be an undo that changes nothing; `remote.connect` stays `NotMutating` (`src/core/ControlReversibilityTableDevices.cpp:60`). |
| `tests/upstream-modifications.txt` (last line) | `include/MidiPort.h` is an inherited file: the change is registered with its reason. The other changed product files are fork-NEW and were already listed. |

Callers and siblings checked: `sendPage()` has two callers (`setTarget` :110, `setPage` :137), both
on the UI thread and both now on the same `feedbackChannel()`; `decode()` and `apply()` have one
caller each (`MidiSurfaceInput::processInEvent` / `drain`); `RemoteTurn` is used only by this class;
the other `MidiSurfaceInput` (LaunchBindings) is untouched - the base only gained an accessor - and
`MidiController`'s own LED feedback (`src/core/midi/MidiController.cpp:190-214`) already points its
port at the channel it transmits on, the same design, and is unchanged. No command id, schema,
description or reversibility entry changed.

## Regression test

`tests/src/core/MidiSurfaceInputTest.cpp` (the file of the `MidiSurfaceInput` base the remote page is
built on, where the `remote.*` area is already tested):

- `:262` `remoteFeedbackFollowsTheAnyChannelKnobTurn` - no knob yet: the page's eight CCs 16..23 go
  out on channel 0 (the pre-fix answer, kept); a knob on channel 9: `9 9 9 9 9 9 9 9`; a later knob
  on channel 3: `3 3 3 3 3 3 3 3`.
- `:288` `remoteFeedbackUsesTheConfiguredChannel` - `"channel": 5` with a knob on channel 5: eight CC
  16..23 on channel 5 reach the MIDI client (before the fix: none at all).
- `:302` `remoteFeedbackLeavesTheUndoHistoryAlone` - `remote.connect` + a page leaves
  `control.undo_depth` unchanged, and the feedback did happen (eight events).
- `:315` `remoteFeedbackAtTheTopChannel` - the last wire channel, as an any-channel turn and as a
  configured channel (port channel = 16, the model's maximum).
- `:186-197` (the existing `openWithoutAudioEngineLeavesSurfaceClosed`) also pins that
  `RemoteControls::connect` without an engine opens no port, so pointing the feedback at a channel is
  a no-op rather than a null dereference.

It reads the feedback at the MIDI client boundary: the test finds the surface's own port in the
client's assignment memory (`MidiClient::reconnect().assignments()`, filled by
`MidiPort::subscribeWritablePort`) and points it at a recording client with the existing
`MidiPort::rebindClientForTest` seam; the knob CCs are injected with `processInEvent` and applied by
the documented `drainPending()` UI-thread seam - no timer, no sleep, no thread.

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | any-channel knob on 9 → page on 9; configured channel 5 → page on 5; both with the page's eight CCs 16..23 (`remoteFeedbackFollowsTheAnyChannelKnobTurn`, `remoteFeedbackUsesTheConfiguredChannel`) |
| failure | a knob on a channel the configured `channel` refuses is not decoded (`decode`, :157) and the page still goes out on the configured channel; with no turn yet the any-channel case still answers on 0, the pre-fix behaviour |
| exhaustion / boundary | channel 15 both ways (`remoteFeedbackAtTheTopChannel`); the wire channel is clamped at `decode` (`:160`) and the port channel at `MidiPort::pointOutputChannelAt` (`0..MidiChannelCount`, 16 is the configured maximum) |
| reconfiguration | a later turn on channel 3 replaces channel 9 (`remoteFeedbackFollowsTheAnyChannelKnobTurn`); `remote.connect` replaces the surface and points the new port again (`connect()` → `configureFeedback()`) |
| audio thread | nothing added to a realtime path: `decode()` is the MIDI-thread function and only fills a stack struct (two more ints + a clamp); `apply()`, `sendPage()` and `configureFeedback()` run on the UI thread (`MidiSurfaceInput::drain`'s timer / the command handler). No allocation, lock, wait, log or signal added. No TSan on this box: this is the design argument, not a measured one. |
| supported platforms | only `std::clamp`/`std::max` (already used in these files), no Qt-6-only API, no platform header, no `std::filesystem`, no POSIX absolute-path test; the test uses QtTest and existing seams only |

## Commands and exit codes (copied from the logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-199.r1/logs`

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build (test added, product untouched) | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-1-red-test.log` |
| RED run | `cd build/tests && ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 8 | `test-1-red.log` (`channelsOf` actual `0 0 0 0 0 0 0 0`, expected `9 9 9 9 9 9 9 9`; actual `""`, expected `5 5 5 5 5 5 5 5`; 0 events, expected 8) |
| GREEN build | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-2-green-test.log` |
| GREEN run | `cd build/tests && ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 0 | `test-2-green.log` (1/1 passed) |
| `zene` + family build | `cmake --build build --target zene DeviceCopyTest DevicePanelTest -j4` | 0 | `build-3-zene-family.log` |
| family run | `cd build/tests && ctest -R '^(MidiSurfaceInputTest\|DeviceCopyTest\|DevicePanelTest)$' --output-on-failure` | 0 | `test-3-family.log` (3/3) |
| 4b: save the product diff | `git diff -- include/MidiPort.h include/MidiSurfaceInput.h include/RemoteControls.h src/core/RemoteControls.cpp > .../fix.patch` | 0 | `proof-4b3-revert.log` |
| 4b: reverse it | `git apply -R .../fix.patch` | 0 | `proof-4b3-revert.log` |
| 4b: rebuild without the fix | `cmake --build build --target MidiSurfaceInputTest -j4` | 0 | `build-11-4b3-red.log` |
| 4b RED: run without the fix | `cd build/tests && ctest -R '^MidiSurfaceInputTest$' --output-on-failure` | 8 | `test-11-4b3-red.log` (`Totals: 6 passed, 4 failed`; the four slots above fail; `0% tests passed`) |
| 4b: reapply the fix | `git apply .../fix.patch` | 0 | `proof-4b3-restore.log` |
| 4b GREEN build (`zene` plus every family target) | `cmake --build build --target zene MidiSurfaceInputTest DeviceCopyTest DevicePanelTest -j4` | 0 | `build-12-final.log` (`Built target zene`, and the three tests) |
| 4b GREEN run (the family) | `cd build/tests && ctest -R '^(MidiSurfaceInputTest\|DeviceCopyTest\|DevicePanelTest)$' --output-on-failure` | 0 | `test-12-final-family.log` (3/3 passed) |
| Gates, final | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-3-feature-check.log` (8 rows PASS, `RESULT: PASS`) |

The same red/green cycle was run twice more while the test grew (`test-4`/`test-5`, `test-8`/`test-9`
with the earlier content); the cycle quoted above is the one with the test file as committed.

## Other findings

- The other `MidiSurfaceInput` (the launcher's `LaunchBindings`) shares the port built by
  `MidiSurfaceInput::open`, which starts at output channel 1, so its LED write would be filtered by
  `MidiPort::processOutEvent` on any channel but 0. I did not check which channel that path writes,
  and I did not change it.
- `remote.state` reports the configured `channel` but not the channel the feedback actually goes out
  on; an agent can only observe it at the port. Left unchanged to keep the command's result shape
  stable.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED:
  `git apply -R fix.patch` EXIT 0 (`proof-4b3-revert.log`), rebuild EXIT 0 (`build-11-4b3-red.log`),
  `ctest -R '^MidiSurfaceInputTest$'` EXIT 8 (`test-11-4b3-red.log`: 4 slots fail, `Totals: 6 passed,
  4 failed`). GREEN: `git apply fix.patch` EXIT 0 (`proof-4b3-restore.log`), rebuild EXIT 0
  (`build-12-final.log`), same ctest (the family) EXIT 0 (`test-12-final-family.log`, 3/3). The first
  RED run before any product change is `test-1-red.log` EXIT 8.
- **The test is deterministic.** No wall clock, sleeps or threads: the CCs are injected as literals
  through `processInEvent`, the MIDI-thread → UI-thread handoff uses the documented
  `MidiSurfaceInput::drainPending()` seam, the events are read synchronously from a recording
  `MidiClient` the port is pointed at with `MidiPort::rebindClientForTest`, and the engine is
  `Engine::init(true)` torn down by the existing `EngineForOneSlot` guard (the rig's destructor
  releases the surface before the recording client dies).
- **The fix is at the cause and complete.** The value that decides the feedback channel is computed
  in one place (`feedbackChannel()`) and used by `sendPage()`; the port's filter is configured from
  the same two inputs in `configureFeedback()`; both are called from the one factory `connect()`.
  Callers/siblings listed under "The fix" above: two `sendPage()` callers, one `decode()` and one
  `apply()` caller, the launcher surface (unchanged), `MidiController`'s LED path (unchanged, same
  design), and no command file touched (so no command id, schema or reversibility class moved).
- **No collateral damage.** The port `configureFeedback()` touches is the one `MidiSurfaceInput::open`
  builds for this surface: `parent = nullptr`, in no project, never saved or loaded, so no project
  file, old or new, sees it; the new `MidiPort::pointOutputChannelAt` is unused by every other
  caller, and `MidiPort::setOutputChannel` keeps its journalling for every project port. I did not run
  a project save/open round-trip: nothing in `Song`, `MidiPort::saveSettings`/`loadSettings` or any
  other serialization path changed (the only inherited file touched is `include/MidiPort.h`, which
  gained one inline method). The journalling-free write keeps `remote.connect`'s declared
  `NotMutating` honest: the journalled setter goes through `AutomatableModel::setValue` with
  `journal = true` (`src/core/AutomatableModel.cpp:507`), so this assignment uses the overload with
  `journal = false` (`include/MidiPort.h:166`), and the test compares `control.undo_depth` before and
  after. The channel is clamped into 0..15, which is MIDI's whole wire range for every controller, so
  no legitimate channel is rejected; the clamp applies to the feedback channel only, not to which CCs
  `decode()` accepts, and the configured-channel path keeps the pre-existing `std::max(0, m_channel)`.
- **Verdict item (ALREADY-FIXED / FALSE-POSITIVE evidence).** Not applicable: the verdict is FIXED,
  and the pre-fix code that shows the defect is `git show HEAD:src/core/RemoteControls.cpp` line 172
  (`std::max(0, m_channel)`) quoted at the top.
