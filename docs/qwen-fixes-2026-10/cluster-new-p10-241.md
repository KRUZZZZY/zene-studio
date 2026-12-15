FIXED

# Cluster new-p10-241: the dummy MIDI client reported the clock as ready

Branch `bugs/qwen-new-p10-241`, base `8e48d6bd35`. Finding: BUG 5, "The dummy MIDI client can report the clock as
ready", `src/core/MidiClock.cpp:221` (historical line numbers), confidence medium, tier `new:needs_context`. Round 1
of this lane returned FALSE-POSITIVE and was sent back: the reviewer was right, and this round fixes the defect.

## Verdict and root cause

REAL. `MidiClock::masterPortReady()` (`src/core/MidiClock.cpp:250-271`) treated `isRaw()` as "this client has a
device": any raw client with an enabled port was ready. `MidiDummy` inherits `MidiClientRaw`, and its `sendByte()`
discards every byte (`include/MidiDummy.h:59-61`) while `probeDevice()` is empty (`:47-50`) - there is no device. On
a build with no MIDI backend the engine installs exactly that client (`src/core/AudioEngine.cpp:802-806`, and
`tryMidiClients()`'s fallback at `:2414-2429`), so:

- `clock.get_state` and the `clock.master_set` reply reported `master.port_ready: true` with nothing able to leave
  the machine (`src/core/MidiClockState.cpp:73`, `src/core/ControlCommandsClock.cpp:295`); and
- `clockSyncProblem()` (`src/core/ControlCommandsSessionAudioRecord.cpp:186-200`) admitted a `clock_sync` take,
  arming a recording that claims to drive an external device's START/STOP with no device present.

Round 1 argued the value was the published "subscribed" contract. That reading does not survive its consumer:
readiness is the admission test for telling an external device to start and stop, so a client that cannot send must
not report it.

## The fix (at the cause)

| File | Change |
|---|---|
| `include/MidiClient.h:98-109` | new `virtual bool hasOutputDevice() const { return true; }` - whether a client can carry output to a device at all, which `isRaw()` cannot answer because the dummy shares raw with the device-backed clients. Comment says why. |
| `include/MidiDummy.h:57-61` | `hasOutputDevice()` override `false`: no device, `sendByte()` discards. |
| `src/core/MidiClock.cpp:250-271` | `masterPortReady()` asks it FIRST (`:254-259`): `if (midi != nullptr && !midi->hasOutputDevice()) { return false; }`, then keeps the raw-with-a-device rule and the sequencer subscription rule unchanged. A subscribed NAME on the dummy does not bypass it (the check is before the writable-port loop). |
| `include/MidiClock.h:323-334` | the contract text now says what the function does: false on a client with no device; the raw rule applies to raw clients that HAVE one, and naming no destinations (the dummy included) is about configuration memory, not readiness. |
| `src/core/ControlCommandsSessionAudioRecord.cpp:186-212` | the refusal now tells the two reasons apart: no output device says so and points at `settings.set audioengine/mididev` (what `midi.device_list` reports); a client that can send but has nothing subscribed keeps the existing "name the external synth's port" text. No new command, no schema change. |

Callers and siblings checked (grep over `src/`, `include/`): `hasOutputDevice()` has exactly these two product call
sites; `masterPortReady()` has exactly two consumers - the state report (`src/core/MidiClockState.cpp:73`, which the
Edit-menu line reads, `src/gui/MidiClockMenu.cpp:187-199`) and the clock-sync admission above. `setMasterEnabled`,
`restoreMaster`, `masterPortProblem` and `clock.master_set` are unchanged, so a recorded undo step still restores a
name, and `midi.device_list` (`src/core/ControlCommandsSettings.cpp:407-430`) is untouched. The other 42 `session.*`
commands (`session.record_slot_land/_status`, `stop_slot`, `launch_slot`, …) never read readiness or the client
capability; only `session.record_slot`'s `clock_sync` arm does, through `clockSyncProblem()`.

## Behaviour preserved (definition of done, item 4)

- **A raw client with a device stays ready**: ALSA Raw-MIDI, JACK, OSS and sndio all keep `hasOutputDevice() ==
  true` (base) and the raw branch, so an enabled port is ready there exactly as before -
  `MidiClockCaptureOutputTest::aRawClientWithAnOutputDeviceIsReportedReady`.
- **Destination names are unchanged**: the dummy still accepts and stores any name (`clock.master_set` answers ok,
  `masterPort()` and `masterSubscribedTo()` agree) - `MidiClockCaptureOutputTest::aRawClientKeepsANameItHasNoDestinationsFor`
  untouched and passing, plus the name half of the new dummy slot.
- **A sequencer client that offers a destination stays ready once it is the clock's client**: the existing slot keeps
  both halves and now reads the reply against the client the clock actually keeps
  (`anUnknownMasterDestinationIsRefusedRatherThanEnabled`).
- **No saved data changes**: nothing is persisted by this path; no project field, no save format, no command id,
  description or schema (`ControlCommandsSnapshot` passes unchanged).
- **Undo**: `clock.master_set` still records one step restoring the flag and the subscription; the refused clock-sync
  take records nothing (it returns before `control::addUndoStep`, as before).
- **Realtime**: nothing added to the audio thread - `hasOutputDevice()` is a constant query read from
  `masterPortReady()`/`clockSyncProblem()`, both control-thread; the render path (`emitMessage`/`emitPulses`) is not
  touched, so no allocation, lock, wait or log was added anywhere on it.

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal (device) | a raw client WITH a device reports ready, through the API and through `clock.get_state` | new `MidiClockCaptureOutputTest::aRawClientWithAnOutputDeviceIsReportedReady` |
| failure (no device) | the dummy is never ready - enabled port, then an explicitly subscribed name, and the `clock.master_set` reply - while the name is still stored | new `MidiClockCaptureOutputTest::theDummyClientIsNeverReportedReady` |
| the consumer | with the dummy, `session.record_slot {clock_sync:true}` is REFUSED, the message names the missing output device, and the recorder stays `idle` (nothing armed) | new `SessionAudioRecordTest::aClockSyncedTakeIsRefusedWhenTheClientHasNoOutputDevice` |
| device-capable feature path | the seven existing clock-sync slots keep every assertion, now through a raw client with a device (`MasterOn`) | `SessionAudioRecordTest` fixture, `:109-143` |
| GUI path into the same command | the grid's clock-synced steps entry still arms and lands the take, same assertions, fixture attaches the device client | `SessionGridRecordTest::theClockSyncedStepsEntryStartsAndStopsTheClockAndTheGridLandsTheTake` |
| reconfiguration | destination switching and undo/redo of the subscription unchanged | `MidiClockTest::changingTheClockDestinationUnsubscribesTheOldOne`, `::masterRedoKeepsThePortTheCallKept` (green) |
| exhaustion | none on this path: no buffer, counter or queue is involved; the check reads one bool | — |
| audio thread | control-thread queries only; the render path is untouched | `src/core/MidiClock.cpp:250-268` read in full |
| platforms | `bool` only, no Qt-6-only API, no new file; `MidiDummy` is compiled on every platform | — |
| saved data | nothing persisted; old projects load and render as before | `src/core/MidiClockState.cpp` is read-only |

Fixtures updated without weakening an assertion: `SessionAudioRecordTest::MasterOn` and
`SessionGridRecordTest`'s clock-synced slot now attach a `RawDeviceClient : MidiClientRaw` (raw, one device) through
the clock's own `swapClientForTesting()` seam after enabling, because the render-only engine's own client is the
dummy; and `anUnknownMasterDestinationIsRefusedRatherThanEnabled` keeps its accepted+subscribed half and asserts the
reply's readiness against both clients (false on the device-less dummy, true on the client that offers the
destination - two assertions where there was one).

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-241.r2/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `timeout 2700 cmake --build build --target zene MidiClockCaptureOutputTest SessionAudioRecordTest SessionGridRecordTest -j4` | **0** | `build-red-1.log` |
| **RED** (test only, product unfixed) | `cd build/tests && timeout 1800 ctest -R '^(MidiClockCaptureOutputTest\|SessionAudioRecordTest\|SessionGridRecordTest)$' --output-on-failure` | **8** | `test-red-1.log`: `theDummyClientIsNeverReportedReady` fails at `MidiClockCaptureOutputTest.cpp(413)` (`'!clock->masterPortReady()' returned FALSE`), `aClockSyncedTakeIsRefusedWhenTheClientHasNoOutputDevice` fails at `SessionAudioRecordTest.cpp(340)`; the device-path and the name slot pass, 2 of 3 binaries red |
| GREEN build | the same build command | **0** | `build-green-1.log` |
| GREEN run 1 | the same `ctest -R` | **8** | `test-green-1.log`: the two new slots pass; `anUnknownMasterDestinationIsRefusedRatherThanEnabled` fails at `:373` because the reply is now honestly false on the device-less client - the fixture was made consistent with the new contract (see above) |
| GREEN build 2 | the same build command | **0** | `build-green-2.log` |
| **GREEN** | the same `ctest -R` | **0** | `test-green-2.log`: 3/3 passed |
| family build | `timeout 2700 cmake --build build --target zene MidiClockTest MidiClockSourceTest MidiClockMenuTest SessionAudioRecorderTest -j4` | **0** | `build-family-1.log` |
| family run | `ctest -R '^(MidiClockTest\|MidiClockCaptureOutputTest\|MidiClockSourceTest\|MidiClockMenuTest\|MidiClockDocsGate\|MidiClockDocsGateSelfTest\|SessionAudioRecordTest\|SessionAudioRecorderTest\|SessionGridRecordTest\|ControlClockCommands\|ControlCommandsSnapshot)$'` | **0** | `test-family-2.log`: 11/11 passed (includes the live `ControlClockCommands` transcript and the `ControlCommandsSnapshot` canary) |
| Proof: save product patch | `git diff -- include/MidiClient.h include/MidiDummy.h include/MidiClock.h src/core/MidiClock.cpp src/core/ControlCommandsSessionAudioRecord.cpp > logs/fix.patch` | **0** | `fix.patch`, 127 lines |
| Proof: reverse | `git apply -R logs/fix.patch` | **0** | — |
| Proof: rebuild reversed | the same build command | **0** | `build-proof-red.log` |
| **Proof: RED again** | the same `ctest -R` | **8** | `test-proof-red.log`: the two new slots and the reply half fail, the raw-device and name slots pass |
| Proof: restore | `git apply logs/fix.patch` | **0** | — |
| Proof: rebuild fixed | the same build command | **0** | `build-proof-green.log` |
| **Proof: GREEN again** | the same `ctest -R` | **0** | `test-proof-green.log`: 3/3 passed |
| Gates | `timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` and, after the last comment fix, `gates-2.log`: every row PASS, `RESULT: PASS` |
| Final family run (after the last comment fix; the report text changed after it) | the family `ctest -R` above | **0** | `test-final-1.log`: 11/11 passed |

`build-1.log`/`test-1.log` in the round-1 log folder are the earlier evidence that these slots were green before the
change; this round's RED/GREEN pair above is the proof required by step 4b.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, run both ways
  this session: reverted (`git apply -R logs/fix.patch`, rebuild `build-proof-red.log` EXIT 0) the run is
  **EXIT 8** with `theDummyClientIsNeverReportedReady` at `MidiClockCaptureOutputTest.cpp(413)` and
  `aClockSyncedTakeIsRefusedWhenTheClientHasNoOutputDevice` at `SessionAudioRecordTest.cpp(340)`
  (`test-proof-red.log`); restored (`git apply logs/fix.patch`, rebuild `build-proof-green.log` EXIT 0) the same run is
  **EXIT 0**, 3/3 passed (`test-proof-green.log`).
- **The test is deterministic.** No wall-clock timing, sleep or race: both slots assert the value of pure queries on
  the clock (`masterPortReady()`, `clock.get_state`) and one command refusal; the device-capable path injects the
  client through the existing `MidiClock::swapClientForTesting()` seam (`include/MidiClock.h:388-390`) and the
  device-less path uses the engine's own client, asserted to be the dummy by `midiClientName() == MidiDummy::name()`.
  No thread, timer or device is waited for; the counters the fixture slots assert are the clock's own monitor.
- **The fix is at the cause and complete.** The cause is `isRaw()` standing in for "has a device"; the fix is a
  capability query answered by the one client that has none, asked before the raw rule, and every consumer of the
  value was walked (table above: state report, GUI line, clock-sync admission) with the admission message split so it
  names the real reason. Siblings listed by the pre-submit check are the 43 `session.*` commands; only
  `session.record_slot`'s `clock_sync` arm reads readiness (`ControlCommandsSessionAudioRecord.cpp:195` via
  `clockSyncProblem()` at `:187`), and every other one is unchanged.
- **No collateral damage.** Nothing persisted changed, so old projects load as before. The only callers that could be
  newly refused are clock-synced takes on a build with no MIDI output device - which is the defect, not a legitimate
  caller: on a client that has a device (every real backend, and the fixtures' `RawDeviceClient`) the same take still
  arms, proven by the seven green clock-sync slots and the grid slot. A destination name is still accepted and stored
  on every client.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable here: the verdict is
  FIXED. Round 1's FALSE-POSITIVE was withdrawn - the pre-fix reproduction is `test-proof-red.log` (EXIT 8) and the
  root cause is quoted above with file:line.
- **Completion check.** `timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> new-p10-241` → `RESULT: PASS - submit`, no FAIL row (`submit-1.log`, `submit-2.log`; the second run is
  on the committed tree after this section was extended).
- **Skip policy.** No test was skipped: no `QSKIP`, `QEXPECT_FAIL`, `GTEST_SKIP`, `pytest.skip`, `xfail` or `@skip`
  was added, and the only conditional in the new tests is an assertion.

## Other findings

1. **`ControlReversibilityTranscript` is red in this environment and predates this change.**
   `test-revtranscript-1.log`: it dies at `tests/control-reversibility-transcript.py:343` on
   `plugin.load` → `not_found: "the LADSPA host plugin 'ladspaeffect' is not in this build"`, before any clock
   command; this build tree has no LADSPA host plugin. It was red in the round-1 lane record too
   (`docs/qwen-fixes-2026-10/cluster-new-p8-151.md`, "Other findings" 2).
2. **The Edit > MIDI Clock line still says "sending, no output port"** on a device-less client
   (`src/gui/MidiClockMenu.cpp:196-197`). It is no longer a false claim of delivery, but "no output device" would say
   it better; that is a wording change to a GUI entry point, needs its own screenshot proof, and is outside this
   finding.
3. **`tests/control-clock-commands.py:307` calls `port_ready` "whether its port can actually emit".** With this fix
   that prose is finally true; before it, only the JSON type was asserted (`:307-309`), which is why the defect went
   unnoticed by that check. Not changed here.
