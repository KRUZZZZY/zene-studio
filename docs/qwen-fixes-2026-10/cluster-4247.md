ALREADY-FIXED

Cluster 4247 — MIDI clock input ignores the selected source port.

Verdict evidence (all read at HEAD `8e48d6bd35` in this session):

- `include/MidiClock.h:438-439` — `handleInputMessage(MidiClockMessage, quint32, quint64, const QString& sourcePort)` takes the source identity; the header comment at `:430-437` says it is deliberately not defaulted so every dispatch site must name where its bytes came from, and a message from another source is counted as ignored and does not reach the tracker.
- `src/core/MidiClock.cpp:644-649` — `handleInputMessage()` checks `acceptsSource(sourcePort)` BEFORE `m_tracker.received(...)`; on rejection it increments `m_ignoredTotal` and returns.
- `src/core/MidiClock.cpp:378-425` — `acceptsSource()` compares against the published source name: no configured source (length 0) accepts any source, otherwise only an exact whole-name match accepts; a torn/odd read retries bounded times then drops that one message.
- `src/core/MidiClock.cpp:330-349` — `setSlaveSourcePort()` stores `m_slavePort`, calls `publishSource(port)` (`:351-376`, fenced sequence lock publishing to the reader thread), and resets the tracker on a switch.
- `src/core/midi/MidiAlsaSeq.cpp:971-979` — the ALSA sequencer dispatch (before the destination lookup, as the finding notes) passes the sender: `handleInputMessage(clockMessage, sequencerClockValue(...), MidiClock::nowNs(), clockSenderName(m_seqHandle, ev->source))`.
- `src/core/midi/MidiAlsaSeq.cpp:832-846` — `clockSenderName()` resolves `ev->source` to a port name (cached per sender); `src/core/midi/MidiAlsaSeq.cpp:60-77` `portName(seq, addr)` formats `%1:%2 %3:%4`, the same vocabulary `readablePorts` uses at `:1159`.
- `src/core/midi/MidiClient.cpp:173-174` and `:386-387` — the raw-client paths (`parseData`, `consumeSystemCommon`) pass an empty source name; with a source configured, `acceptsSource()` rejects it (length mismatch), and with none configured it is followed — the documented behaviour for a single-unnamed-input client.
- Sibling check: the only product call to `m_tracker.received(` is `src/core/MidiClock.cpp:649`, behind the filter; the only product callers of `handleInputMessage` are the two sites above (`MidiAlsaSeq.cpp:975`, `MidiClient.cpp:173`, `:386`). `MidiApple.cpp`/`MidiWinMM.cpp` do not dispatch the clock family to the tracker at all.
- Command/GUI path: `src/core/ControlCommandsClock.cpp:187-200` (`clock.slave_set`) validates via `MidiClock::sourcePortProblem()` and applies through `restoreSlaveState()` → `setSlaveSourcePort()` (`:148-153`); `docs/050-features/Q050-026.md` and `docs/qwen-fixes-2026-10/cluster-Q050-026.md` record this contract landing.

Existing regression test: `tests/src/core/MidiClockSourceTest.cpp` (`onlyTheConfiguredSourceCanDriveTheFollower` at `:187`, plus `aSecondClockingDeviceDoesNotReachTheFollower`, `theSourceMatchIsTheWholeName`, `switchingTheSourceForgetsTheMeasurement`, `anySourceIsFollowedWhileNoneIsChosen`, `concurrentReconfigurationNeverAdmitsAnotherPort`).

Commands run this session (exact commands, EXIT codes; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs`):

- `cmake --build build --target MidiClockSourceTest MidiClockTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/build-1.log 2>&1; echo EXIT=$?` — EXIT=0
- `ctest -R '^MidiClockSourceTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/test-1.log 2>&1; echo EXIT=$?` (run from `build/tests`) — EXIT=0
- `ctest -R '^MidiClockTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/test-2.log 2>&1; echo EXIT=$?` (run from `build/tests`) — EXIT=0
- Probe proving the existing test catches this defect: temporarily forced `acceptsSource()` to `return true` (`git diff -- src/core/MidiClock.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/probe-4247.patch`, EXIT=0), rebuilt `cmake --build build --target MidiClockSourceTest -j4 > .../build-3.log 2>&1` EXIT=0, then `ctest -R '^MidiClockSourceTest$' --output-on-failure > .../test-3-red-probe.log 2>&1; echo EXIT=$?` — EXIT=8, six slots FAIL (`onlyTheConfiguredSourceCanDriveTheFollower`: "the unselected port fed 48 pulses", `aSecondClockingDeviceDoesNotReachTheFollower`, `theSourceMatchIsTheWholeName`, `switchingTheSourceForgetsTheMeasurement`, `theStateReportsTheSourceAndTheIgnoredCount`, `concurrentReconfigurationNeverAdmitsAnotherPort`).
- `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/probe-4247.patch; echo EXIT=$?` — EXIT=0 (probe fully reverted; `git status` clean of product changes)
- `cmake --build build --target MidiClockSourceTest MidiClockTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/build-4.log 2>&1; echo EXIT=$?` — EXIT=0
- `ctest -R '^MidiClockSourceTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/test-4.log 2>&1; echo EXIT=$?` (from `build/tests`) — EXIT=0
- `ctest -R '^(MidiClockTest|MidiClockSourceTest)$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/test-5.log 2>&1; echo EXIT=$?` (from `build/tests`) — EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4247 > /home/kruzzzzy/.config/kads/zene/state/runs/4247.r1/logs/feature-check-1.log 2>&1; echo EXIT=$?` — EXIT=0 (all 8 rows PASS, RESULT: PASS)

No product code was changed in this unit: the first line is the verdict, and the probe above was applied and reverted within the session.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes): no new product change in this unit (ALREADY-FIXED claim-only closure). Equivalent probe done this session: forcing `MidiClock::acceptsSource()` to return true at `src/core/MidiClock.cpp:378` made `MidiClockSourceTest` FAIL (ctest EXIT=8, six slots, see `test-3-red-probe.log`); reverting the probe (`git apply -R .../probe-4247.patch`, EXIT=0) and rebuilding made it PASS (EXIT=0, `test-4.log`, `test-5.log`).
- The test is deterministic: no wall-clock timing, sleeps or races in the cited slots. `feedFrom()` in `tests/src/core/MidiClockSourceTest.cpp:115-124` injects synthetic timestamps (`timestampNs` advanced by the exact pulse interval at the chosen BPM) through the real entry point `handleInputMessage(message, value, timestampNs, source)`.
- The fix is at the cause and complete: every caller and sibling was checked. Both product dispatch sites pass a source (`MidiAlsaSeq.cpp:975` sender name via `clockSenderName`; `MidiClient.cpp:173`, `:386` empty for raw clients) into the single guarded entry point (`MidiClock.cpp:638-650`); the sole `m_tracker.received(` call is behind `acceptsSource()`; `setSlaveSourcePort` publishes the name for the reader thread (`MidiClock.cpp:330-376`); `clock.slave_set` validates and applies it (`ControlCommandsClock.cpp:187-200`). WinMM/CoreMIDI clients never feed the tracker the clock family, so no sibling path bypasses the filter.
- No collateral damage: this unit changes no product code, data format or saved state, so old projects load exactly as before. The pre-existing `SourceNameCapacity` refusal (`MidiClock.cpp:320-349`) is unchanged and applies only to the configured source name, not to other callers.
- If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or intended contract that shows it: ALREADY-FIXED, shown by `include/MidiClock.h:438-439`, `src/core/MidiClock.cpp:330-349`, `:378-425`, `:638-650`, `src/core/midi/MidiAlsaSeq.cpp:832-846`, `:971-979`, and `src/core/midi/MidiClient.cpp:173-174`, `:386-387`, with the passing regression test `tests/src/core/MidiClockSourceTest.cpp:187` (`onlyTheConfiguredSourceCanDriveTheFollower`, EXIT=0) and the red probe (EXIT=8) above.

## Other findings

None. (Honest limit already documented upstream: single-unnamed-input raw clients cannot be narrowed to a named port; with a source configured their clock is rejected, with none configured any source is followed.)
