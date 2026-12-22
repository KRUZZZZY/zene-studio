FIXED

Cluster new-p12-129: a fast MIDI unplug+replug between the one-second ALSA inventory polls could go undetected.

## Verdict evidence (REAL, fixed at the cause)

- Poll: `src/core/midi/MidiAlsaSeq.cpp` `updatePortList()` (timer, 1000 ms) emits `readablePortsChanged()` only when the name list differs, then always calls `m_reconnect.reconcile(m_readablePorts, m_writablePorts)`.
- Shortcut (the bug, pre-fix `src/core/midi/MidiReconnect.cpp:228`): `if ( !wasLost && target == assignment.name ) { assignment.live = true; continue; }` — a same-name, never-observed-lost assignment was trusted without any subscription check. A device that vanished and returned at the same address+name inside one poll interval therefore kept a stale record while the kernel connection had died with the old ALSA client.
- Fix: subscription presence is now asked independently of the name list.
  - `include/MidiClient.h:138` — new `virtual bool subscriptionPresent(MidiPort*, bool, const QString&)`; base returns `true` (trust the list, previous behaviour for every non-ALSA backend).
  - `src/core/midi/MidiAlsaSeq.cpp:865` — override queries the kernel with `snd_seq_get_port_subscription()` under `m_seqMutex` (0 = still subscribed; the same test aconnect applies before re-subscribing — alsa-lib seq docs, https://alsa-project.org/alsa-doc/alsa-lib/group___seq_subscribe.html). Unjudgeable states (no port ids / unparseable address) answer `true`, preserving prior behaviour.
  - `src/core/midi/MidiReconnect.cpp:97` `subscriptionMissing()` + `:255` in `reconcile()`: on the same-name path, a positively absent subscription goes through the existing lost transition (`markAssignmentLost`, counted once) and then the existing re-establishment below (respecting the enabled switch). Same-name healthy path is unchanged (no re-subscribe every poll; the kernel refuses duplicates).

## Regression test

New file `tests/src/core/MidiReconnectFastReplugTest.cpp` (separate file because `MidiReconnectTest.cpp` had 489/500 code lines of gate headroom; see Self-check). The fake client models the kernel subscription separately from the port list; the list never changes in these rows, so no wall-clock, sleeps or races are involved — the loss is injected through the seam.

- `aFastReplugAtTheSameNameIsReattachedWhenTheSubscriptionIsGone` — same name/list, subscription gone → applied 1, subscribe calls 1→2, lost 1, reconnected 1; next healthy poll subscribes nothing.
- `aFastReplugStaysLostWhileReconnectIsOff` — mode off: loss recorded, no subscribe; re-armed → re-attached.
- `aFastReplugOfAnOutputAtTheSameNameIsReattachedToo` — writable sibling.

RED/GREEN proof (procedure 4b, final test location; product patch = `logs/fix.patch`):
- `git apply -R logs/fix.patch` EXIT=0; build `MidiReconnectFastReplugTest` EXIT=0 (logs/18); `ctest -R MidiReconnectFastReplugTest` EXIT=8 — 3 failed, 2 passed (logs/19).
- `git apply logs/fix.patch` EXIT=0; rebuild incl. `zene` EXIT=0 (logs/20); `ctest -R 'MidiReconnectFastReplugTest|MidiReconnectTest'` EXIT=0 (logs/21).
- Initial RED in the old location behaved identically (logs/01, 02: EXIT=8, exactly the 3 new rows failed).

## Commands and EXIT codes (logs in .../runs/new-p12-129.r1/logs)

- `cmake --build build --target MidiReconnectTest -j4` EXIT=0 (01); ctest EXIT=8 (02, initial RED).
- `cmake --build build --target MidiReconnectTest zene -j4` EXIT=0 (03); ctest EXIT=0 (04); family ctest EXIT=0 after building the sibling targets (06, 07).
- 4b first pass: patch EXIT=0 / revert EXIT=0 (fix.patch, 210 lines); build EXIT=0 (08); ctest EXIT=8 (09); reapply EXIT=0; build EXIT=0 (10); ctest EXIT=0 (11).
- `feature_check.py` first run EXIT=1: file-length FAIL on `MidiReconnectTest.cpp (577)` (12) — resolved by the separate test file above.
- Move: reconfigure via building an existing target EXIT=0 (15), new target build EXIT=0 (16); both suites EXIT=0 (17).
- 4b final pass: patch/revert EXIT=0, build EXIT=0 (18), ctest EXIT=8 (19); reapply EXIT=0, build incl. `zene` EXIT=0 (20), ctest EXIT=0 (21); family `ctest -R 'MidiReconnect|MidiAlsaSeqShutdown|MidiOutQueue'` EXIT=0, 9 tests (22).
- `feature_check.py` final: EXIT=0, RESULT: PASS (all 8 rows PASS) (23).
- Comment-move tidy in MidiReconnect.cpp: build EXIT=0 (24), ctest EXIT=0 (25).

## Self-check

- Tester seam without `override` keyword in the fake (`tests/src/core/MidiReconnectFastReplugTest.cpp`, `subscriptionPresent`): deliberate — against the unpatched base the method is an ordinary derived function and `reconcile()` never calls it, so the RED runs above are behavioural failures (applied 0 vs 1), not compile failures; with the fix the same signature overrides the new virtual. Verified by logs/19 (2 passed, 3 failed).
- Audio thread: untouched. `reconcile()` and the ALSA query run only on the port-list owner's thread (the 1 s `QTimer` in `updatePortList()`, and control handlers), under the existing `m_seqMutex` exactly like the neighbouring subscribe implementations; `MidiAlsaSeq::run()` is unchanged, no allocation/lock/log was added to any per-period path. TSan does not run on this box (per brief); race reasoning: the query takes the same mutex as subscribe/unsubscribe and the inventory poll, and reads only `m_portIDs`/`m_seqHandle` under it.
- Undo/commands: no control command added, no journal/undo surface touched; `reconcile()` return semantics unchanged for healthy assignments.
- Collateral: base `subscriptionPresent()` returns true, so MidiApple/MidiWinMM/MidiJack/raw/dummy clients behave exactly as before; saved projects unaffected (no persisted format change). Existing `MidiReconnectTest` (23 rows) passes unmodified (21, 22).
- `ControlMidiReconnect` ctest reports Skipped in this environment (22): it is the python transcript that skips when the engine's MIDI client is not the ALSA sequencer (`tests/control-midi-reconnect.py:251-255`); unrelated to this change and pre-existing here.
- Registration: new test file in `tests/fork-sources.txt` + `tests/all-sources.txt` (regenerated, +1 line) + `tests/CMakeLists.txt` (source list + offscreen property, as MidiReconnectTest); reasons for the inherited files in `tests/upstream-modifications.txt` (MidiClient.h, MidiAlsaSeq.h, MidiAlsaSeq.cpp, CMakeLists.txt, new test). fork-sources/all-sources-reproduce gates PASS (23).
- Header changed together: declaration `include/MidiClient.h:138` (+ inline default, the `noticesPortChanges()` precedent) and definition `src/core/midi/MidiReconnect.cpp:97,255`; `zene` and every test target including the headers were rebuilt (03, 06, 20).

## Other findings

- None within scope. (Pre-existing, not touched: `MidiAlsaSeq::run()` prints "unhandled input event" for announcement events it does not consume; not part of this finding.)
