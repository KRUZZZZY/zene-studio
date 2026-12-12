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
Answers to the five ASK items from `submit_check.py` (submit-1.log, RESULT: PASS), each with evidence:

1. "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." —
   There is no product change to revert (verdict FALSE-POSITIVE, zero product files changed). Sensitivity
   was proven by mutation instead: with the pre-existing `MidiPort` destructor scrub temporarily removed
   (both the model-unsubscribe lines and the `forgetPort` line), `aDeletedTracksAssignmentIsNeverReported`
   FAILs deterministically (`test-6.log` line 12, ctest EXIT=8) and the following slot SIGSEGVs inside
   `assignmentJson`/`enginePortId` (test-6.log lines 221-229). With the scrub in place the same tests PASS
   (test-5.log EXIT=0, test-7.log EXIT=0). Removing only the `forgetPort` backstop still passes (test-3.log),
   proving the unsubscribe path alone also scrubs.
2. "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)." —
   Deterministic. Seam: `Engine::init(true)` dummy MIDI client (raw, lists no ports); the test subscribes,
   deletes and invokes `midi.reconnect_status` synchronously on the QtTest thread. No timers, sleeps,
   threads or injected timestamps; the only asynchronous element is none — `ControlRegistry::invoke` runs
   the handler on the UI thread synchronously in this harness.
3. "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent." —
   No product caller/sibling was changed. Every consumer of `MidiReconnectAssignment::port` was audited and
   relies on the same owner-memory scrub invariant, which holds for all production paths:
   `enginePortId` sink (Shared.h:174), `subscribeAssignment` (MidiReconnect.cpp:91), `boundPortOf`
   (Shared.h:206), and both `remember` call sites (MidiPort.cpp:411/:438) record only into the port's own
   client's memory. The one non-owner path found (`rebindClientForTest`, MidiPort.cpp:631) is test-seam only
   and is listed under "Other findings" as a follow-up, not silently absorbed here.
4. "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it." —
   No product code changed at all (one test function added); no limits or checks added; save/load, undo and
   the audio thread are untouched by construction.
5. "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it." —
   FALSE-POSITIVE. Showing code: destructor scrub `src/core/midi/MidiPort.cpp:140` (+ unsubscribe path
   `:135-136`→`:102-105`→`:449-482`→`:415`/`:442`), erase at `src/core/midi/MidiReconnect.cpp:178`, owner
   remember at `MidiPort.cpp:411`/`:438`, same-client reporting at
   `src/core/ControlCommandsMidiReconnectShared.h:92`, track-port client at `src/tracks/InstrumentTrack.cpp:57`,
   threading contract at `include/MidiReconnect.h:97`. History: scrub introduced in 26b3371865 (2026-09-14),
   already present at reported revision b9ab2824 (2026-10-19), ancestor check EXIT=0 — hence FALSE-POSITIVE,
   not ALREADY-FIXED.
- Registration/gates: test file already registered (`tests/CMakeLists.txt:184`, `tests/fork-sources.txt:2893`);
  feature_check all PASS (gates-1.log and gates-2.log, EXIT=0).
- submit_check.py: RESULT: PASS (submit-1.log, EXIT=0); the five ASK items are answered above.

## Other findings (not fixed here; follow-ups)
1. `MidiPort::rebindClientForTest` (`src/core/midi/MidiPort.cpp:631`) switches `m_midiClient` without `forgetPort` on the old client. If a port with remembered assignments is rebound and later destroyed, the old client's memory keeps a dangling pointer (the one real orphan path). Test-seam only today (exported via `LMMS_EXPORT`, `include/MidiPort.h:166`; current test users rebind before subscribing). Narrow follow-up: call `m_midiClient->reconnect().forgetPort(this)` before the switch, with a MidiReconnectTest case (subscribe on client A, rebind to B, destroy, assert A's assignments empty — deterministic size check).
2. Public `MidiReconnect::remember` (`include/MidiReconnect.h:119`) permits non-owner memories: `tests/src/core/ControlMidiReconnectSharedTest.cpp:113-114` remembers into a standalone `MidiReconnect` and must manually `forgetPort` at `:143` before deleting the track, or that memory dangles. The finding's suggested `QPointer<MidiPort>` for `MidiReconnectAssignment::port` (`include/MidiReconnect.h:78`) would harden all of this at once (consumers: `enginePortId` Shared.h:174, `subscribeAssignment` MidiReconnect.cpp:91, `boundPortOf` Shared.h:206; comparisons in MidiReconnect.cpp:134/:163/:284). Proposed as a separate hardening unit; not needed for correctness of any production path today, and the destructor-scrub invariant (plus the two tests above) already guards the invariant.
