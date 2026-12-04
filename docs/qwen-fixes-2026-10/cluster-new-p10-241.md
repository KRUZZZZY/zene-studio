FALSE-POSITIVE

# Cluster new-p10-241: "the dummy MIDI client can report the clock as ready"

Branch `bugs/qwen-new-p10-241`, base `8e48d6bd35`. Finding: BUG 5, "The dummy MIDI client can report the clock as
ready", `src/core/MidiClock.cpp:221` (historical line numbers), confidence medium, tier `new:needs_context`.

## The code the finding points at, as this branch has it

- `src/core/MidiClock.cpp:250-268` (`masterPortReady()`): false when there is no output port or it is disabled
  (`:253`); **true for any raw client** (`:258-261`, `if (midi->isRaw()) { return true; }`); otherwise true only
  when one of the port's writable destinations is subscribed (`:262-267`).
- `src/core/MidiClock.cpp:167-232` (`setMasterEnabled()`): refuses only when `client()` is null (`:174-184`) or the
  client cannot take an output port (`:185-194`); any non-null client is accepted, which is what the finding
  reports.
- `include/MidiDummy.h:41-61`: the dummy's `name()` is "Dummy (no MIDI support)", `probeDevice()` is empty and
  `sendByte()` discards the byte, so no byte it is handed leaves the machine. The finding's factual observation is
  correct.
- `src/core/AudioEngine.cpp:802-806`: a render-only engine (every headless run and every `Engine::init(true)` test)
  installs `MidiDummy`, and `tryMidiClients()` falls back to it when no backend opens
  (`src/core/AudioEngine.cpp:2414-2429`). The dummy is not an accident: it is the client a no-MIDI build has.

## Why the reported value is the intended contract, not a defect

1. **`port_ready` is published as a subscription report, not a delivery claim.**
   `src/core/ControlCommandsClock.cpp:248-250` (the text `clock.get_state` carries in
   `tools/mcp-zene-control/zene_control/commands_snapshot.json:6844`) defines it as "the port it sends on and
   **whether that port is subscribed to a client destination**". `include/MidiClock.h:323-324` says the same:
   "True when an output port exists AND it is subscribed to a client port."
2. **The raw rule is stated, and names the dummy.** `include/MidiClock.h:325-332`: "A RAW client (ALSA Raw-MIDI,
   JACK, OSS, sndio, the dummy) has ONE device and no destination ports to name, so any name is accepted there:
   that is the rule `masterPortReady()` already applies to a raw port". The implementation is the sentence beside
   it (`src/core/MidiClock.cpp:254-260`). The finder read the same branch; the disagreement is about what the
   field means, and the field's own documentation says "subscribed", not "delivered".
3. **The delivery limit the finding describes is stated in the product's docs, next to this feature.**
   `docs/KNOWN-LIMITATIONS.md:1300-1302`: "**the bytes reach a MIDI device only where a real backend is open** — a
   headless run reports what the engine PRODUCED (the message counters and the bounded monitor `clock.get_state`
   returns ...), NOT what an external instrument received". `clock.get_state` carries exactly those
   (`src/core/MidiClockState.cpp:75-89`: `emitted_total`, `emitted`, `last_emitted`, `monitor`).
4. **The no-device fact is reported, by the command that owns it.** `midi.device_list` returns `client`
   (`src/core/ControlCommandsSettings.cpp:414-430`) and its own description says: "With no MIDI backend open the
   client is the dummy one and both port lists are empty, which is reported as such rather than as an error"
   (`:414-417`). So "no output device" is already answerable from the agent surface; it is simply not what
   `master.port_ready` is for.
5. **`setMasterEnabled()` accepting any non-null client is the documented contract, and the dummy is the intended
   fallback client.** `include/MidiClock.h:308-311`: it "Answers false ... when the engine has no MIDI client to
   send through" — the absence of a client, not the capability of the client. `include/MidiDummy.h:41-49` exists so
   an engine without MIDI still runs, and `src/core/MidiClock.cpp:167-232` creates its output port on it.

## What the proposed fix would change outside the bug (checked, not assumed)

The proposed change is that the dummy "reports the master as unavailable". Every consumer of
`masterPortReady()` was read:

| Consumer | file:line | what a flipped value does |
|---|---|---|
| `clock.master_set` reply / `clock.get_state` | `src/core/MidiClockState.cpp:73`, `src/core/ControlCommandsClock.cpp:295` | the reply's own `port_ready` becomes false on every no-MIDI machine |
| Edit > MIDI Clock status line | `src/gui/MidiClockMenu.cpp:187-199` | "Clock sending" becomes "Clock sending, no output port" — a text that is wrong in the other direction, because the port exists |
| `session.record_slot {clock_sync:true}` | `src/core/ControlCommandsSessionAudioRecord.cpp:186-200` | `clockSyncProblem()` refuses the take: clock-synced recording stops working on every machine with no MIDI backend, which is a behaviour change in another feature, not a report change |
| tests that pin today's behaviour | `tests/src/core/SessionAudioRecordTest.cpp:104-112` (`MasterOn`) and its seven `clock_sync` slots at `:305, :348, :379, :427, :452, :480, :518`; `tests/src/core/MidiClockCaptureOutputTest.cpp:361-381` (`aRawClientKeepsANameItHasNoDestinationsFor`) | they run on `Engine::init(true)`, i.e. on the dummy (`AudioEngine.cpp:805-806`), and pass only while the dummy reads ready; `:361-365` states the raw/dummy rule as the contract |

Two of those are not cosmetic: the recording refusal and the seven pinned slots. Making the dummy un-ready also
needs something this lane does not have — a way to give the engine a *device-capable* client inside a test.
`MidiClock::swapClientForTesting()` swaps the clock's own pointer only (`include/MidiClock.h:388-390`), while
`setMasterEnabled()`/`outputPort()` build the port on `Engine::audioEngine()->midiClient()`
(`src/core/MidiClock.cpp:143-165`), and `AudioEngine` has no setter (`include/AudioEngine.h:290-298`). So the
honest fix here is not "flip the flag": it is a new engine test seam plus a decision to refuse clock-synced takes
on a no-MIDI build — an owner decision, not a bug fix.

## Test matrix (what a fix would have to satisfy; this branch adds no test because nothing changes)

| Path | Case | Where it lives today |
|---|---|---|
| normal | an enabled master on a real backend reports ready (`port_ready:true`) | `MidiClockCaptureOutputTest::anUnknownMasterDestinationIsRefusedRatherThanEnabled`, second half (`:347-358`) |
| failure | a destination the client does not offer is refused (`not_found`), nothing applied | same slot, first half |
| exhaustion | none on this path: no buffer, counter or queue is involved in `masterPortReady()` | — |
| reconfiguration | switching destination unsubscribes the old one; undo replays the subscription | `MidiClockTest::changingTheClockDestinationUnsubscribesTheOldOne`, `::masterRedoKeepsThePortTheCallKept` |
| raw/dummy | the dummy keeps a name and its port stays enabled | `MidiClockCaptureOutputTest::aRawClientKeepsANameItHasNoDestinationsFor` (`:366-381`) |
| audio thread | nothing: `masterPortReady()`, `setMasterEnabled()`, `stateJson()` are control-thread calls; the render path only sends | `src/core/MidiClock.cpp:250-268` read in full |
| platforms | no new API: `bool`/`QString` only, nothing Qt-6-only | — |
| saved data | nothing persisted by this path; no project field | `src/core/MidiClockState.cpp` is read-only |

## Commands run in this session (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-241.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build | `timeout 2700 cmake --build build --target zene SessionAudioRecordTest MidiClockCaptureOutputTest -j4` (from the worktree) | **0** | `build-1.log` |
| the two tests that pin this behaviour | `cd build/tests && timeout 2400 ctest -R '^(SessionAudioRecordTest\|MidiClockCaptureOutputTest)$' --output-on-failure` | **0** (2/2 passed) | `test-1.log` |
| gates, base tree | `timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log` — every row PASS, `RESULT: PASS` (0 changed files) |
| gates, with this report | the same command | **0** | `gates-2.log` — every row PASS, `RESULT: PASS` (1 changed file) |
| completion check | `timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-241` | **0** | `submit-1.log` — `RESULT: PASS - submit`, no FAIL row |

`test-1.log` is the evidence that the current value is load-bearing, not an oversight: on the fix branch the
render-only engine is the dummy (`Engine::init(true)`, `tests/src/core/SessionAudioRecordTest.cpp:139`), and its
`clock_sync` pairs pass, which requires `MidiClock::masterPortReady()` to be true on the dummy through the raw
branch at `src/core/MidiClock.cpp:260`. `MidiClockCaptureOutputTest::aRawClientKeepsANameItHasNoDestinationsFor`
(`:366-381`) additionally pins the dummy as an accepted clock client, and also passed.

Re-run on the committed tree at `7742b28dbe` (this report is the only file the branch adds):
`timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT **0**
(`gates-3.log`, every row PASS, `RESULT: PASS`) and
`timeout 2400 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-241`
EXIT **0**, `RESULT: PASS - submit`, no FAIL row (`submit-2.log`). The sentence you are reading was added after
those two runs; it is the only change since, and the same two checks were run once more on the final commit so
the tree a reviewer opens is one they passed on.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** Not applicable: no product
  change is made. The verdict is FALSE-POSITIVE, so the closure is a claim-only one (`submit_check.py` accepts it
  as "claim-only closure: independent QA must verify its cited code/contract"). Nothing was weakened: no test,
  assertion, gate or ratchet is touched, and `gates-1.log` (base tree, 0 changed files) and `gates-2.log` (with
  this report) both show every gate PASS, `RESULT: PASS`, EXIT **0**. `submit-1.log` ends `RESULT: PASS - submit`,
  EXIT **0**, with no FAIL row.
- **The test is deterministic.** No test was added. The two runs cited above are the existing deterministic tests
  that pin the behaviour, run once in this session (`test-1.log`, `EXIT=0`).
- **The fix is at the cause and complete.** No fix. The check performed instead was completeness of the *reason*:
  every consumer of `masterPortReady()` was read (table above: `MidiClockState.cpp:73`,
  `MidiClockMenu.cpp:187-199`, `ControlCommandsSessionAudioRecord.cpp:186-200`) plus both pinned tests, and every
  producer of the value (`MidiClock.cpp:250-268`) and every client-side fact (`MidiDummy.h:41-61`,
  `AudioEngine.cpp:805-806`, `ControlCommandsSettings.cpp:414-430`) before concluding the value is intended.
- **No collateral damage.** No limit or check was added, so no caller can be newly rejected. If the strict reading
  were implemented instead, the concrete collateral is the table above: `clock_sync` takes refused on a no-MIDI
  build and seven green `SessionAudioRecordTest` slots red.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** The intended contract is carried, in the tree, by `include/MidiClock.h:323-332` (readiness = an enabled
  port, with the raw-client rule that names the dummy), `src/core/ControlCommandsClock.cpp:248-250` and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json:6844` (`port_ready` = "whether that port is
  subscribed to a client destination"), and `docs/KNOWN-LIMITATIONS.md:1300-1302` (bytes reach a device only where
  a real backend is open; a headless run reports what the engine produced). The behaviour is not accidental: it is
  what `src/core/MidiClock.cpp:254-260` documents and what `tests/src/core/MidiClockCaptureOutputTest.cpp:361-365`
  pins. The dummy's own identity and the empty port lists are reported by `midi.device_list`
  (`src/core/ControlCommandsSettings.cpp:414-430`), so "there is no output device" is answerable without changing
  this field.

## Other findings

1. **Two descriptions of one field disagree.** `tests/control-clock-commands.py:307` calls `port_ready` "whether
   its port can actually emit", while the command's own description (`src/core/ControlCommandsClock.cpp:249`) and
   the header (`include/MidiClock.h:323`) say "subscribed". The test only asserts the JSON type
   (`:307-309`), so nothing enforces the stricter wording; the command description and the header are the
   published contract. Not changed here — the sentence is another lane's test prose and rewording it would not
   alter behaviour.
2. **The comment at `src/core/MidiClock.cpp:254` ("the dummy ... writes to its one device") is literally false for
   `MidiDummy`**, whose `sendByte()` is empty (`include/MidiDummy.h:59-61`) and whose `probeDevice()` is empty
   (`:47-50`). The classification (`MidiDummy : MidiClientRaw`) and the behaviour are right; the rationale
   sentence lumps the dummy in with the device-backed raw clients. A comment-only correction, unrelated to any
   behaviour, and not made here (this lane changes no product file).
3. **UX, not a defect:** on a no-MIDI box the Edit > MIDI Clock line reads "Clock sending" while nothing can leave
   the machine (`src/gui/MidiClockMenu.cpp:192-199`). A third branch naming the dummy backend would be an
   improvement, but it is a new feature of the status line, it would need the running client in
   `clock.get_state`, and it is not what this finding reports (which is the value of `port_ready`).
