FIXED

# Cluster new-p8-151: `clock.master_set` reports success for an unknown destination

Branch `bugs/qwen-new-p8-151`, base `3436a808b` (`050/m0-train-53`). Finding: BUG 2, "`clock.master_set` reports success for an unknown destination", `src/core/MidiClock.cpp:184-191` (historical line numbers), confidence medium.

## Verdict and root cause

REAL, reproduced on this branch before the fix: `anUnknownMasterDestinationIsRefusedRatherThanEnabled` failed with `'!refused.ok' returned FALSE. (clock.master_set answered ok for a destination the client does not offer)` (`test-red-1.log`, EXIT 8) against unfixed code.

Why it happened, in the code as this branch had it:

- `src/core/MidiClock.cpp:167-232` (`setMasterEnabled`): a nonempty `port` was stored and the mode enabled with no question about the name; the only refusals were "no MIDI client" and "no output port".
- `src/core/midi/MidiPort.cpp:422-431` (`subscribeWritablePort`): `m_writablePorts[port] = subscribe;` **before** the client is called, so the port's own map (what `masterPortReady()` reads, `src/core/MidiClock.cpp:250-268`) says "subscribed" for any spelling.
- `src/core/midi/MidiAlsaSeq.cpp:766-790` (`subscribeWritablePort`): a destination the sequencer cannot parse is `fprintf(stderr, ...)` and `return;` — the caller gets no failure, because the client API is `void`.
- `src/core/ControlCommandsClock.cpp:91-128` (`masterSet`, pre-fix): called `setMasterEnabled`, recorded the undo step and answered success with the state, so the reply said `ok:true`, `port:"<typo>"` and `port_ready:false` and nothing reached a device.

`masterPortReady()` and `midiClockStatusText()` (`src/gui/MidiClockMenu.cpp:166-170`, "sending, no output port") already describe an enabled master with nothing subscribed. That state is legitimate — it is what a device unplugged *after* the subscription looks like, and what `restoreMaster()` restores — so the defect is not the engine's ability to hold an unroutable name. It is that the COMMAND, which is where a caller chooses the name, accepted one the running client does not offer and called it success.

## The fix

- `include/MidiClock.h:325-332`: `QString masterPortProblem(const QString& port) const` — the master's counterpart of `sourcePortProblem()` (`src/core/MidiClock.cpp:320-328`) that `clock.slave_set` already uses. Empty when the name is usable.
- `src/core/MidiClock.cpp:270-283`: it reads `m_client` (the client this clock's output port was created on, and the pointer `masterPortReady()` already uses; `client()` before the first enable), exempts a RAW client (`isRaw()`: ALSA Raw-MIDI, JACK, OSS, sndio, the dummy — one device, no destination ports to name), and otherwise asks `writablePorts()` — the same list `midi.device_list` reports as `outputs` and `track.midi_out` / `device.external_set` validate against (`ControlCommandsTrackMidiOut.cpp:78`, `ControlCommandsExternalDevice.cpp:104-112`, both `ControlErrorKind::NotFound`).
- `src/core/ControlCommandsClock.cpp:99-110`: `masterSet` refuses with `ControlErrorKind::NotFound` and the client's own reason **before** `setMasterEnabled`, so a refused call applies nothing and records no undo step. Only `enabled:true` is checked; disabling names no destination (`src/core/MidiClock.cpp:169-173` returns before the port is looked at), and an omitted/empty `port` means "keep the current subscription" (`src/core/ControlCommandsClock.cpp:121-126`), which is what the GUI's Send Clock entry sends.

Deliberately NOT changed: `setMasterEnabled` / `restoreMaster` semantics. The engine keeps storing a name it cannot subscribe to, because a recorded undo replays one (`ControlCommandsClock.cpp:124-126`) and `port_ready:false` is the honest report for it. Moving the check into the engine would have made an undo step fail to restore the mode when the device was unplugged — collateral damage this placement avoids; `aRawClientKeepsANameItHasNoDestinationsFor` pins that engine contract.

## Evidence (file:line, after the fix)

- `include/MidiClock.h:325-332` — the query and why a raw client is exempt.
- `src/core/MidiClock.cpp:270-283` — the check: `m_client` (fallback `client()`), `isRaw()` exemption, `writablePorts().contains(port)`, and the refusal text naming the port and `midi.device_list`.
- `src/core/ControlCommandsClock.cpp:103-110` — the refusal before anything is applied; the existing `setMasterEnabled` error path at 113-116 is unchanged.
- Tests, `tests/src/core/MidiClockCaptureOutputTest.cpp`:
  - `:318-359` `anUnknownMasterDestinationIsRefusedRatherThanEnabled` — with a sequencer-shaped client (`SequencerClient`, `:127-140`, one destination `128:0 Sequencer:Ableton Push`) installed through the clock's own `swapClientForTesting`: the misspelled name is refused (`!ok`, `NotFound`, message names it), the mode and stored port are unchanged and nothing is subscribed; then the SAME call with the offered name is accepted, stored, subscribed, and its reply says `port_ready:true`.
  - `:361-379` `aRawClientKeepsANameItHasNoDestinationsFor` — on the engine's own dummy (raw): `setMasterEnabled`, `restoreMaster` (what an undo step replays) and the command all keep accepting a name, so the check does not reject the clients that cannot name destinations.
- No new files, no new or changed command id, no description change: `ControlCommandsSnapshot` passes unchanged (`test-final-1.log`).

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | an offered destination is accepted and subscribed (`port_ready:true`) | `anUnknownMasterDestinationIsRefusedRatherThanEnabled`, second half |
| failure | an unknown destination is refused, typed `not_found`, nothing applied, no undo step | same slot, first half |
| reconfiguration | switching destination, re-naming the current one, and undo/redo of the subscription still behave | `MidiClockTest::changingTheClockDestinationUnsubscribesTheOldOne`, `::masterRedoKeepsThePortTheCallKept` (both pass) |
| exhaustion | none on this path: the check adds no counter, bound or buffer; the only bounded thing it reads is the client's own port list | — |
| audio thread | nothing added there: `masterPortProblem` is called from the control-thread handler only; no allocation on any render path | `submit_check` realtime scan: no hit |
| platforms | the raw-client exemption is the same rule `masterPortReady()` already applies to ALSA Raw-MIDI, JACK, OSS, sndio and the dummy; no new API beyond `QString`/`QStringList`, nothing Qt-6-only | — |
| saved data | nothing persisted: `clock.get_state` only reads (`src/core/MidiClockState.cpp`), no project field added or validated, so old projects load and render exactly as before | — |

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-151.r1/logs`)

| Step | Command (from the worktree unless noted) | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target zene MidiClockCaptureOutputTest -j4` | 0 | `build-red-1.log` |
| **RED** (unfixed code) | `ctest -R '^MidiClockCaptureOutputTest$' --output-on-failure` (in `build/tests`) | **8** | `test-red-1.log`: `anUnknownMasterDestinationIsRefusedRatherThanEnabled` fails at `MidiClockCaptureOutputTest.cpp(339)`, `'!refused.ok' returned FALSE` |
| GREEN build | `cmake --build build --target zene MidiClockCaptureOutputTest MidiClockTest MidiClockSourceTest -j4` | 0 | `build-green-1.log` |
| GREEN run 1 | `ctest -R '^(MidiClockCaptureOutputTest\|MidiClockTest\|MidiClockSourceTest\|MidiClockMenuTest)$'` | 8 | `test-green-1.log`: the three built tests pass; `MidiClockMenuTest` **Not Run** (binary not built yet) |
| GUI test build | `cmake --build build --target MidiClockMenuTest -j4` | 0 | `build-green-2.log` |
| **GREEN** | same `ctest -R` as above | **0** | `test-green-2.log`: 4/4 passed |
| Proof: save product patch | `git diff -- include/MidiClock.h src/core/MidiClock.cpp src/core/ControlCommandsClock.cpp > logs/fix.patch` | 0 | `fix.patch` (69 lines) |
| Proof: revert product fix | `git apply -R logs/fix.patch` | 0 | |
| Proof: rebuild reverted | `cmake --build build --target zene MidiClockCaptureOutputTest -j4` | 0 | `build-proof-red.log` |
| **Proof: RED again** | `ctest -R '^MidiClockCaptureOutputTest$' --output-on-failure` | **8** | `test-proof-red.log`: same assertion at line 339; the raw-client slot still passes, so the failure is the destination check, not a blanket refusal |
| Proof: reapply fix | `git apply logs/fix.patch` | 0 | |
| Proof: rebuild fixed | `cmake --build build --target zene MidiClockCaptureOutputTest -j4` | 0 | `build-proof-green.log` |
| **Proof: GREEN again** | `ctest -R '^(MidiClockCaptureOutputTest\|MidiClockTest\|MidiClockSourceTest\|MidiClockMenuTest)$'` | **0** | `test-proof-green.log`: 4/4 passed |
| Wider family | `ctest -R '^(MidiClockDocsGate\|ControlClockCommands\|ControlCommandsSnapshot\|ControlReversibilityTranscript)$'` | 8 | `test-family-1.log`: snapshot + docs gate pass; the two transcript tests fail — see Other findings, and the baseline below |
| Baseline of the transcript failure | `git apply -R logs/fix.patch`; `cmake --build build --target zene -j4`; `ctest -R '^ControlClockCommands$'` | 0 / **8** | `build-baseline-unfixed.log`, `test-baseline-clocktranscript.log`: **the same three checks fail on the unfixed code**, so it predates this fix |
| Restore + final build | `git apply logs/fix.patch`; `cmake --build build --target zene MidiClockTest MidiClockCaptureOutputTest MidiClockSourceTest MidiClockMenuTest -j4` | 0 / 0 | `build-final-1.log` |
| **Final family run** | `ctest -R '^(MidiClockCaptureOutputTest\|MidiClockTest\|MidiClockSourceTest\|MidiClockMenuTest\|ControlCommandsSnapshot\|MidiClockDocsGate)$'` | **0** | `test-final-1.log`: 6/6 passed |
| Gates (product + test) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length "no new item in your files"; RESULT: PASS |
| Gates (with this report) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (rerun once this file existed) | **0** | `gates-2.log`: identical table, 5 changed files, RESULT: PASS |

Realtime: the change is a control-thread command handler and a control-thread query. Nothing was added to `processAudioPeriod`, the capture sender, a play handle, a mixer channel or any render path; no allocation, free, lock, wait or log on the audio thread.

Undo: a refused call returns before `control::addUndoStep`, so it records nothing (mixing a failed call into the undo stack was the shape this had to avoid); an accepted call still records exactly one action step, and the existing undo/redo checks of the group still pass (`MidiClockTest::masterRedoKeepsThePortTheCallKept`, `ControlClockCommands`' "one control.undo takes clock.master_set back off" and "clock.master_set is true_inverse and reversible").

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, observed both ways: RED `ctest -R '^MidiClockCaptureOutputTest$'` EXIT **8** (`test-red-1.log`, `test-proof-red.log`); GREEN the same/family run EXIT **0** (`test-green-2.log`, `test-proof-green.log`, `test-final-1.log`). Both runs rebuilt `zene` + the test first (`build-red-1.log`, `build-proof-green.log`, EXIT 0).
- **The test is deterministic.** No wall-clock timing, sleep or race. It injects the client through the clock's existing `swapClientForTesting` seam (the same one `MidiClockCaptureOutputTest` already uses for the capture sender) and drives the command over `ControlRegistry::instance()->invoke`; the destination list is a fixed string, and nothing in the case waits for a thread, a timer or a device.
- **The fix is at the cause and complete.** The command validates the name against the client the subscription goes through, before applying (file:line above). Callers and siblings checked: `setMasterEnabled` (only caller of the output path; unchanged), `restoreMaster` (records the flag + the port an undo replays; unchanged by design, pinned by `aRawClientKeepsANameItHasNoDestinationsFor`), `clock.master_set` (the fixed handler), `MidiClockMenu.cpp`'s Send Clock (sends no port, so no change), `ControlCommandsSessionAudioRecord.cpp:189-201` (reads `masterEnabled`/`masterPortReady`, unchanged), and the sibling commands of the group: `clock.get_state` (read-only), `clock.slave_set` (has its own `sourcePortProblem` refusal; see Other findings), `midi.device_list` / `track.midi_out` / `device.external_set` (already refuse an unknown output port with `NotFound`; this fix makes the clock command consistent with them).
- **No collateral damage.** The check fires only for `enabled:true` with a nonempty name on a client that publishes destinations, so every legitimate caller is untouched: a raw client keeps accepting any name (engine and command, `aRawClientKeepsANameItHasNoDestinationsFor`), an empty/omitted name keeps the current subscription, an undo step still restores a name whose device has gone. No project field, save format or state key changed, so old projects load exactly as before.
- **Verdict ALREADY-FIXED or FALSE-POSITIVE.** Not applicable: the verdict is FIXED, with the pre-fix reproduction above.
- **Sibling commands listed by the submit check** (`clock.get_state`, `clock.master_set`, `clock.slave_set`): `clock.get_state` and `clock.master_set` answer one state object from the same engine and were checked above; `clock.slave_set`'s port rule (name length only, `src/core/MidiClock.cpp:320-328`) is a separate contract with its own test (`MidiClockSourceTest`) and is not changed here. The registry's only other `*.master_set` is `mts.master_set` (the MTS-ESP group, `src/core/ControlCommandsMts.cpp`), a different engine flag with its own fix history; it shares nothing with this change.
- **Registration.** No file added and no product file newly inherited: `include/MidiClock.h`, `src/core/MidiClock.cpp`, `src/core/ControlCommandsClock.cpp` and `tests/src/core/MidiClockCaptureOutputTest.cpp` are already in `tests/fork-sources.txt`, so `tests/fork-sources.txt`, `tests/all-sources.txt`, `tests/upstream-modifications.txt` and `tests/CMakeLists.txt` are untouched. `feature_check.py` confirms (fork-sources and all-sources-reproduce PASS, `gates-1.log`).
- **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-151` → `RESULT: PASS - submit`, EXIT **0**, twice: `submit-check-1.log` and, after this file's own commits, `submit-check-2.log` (same table): commits on the branch, working tree clean, report, tests changed and the gates row all PASS. Its six ASK items are the six bullets above; the sibling list it prints (`clock.get_state`, `clock.master_set`, `clock.slave_set`) is answered in the sibling bullet.

## Other findings

1. **`ControlClockCommands` is red on this branch, before and after this fix.** `tests/control_clock_capture_checks.py` assumes "the master is off when this runs (the undo checks left it so)", but `tests/control-clock-commands.py::check_undo_restores_the_slave_configuration` runs `clock.master_set {enabled: true}`, then `clock.slave_set`, then ONE `control.undo` — which pops the slave step and leaves the master ON — so the next `session.record_slot {clock_sync: true}` arms instead of being refused ("clock_sync with the master off is refused…" FAILED, `test-family-1.log`). Reverting this fix and rebuilding `zene` reproduces the same three failures (`test-baseline-clocktranscript.log`, EXIT 8), so it is not caused here. Not fixed in this lane (it is a test-script assumption, and the rules forbid weakening or rewriting another test); it needs its own finding.
2. **`ControlReversibilityTranscript` fails in this environment** at section D: `plugin.load` refuses with `not_found` because "the LADSPA host plugin 'ladspaeffect' is not in this build" (`test-family-1.log`). Environment, not this change.
3. **`clock.slave_set` has the mirror asymmetry**: its `source_port` is checked for length only (`src/core/MidiClock.cpp:320-328`), so a stale or misspelled source is accepted and the follower simply never locks (`locked:false`, `ignored` count in `clock.get_state` reports it). That is the documented Q050-026 contract, not this finding, and changing it would alter the follower's "any input" semantics — left for its own finding.
