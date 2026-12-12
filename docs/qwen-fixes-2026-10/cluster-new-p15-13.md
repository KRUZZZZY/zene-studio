FALSE-POSITIVE
# Cluster new-p15-13: "Reconnect status may dereference a destroyed MIDI port"

## Verdict
FALSE-POSITIVE. The reported production scenario (delete an instrument track
that has a remembered MIDI assignment, then call `midi.reconnect_status`) cannot
dereference freed memory on this branch or at the reported revision: the port's
own destructor removes its assignments from its own client's re-connection
memory before the port is freed, and `midi.reconnect_status` reads that same
memory. The raw pointer type in the assignment struct (`include/MidiReconnect.h:78`)
is real, but every production path that creates an assignment scrubs it on port
destruction. I made **no product change**; I added one end-to-end regression
test pinning the exact reported scenario, and proved its sensitivity by
mutation. The latent hardening options (QPointer, test-seam orphan) are listed
under "Other findings" as follow-ups, not fixed here, per scope.

## Evidence (all verified by reads in this session)
Reporting sink and its fallback (as reported):
- `src/core/ControlCommandsMidiReconnectShared.h:174` — `enginePortId(assignment.port)`
- `src/core/ControlCommandsMidiReconnectShared.h:167` — fallback `port->displayName()` for any non-null port not among live tracks

Owner-memory discipline (why the sink can never see a freed production port):
- `include/MidiReconnect.h:78` — `MidiPort* port = nullptr` (raw pointer; premise correct)
- `src/core/midi/MidiPort.cpp:411` and `:438` — production `memory.remember(this, ...)` records into `m_midiClient->reconnect()` (the port's own client, `MidiPort.cpp:408`/`:435`)
- `src/tracks/InstrumentTrack.cpp:57` — a track's port is constructed with `Engine::audioEngine()->midiClient()`
- `src/core/ControlCommandsMidiReconnectShared.h:92` — `liveReconnect()` returns that same client's memory, so the remembered client and the reported client coincide for track ports
- `src/core/midi/MidiPort.cpp:140` — `~MidiPort()` runs `m_midiClient->reconnect().forgetPort(this)` before the port is freed
- `src/core/midi/MidiReconnect.cpp:178` — `forgetPort` erases matching entries
- `include/MidiReconnect.h:97` — threading invariant: all entry points run on the GUI/control/port-list thread, so the destructor scrub and status reporting are serialized

Three independent scrub layers on track deletion (all verified by mutation runs below):
1. `InstrumentTrack::~InstrumentTrack` (`src/tracks/InstrumentTrack.cpp:219-226`) de-assigns the auto device via `autoAssignMidiDevice(false)` (`:1556` → `subscribeReadablePort(device,false)` → `memory.forget`, or raw-client `setReadable(false)` → `updateMidiPortMode` unsubscribe-all → `forget`). Only when this track holds the auto-assigned device.
2. `MidiPort::~MidiPort` sets both models false (`src/core/midi/MidiPort.cpp:135-136`) → `dataChanged` (DirectConnection, `:102-105`) → `updateMidiPortMode()` (`:449`) unsubscribes every still-subscribed port (`:467`/`:479`) → `memory.forget` (`:415`/`:442`).
3. Explicit `forgetPort(this)` backstop (`MidiPort.cpp:140`).

History (why FALSE-POSITIVE, not ALREADY-FIXED): `git blame` attributes the
`forgetPort` call to 26b3371865 (2026-09-14, the reconnect feature commit), and
`git show b9ab2824:src/core/midi/MidiPort.cpp` (reported revision, 2026-10-19)
already contains the scrub at its lines 126-128; `git merge-base --is-ancestor
26b3371865 b9ab2824` EXIT=0. So the scrub predates the report — the bug as
described never existed at the reported revision.

Sibling sinks rely on the same invariant and are equally safe in production:
`subscribeAssignment` (`src/core/midi/MidiReconnect.cpp:91`) and `boundPortOf`
(`src/core/ControlCommandsMidiReconnectShared.h:206`, for `midi.clients_list`).

## New test
`tests/src/core/ControlMidiReconnectSharedTest.cpp:190`
`aDeletedTracksAssignmentIsNeverReported` — creates an instrument track,
creates a second track (which takes over the auto-assigned device, so layer 1
cannot mask a missing MidiPort-destructor scrub), subscribes the first track's
port through the production path into the live client's memory (asserts size 1),
deletes the track (asserts size 0), then invokes `midi.reconnect_status`
(asserts `assignment_count` 0 and empty `assignments`). Deterministic: no
sleeps, no timing; the dummy client lists no ports. Pre-existing coverage of
the port-level invariant: `tests/src/core/MidiReconnectTest.cpp:507`
`aDestroyedPortIsForgotten`.

## Mutation proof (test sensitivity)
With the `MidiPort` destructor scrub removed (both the model `setValue(false)`
unsubscribe lines and the `forgetPort` line commented out, temporarily):
- `MidiReconnectTest::aDestroyedPortIsForgotten` FAILs: actual assignments
  size 1 vs expected 0 (test-4.log line 20).
- My new test FAILs deterministically: `'liveReconnect()->assignments().size()
  == 0' returned FALSE` (test-6.log line 12), and the following test then
  SIGSEGVs inside `assignmentJson` → `enginePortId` → `displayName()` on the
  destroyed port (test-6.log lines 14, 221-229) — exactly the patrol's reported
  crash shape. (The segfault is a mutation-run artifact: my QVERIFY failure
  aborts my slot leaving the dangling entry for the next slot; pristine code
  never retains it.)
Removing only the `forgetPort` line (keeping the unsubscribe) still passed both
tests (test-3.log), proving layer 2 alone scrubs and layer 3 is a backstop.
Product file restored byte-identical: `git diff -- src/core/midi/MidiPort.cpp`
empty after restore.

## Commands run (EXIT codes copied from logs)
Log folder: /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-13.r1/logs

- `cmake --build build --target ControlMidiReconnectSharedTest MidiReconnectTest -j4` → build-1.log, EXIT=0 (baseline build)
- `ctest -R 'ControlMidiReconnectSharedTest|MidiReconnectTest' --output-on-failure` (from build/tests; first attempt from worktree root was refused by bunny-guard, EXIT=97 re-rerun correctly) → test-1.log, EXIT=0 (both pre-existing tests pass)
- `cmake --build build --target ControlMidiReconnectSharedTest -j4` → build-2.log, EXIT=0 (after adding scenario test, v1)
- `ctest -R ControlMidiReconnectSharedTest --output-on-failure` → test-2.log, EXIT=0 (v1 passes; later found it was masked by auto-assign layer 1, strengthened to v2)
- edit: mutation A (remove only `forgetPort` line) → `cmake --build ...` build-3.log EXIT=0 → `ctest ...` test-3.log EXIT=0 (both pass: layer 2 scrubs alone)
- edit: mutation B (also suppress destructor `setValue(false)` lines) → build-4.log EXIT=0 → test-4.log EXIT=8 (`aDestroyedPortIsForgotten` FAILs size 1 vs 0; v1 of my test still passed via layer 1)
- `git checkout -- src/core/midi/MidiPort.cpp` → EXIT=0, diff empty
- test strengthened to v2 (second track takes auto-assign; sensitivity now on MidiPort destructor layers) → build-5.log EXIT=0 → test-5.log EXIT=0 (passes on pristine code)
- edit: mutation B re-applied → build-6.log EXIT=0 → test-6.log EXIT=8 (my v2 FAILs at line 202; next slot SIGSEGVs in `assignmentJson`/`enginePortId` — the reported crash, confirming sensitivity)
- `git checkout -- src/core/midi/MidiPort.cpp` → EXIT=0, diff empty
- `cmake --build build --target ControlMidiReconnectSharedTest MidiReconnectTest -j4` → build-7.log, EXIT=0
- `ctest -R 'ControlMidiReconnectSharedTest|MidiReconnectTest' --output-on-failure` → test-7.log, EXIT=0 (both green on final tree)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → gates-1.log, EXIT=0, RESULT: PASS (all 8 gates PASS)
- `sha256sum` of evidence files → EXIT=0 (hashes in proof.json)

## Self-check
- Decision with evidence: FALSE-POSITIVE, cited above with file:line for every load-bearing claim. ✓
- Regression test: added `aDeletedTracksAssignmentIsNeverReported`; fails without the destructor scrub (mutation B, test-6.log EXIT=8) and passes with it (test-5/test-7.log EXIT=0). Deterministic — no sleeps or races; dummy client, synchronous calls. ✓
- Fix at the cause / completeness: no product bug exists in the reported scenario, so no product fix. Checked every caller/sibling of the reported sink: `subscribeAssignment` (MidiReconnect.cpp:91), `boundPortOf` (Shared.h:206), both `remember` call sites (MidiPort.cpp:411/:438) — all owner-memory. ✓
- No collateral damage: zero product/files changed except one test function; saved data, projects, undo, audio thread untouched. `git status` shows only the test file (+ this report) modified. ✓
- Realtime/undo/commands: no product change; no new control commands. ✓
- Registration/gates: test file already registered (`tests/CMakeLists.txt:184`, `tests/fork-sources.txt:2893`); feature_check all PASS (gates-1.log EXIT=0). ✓
- submit_check.py: run after commit; its PASS/FAIL/ASK output is answered here with evidence (see follow-up run recorded below once executed).

## Other findings (not fixed here; follow-ups)
1. `MidiPort::rebindClientForTest` (`src/core/midi/MidiPort.cpp:631`) switches `m_midiClient` without `forgetPort` on the old client. If a port with remembered assignments is rebound and later destroyed, the old client's memory keeps a dangling pointer (the one real orphan path). Test-seam only today (exported via `LMMS_EXPORT`, `include/MidiPort.h:166`; current test users rebind before subscribing). Narrow follow-up: call `m_midiClient->reconnect().forgetPort(this)` before the switch, with a MidiReconnectTest case (subscribe on client A, rebind to B, destroy, assert A's assignments empty — deterministic size check).
2. Public `MidiReconnect::remember` (`include/MidiReconnect.h:119`) permits non-owner memories: `tests/src/core/ControlMidiReconnectSharedTest.cpp:113-114` remembers into a standalone `MidiReconnect` and must manually `forgetPort` at `:143` before deleting the track, or that memory dangles. The finding's suggested `QPointer<MidiPort>` for `MidiReconnectAssignment::port` (`include/MidiReconnect.h:78`) would harden all of this at once (consumers: `enginePortId` Shared.h:174, `subscribeAssignment` MidiReconnect.cpp:91, `boundPortOf` Shared.h:206; comparisons in MidiReconnect.cpp:134/:163/:284). Proposed as a separate hardening unit; not needed for correctness of any production path today, and the destructor-scrub invariant (plus the two tests above) already guards the invariant.
