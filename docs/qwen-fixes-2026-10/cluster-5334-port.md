FIXED

5334-port: FIXED

# Cluster 5334-port: Lua MIDI output only logs messages

## Verdict and evidence

REAL. `LuaMidiOut::noteOn/noteOff` (`src/core/ScriptBindings.cpp:1170-1188`) queue a
`ScriptCommand::Type::EmitMidiNote`. On the branch base, its apply case in `ScriptEngine::applyCommand`
(`src/core/ScriptEngine.cpp:605-611` at base 8e48d6bd35) called only `logMessage("MIDI out: ...")`, and
no MIDI client ever received the note. The intended contract says otherwise:
- `docs/specs/AGENT-SURFACE-INVENTORY.md:170` and `:435`: `lmms.midiOut():noteOn()/noteOff()` is "exists,
  routed to the engine".
- `data/scripts/midi-router.lua:5-7`: "the transposed note is also sent to MIDI-out".

The log line is the documented "MIDI-out mirror" (`docs/LUA-API-STABILISATION.md:95`, `:269`), so it stays
byte-identical. `ScriptBindingsTest` still pins those exact strings and passes.

## Fix

- `src/core/ScriptMidiOut.cpp` / `include/ScriptMidiOut.h` (new) do the sending.
  - `ScriptMidiOut::send()` validates channel 0-15, key 0-127 and velocity 0-127.
  - It resolves the engine's MIDI client (`Engine::audioEngine()->midiClient()`, or a test seam).
  - It lazily creates one output-mode `MidiPort` named "Zene Script MIDI Out" on that client.
  - It sends the note through `MidiClient::sendFromNonAudioThread()`. That is the existing
    mutex-serialised off-audio output path the MIDI clock's capture sender uses (Q050-277,
    `include/MidiClient.h`). Using it means a script never becomes a second producer of the audio thread's
    `processOutEvent()` queue (ALSA seq is single-producer there).
- Reconfiguration: if the engine's client differs from the port's client, the old port is deleted and a
  new one is made on the new client. `~MidiClient` rebinds orphaned ports to the static dummy
  (`src/core/midi/MidiClient.cpp:38-45`), so a port whose client was destroyed is still safe to delete.
  At exit the port is intentionally not freed, following `MidiClock::outputPort()` (`src/core/MidiClock.cpp:149-165`).
- `MidiPort`'s constructor does not apply its `name` argument; only `setName()` names it on the client
  (`src/core/midi/MidiPort.cpp:149`). So the new port calls `setName()`, and the ALSA port is visible by
  name to external subscribers.
- `src/core/ScriptEngine.cpp`, `EmitMidiNote` case: the mirror log is kept, then one statement calls
  `ScriptMidiOut::sendReporting(...)`. That adds no branch to the grandfathered `applyCommand`. Only an
  out-of-range note logs one extra line (`MIDI out refused: chX keyY velZ is outside ...`), because only
  that refusal is something the script can fix. A client refusal is counted (`refusedCount()`) and not
  logged.
- Threading: `send()` runs on the apply side, the thread calling `processCommands()` (GUI / `--run-script`
  main / control-command thread), never the audio thread. Nothing new runs per audio period. The new mutex
  and allocations happen only on that apply thread. The audio thread never takes them. Local TSan does not run on this box, so this
  is reasoned from the call graph (`ScriptEngine::processCommands` -> `applyCommands` -> `applyCommand`,
  `src/core/ScriptEngine.cpp:453-472`), not measured.
- No control command was added. There is no undo impact: a MIDI note is not project state. Saved
  projects are untouched: the port is runtime-only and is never serialised.
- Known limit: raw clients (`MidiClientRaw`: ALSA raw-MIDI, OSS, MidiDummy) carry only System Real-Time
  bytes from a non-audio thread (`MidiClientRaw::processNonAudioOutEvent`, `src/core/midi/MidiClient.cpp:65-79`).
  A script note on those clients is refused and counted, not sent.

## Regression test

`tests/src/core/ScriptMidiOutTest.cpp` (ctest `ScriptMidiOutTest`) uses a non-raw recording `MidiClient`
installed through `ScriptMidiOut::setClientForTest`. Test matrix:
- normal: `aScriptNoteLeavesThroughTheMidiClient` checks note-on ch2 key67 vel111 then note-off on the
  script port, nothing on the audio path, and the mirror log unchanged.
- failure: `outOfRangeNotesAreRefusedAndNotSent` (4 bad values) and `aClientRefusalIsCountedNotSent`.
- reconfiguration: `aNewClientGetsAFreshPort` checks that a new client gets a fresh port and the old
  client gets nothing more.
- exhaustion: the off-audio queue refusing is the same `false` return as `aClientRefusalIsCountedNotSent`.
- audio thread: the recording client asserts `audioPathCalls == 0`.
- platform: the code is plain C++20/Qt with no Qt-6-only API, and the test needs no device.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5334-port.r6/logs`)

| # | Command | EXIT |
|---|---|---|
| 01 | `cmake --build build --target zene ScriptMidiOutTest ScriptBindingsTest ScriptEngineTest -j4` (first try; the target was not yet generated, `No rule to make target 'ScriptMidiOutTest'`; rerun into the same log) | 2, then 0 |
| 02 | `ctest -R 'ScriptMidiOutTest\|ScriptBindingsTest\|ScriptEngineTest'` (before the `setName()` fix: displayName `""`) | 8 |
| 03 | `cmake --build build --target zene ScriptMidiOutTest ScriptBindingsTest ScriptEngineTest -j4` | 0 |
| 04 | `cd build/tests && ctest -R 'ScriptMidiOutTest\|ScriptBindingsTest\|ScriptEngineTest' --output-on-failure`: ScriptBindingsTest Passed, ScriptMidiOutTest Passed, ScriptEngineTest Failed (pre-existing, see below) | 8 |
| 4b-red | `git diff -- src/core/ScriptEngine.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 05 | `cmake --build build --target zene ScriptMidiOutTest ScriptEngineTest -j4` | 0 |
| 06 | `cd build/tests && ctest -R 'ScriptMidiOutTest\|ScriptEngineTest' --output-on-failure`: ScriptMidiOutTest `Totals: 2 passed, 4 failed` (all four slots FAIL) | 8 |
| 4b-green | `git apply .../logs/fix.patch` | 0 |
| 07 | `cmake --build build --target zene ScriptMidiOutTest -j4` | 0 |
| 08 | `cd build/tests && ctest -R ScriptMidiOutTest --output-on-failure`: `100% tests passed out of 1` | 0 |
| 09 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before commit, new files untracked): all 8 gates PASS | 0 |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 5334-port` after the first commit: FAIL on `fork-sources` / `all-sources-reproduce` (`tests/all-sources.txt` lacked the 3 new paths) and on the missing Self-check | 1 |
| reg | `bash .../logs/regen-all-sources.sh <worktree> <logs>`: runs the header's "Regenerate with" recipe verbatim over `tests/all-sources.txt` and adds exactly the 3 new paths | 0 |
| 11 | `bash tests/all-sources-reproduce.sh`: `REPRODUCES` | 0 |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`: all 8 gates PASS, `RESULT: PASS` | 0 |

The reverted product change in 4b is the `ScriptEngine.cpp` wiring, the only call site of the new module.
Without it, the four slots fail at `ScriptMidiOutTest.cpp(144)`, `(175)`, `(192)` and `(203)` (logs
06). After the reapply, `git diff -- src/core/ScriptEngine.cpp` was byte-identical to `fix.patch`.

## Self-check

- **The regression test fails with the product change reverted and passes with it.** Yes.
  - Reverted: `git apply -R .../logs/fix.patch` (EXIT 0), rebuild (EXIT 0), then
    `ctest -R 'ScriptMidiOutTest|ScriptEngineTest'` gives EXIT 8, `ScriptMidiOutTest ... Failed`,
    `Totals: 2 passed, 4 failed` (log 06).
  - Reapplied: `git apply .../logs/fix.patch` (EXIT 0), rebuild (EXIT 0), then `ctest -R ScriptMidiOutTest`
    gives EXIT 0, `100% tests passed out of 1` (log 08).
- **The test is deterministic.** It has no sleeps, no timing and no threads. The client is injected
  through the `ScriptMidiOut::setClientForTest()` seam as a `RecordingClient` with a configurable `accept`
  flag. Commands are queued by `LuaMidiOut` and applied synchronously by `ScriptEngine::processCommands()`
  on the test thread. All values are literals (ch2 key67 vel111, and so on).
- **The fix is at the cause and complete.**
  - The only producer of `EmitMidiNote` is `LuaMidiOut::noteOn/noteOff` (`src/core/ScriptBindings.cpp:1172`,
    `:1182`). Its only consumer is the `applyCommand` case, which now sends.
  - Both note-on and note-off go through the same `ScriptMidiOut::send()`, so they stay consistent.
  - Sibling output paths were left unchanged: the track MIDI audio path (`processOutEvent`) and the
    clock's off-audio sender, whose entry point (`sendFromNonAudioThread`) is shared and unmodified.
  - The Lua API surface is unchanged: no new binding and no control command.
  - Siblings that are not fixed here are listed under Other findings: MIDI-in is never fed, and the clock
    port has no name.
- **No collateral damage.**
  - Nothing is serialised: the port is runtime-only and created only when a script first emits a note, so
    old projects and saved data load exactly as before.
  - The mirror log line is byte-identical, and `ScriptBindingsTest` (which pins it) passes (log 04).
  - The new range check (channel 0-15, key 0-127, velocity 0-127) applies only to the new send. The mirror
    line is still logged for any value, so the old behaviour for out-of-range scripts is kept, plus one
    refusal line.
  - Nothing new runs on the audio thread.
  - `ScriptEngineTest`'s one failure is identical with and without the fix (logs 04 and 06).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict is FIXED, and the REAL evidence
  is at the top (base `src/core/ScriptEngine.cpp:605-611` only logged).

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite` fails at `tests/src/core/ScriptEngineTest.cpp(645)`
  (`"dummy"` vs `"TripleOscillator"`, "Plugin not found") with and without this fix (logs 04 and 06).
  `build/plugins/TripleOscillator` has no built `.so` in this tree, so this is environmental. Not touched.
- `MidiClock::outputPort()` (`src/core/MidiClock.cpp:159`) has the same constructor-name quirk: its port
  never calls `setName()`, so the clock's ALSA port is created with an empty name.
- `ScriptEngine::pushMidiInEvent()` (`src/core/ScriptEngine.cpp`) has no product caller, only tests. So
  `zene.midiIn()` is never fed from a real MIDI input: the input-side sibling of this finding.
- On raw MIDI clients a script note cannot be sent off the audio thread (see "Known limit"). Routing script
  notes through the audio period would need a new realtime queue, which is a design decision beyond this bug.

Delegation: Sonnet implemented the designed module, wiring, test, CMake and registration. Haiku ran the
first build/test, then the red/green 4b sequence into the log folder. DeepSeek ran the same sequence once,
but its logs went to a private /tmp I could not read, so its results are not used as evidence. I made
the `setName()` fix and the line-wrap edit myself (two lines), and did the review, report and commit.
