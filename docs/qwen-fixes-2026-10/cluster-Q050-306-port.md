FIXED

# Cluster Q050-306-port: port "Make hardware ping cancellation reset-safe"

IMPLEMENTED - Q050-306-port: the finding is a bug fix (FIXED, line 1); the ported subset of the
accepted Q050-306 feature line is recorded in `docs/050-features/Q050-306-port.md`.

## Round 3: the review point that was not fixed, and what closes it

The round-2 review rejected the fix as incomplete:

> [not-fixed] A pending or waiting hardware insert ping survives a device replacement at the same
> sample rate and can click or continue measuring across the reset. - src/core/AudioEngine.cpp:1422
> swaps the device without cancelling inserts; src/core/HardwareInsert.cpp:239 cancels only when the
> recorded rate differs.

That is correct, and it was the missing half of "reset-safe". The round-2 guard lives in the
period: `HardwareInsert::process()` compares the rate the ping recorded with the period's rate
(`src/core/HardwareInsert.cpp:238-239`). A device replacement that keeps the sample rate leaves
those two equal, so nothing in the period can see the swap, and the ping stays `Requested` (its
click goes out into the new device) or `Waiting` (the next answer is measured against a loop that
is gone). Reproduced before the fix, on this tree: `test-1-red.log`, exit 8, both new tests
failing at the swap assertion.

The fix is at the swap, not inferred from the rate:

* `Mixer::cancelPendingHardwareInsertPings()` (`include/Mixer.h:671-676`,
  `src/core/Mixer.cpp:1089-1098`): one pass over `m_mixerChannels` calling the channel insert's
  `cancelPing()`. That is the ping's own compare-and-swap - no allocation, no lock, no wait, no
  logging - so it is safe on the thread that installs the device.
* It is connected **once**, in `Mixer::Mixer()` (`src/core/Mixer.cpp:1076-1086`), to
  `AudioEngine::sampleRateChanged` with `Qt::DirectConnection`, guarded for a mixer built without
  an engine. The signal is emitted only from the three device-install points -
  `AudioEngine::initDevices()` (`src/core/AudioEngine.cpp:814`), `setAudioDevice()`
  (`:1424-1429`) and `restoreAudioDevice()` (`:1452-1456`) - and both swap paths call
  `stopProcessing()` before the emission and start again after it, so the cancel lands with no
  render in flight and the state is `Idle` before any period runs on the new device.
* The rate guard in `process()` is untouched: it stays the second line for a rate renegotiation
  that is not a device install (a backend that reports a new rate live).
* `requestPingAt()` is now public (`include/HardwareInsert.h:114-117`), so
  `aDeviceResetDropsAPingRequestedAtTheOldRate` drives it instead of writing `m_pingSampleRate`
  (`tests/src/core/HardwareIoTestParts2.h:283`). No test writes a field the product reads any more
  (`m_pingSampleRate` appears only in `include/HardwareInsert.h` and `src/core/HardwareInsert.cpp`).

The test double the review asked for was extracted: `FixedRateAudioDevice` moved out of
`tests/src/core/GranularPitchShifterRealtimeTest.cpp` into
`tests/src/core/FixedRateAudioDevice.h:39` (the pitch-shifter test now includes it and uses
`test::FixedRateAudioDevice`, seven sites), and `HardwareIoTest` grew an RAII
`DeviceReplacement` guard (`tests/src/core/HardwareIoTest.cpp:148-172`: `storeAudioDevice()` in
its constructor, `restoreAudioDevice()` plus a re-stop of the clock device in its destructor, so
an early `QVERIFY` return cannot leave the shared engine on the wrong device).

Also checked, because the review reported it: there is **no** untracked `Testing/` directory in
this worktree - `git status --porcelain` prints nothing and `ls -d Testing` finds nothing. The
earlier review file the brief mentions was not available to me; this section works from the
brief's checkpoint only.

## The regression tests (round 3)

Both live in `tests/src/core/HardwareIoTestParts2.h` with their slots in
`tests/src/core/HardwareIoTest.cpp:283` and `:288`, and both are deterministic: no thread, no
clock, no sleep, no wait.

* `HardwareIoTest::aDeviceReplacementCancelsARequestedPing`
  (`HardwareIoTestParts2.h:326`): an insert on channel 2 requests a ping, then the engine's device
  is replaced by a `FixedRateAudioDevice` **at the same rate** (`replacement.replaceAt(rate)`,
  `engine->outputSampleRate()` re-checked to prove the rate did not change). Asserts the ping is
  `Idle` immediately after the swap and `measured == -1`, then runs one period and asserts the send
  equals the channel's input block frame for frame (`sendCarries`, `HardwareIoTest.cpp:138-147`) -
  no click, no blanked period.
* `HardwareIoTest::aDeviceReplacementCancelsAWaitingPing`
  (`HardwareIoTestParts2.h:361`): the insert on channel 1 is configured with a send pair and the
  return on inputs 1/2, the ping is claimed by a rendered period (state `Waiting`), the device is
  replaced at the same rate (`Idle` asserted), and only then is an answer above `PingThreshold`
  staged and rendered in. The cancelled ping must stay `Idle` and `measured` must stay `-1`: the
  answer cannot be published for a device that is gone.

The round-2 rate test stays as its own case (`aDeviceResetDropsAPingRequestedAtTheOldRate`,
`HardwareIoTestParts2.h:283`): a ping requested at another rate is dropped before its click, and a
request at the running rate still clicks - so the new cancellation did not over-reject the normal
ping.

## Test matrix

| path | what the test drives | expectation |
|---|---|---|
| normal | request at the running rate, next period | click on frame 0, then `Waiting` (rate test, second half) |
| failure, rate | request recorded at another rate, next period | `Idle`, no click, `measured` stays -1 (round-2 case) |
| failure, same-rate swap | request before a same-rate device replacement | `Idle` after the swap, send equals the block (new) |
| failure, same-rate swap while waiting | claimed ping, swap, answer arrives after | `Idle`, `measured` stays -1 (new) |
| reconfiguration | a fresh request after the swap / rate drop | still clicks (both tests' last phase / rate test) |
| existing cancellation | disable, route change, undo, cancel-vs-period race | unchanged tests still pass |
| audio thread | the added per-period work | nothing - the cancel runs on the installing thread; the period code is unchanged since round 2 |
| platform | header/source | `std::atomic`, Qt signal/slot (Qt 5 and Qt 6), no platform API |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-306-port.r3/logs`.
Builds ran from the worktree root, ctest from `build/tests`.

| Phase | Exact command | Exit | Log |
|---|---|---:|---|
| RED build - the new tests against the unfixed product | `cmake --build build --target HardwareIoTest GranularPitchShifterRealtimeTest -j4` | 0 | `build-1.log` |
| **RED** | `ctest -R '^(HardwareIoTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | **8** | `test-1-red.log` |
| Fix build (`Mixer.h`/`Mixer.cpp`; every target that includes them) | `cmake --build build --target zene HardwareIoTest GranularPitchShifterRealtimeTest -j4` | 0 | `build-2.log` |
| GREEN | `ctest -R '^(HardwareIoTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | **0** | `test-2-green.log` |
| Sibling headers rebuilt (`requestPingAt` public, device header) | `cmake --build build --target zene HardwareIoTest HardwareOutputBusTest MixerInsertLatencyTest GranularPitchShifterRealtimeTest -j4` | 0 | `build-3.log` |
| Family | `ctest -R '^(HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | **0** | `test-3-family.log` (4/4) |
| Qt case count | `./HardwareIoTest` | 0 | `test-3-green-direct.log` (43 passed, 0 failed, 0 skipped) |
| 4b: save the product patch | `git diff -- include/Mixer.h src/core/Mixer.cpp > .../logs/fix.patch` | 0 | `fix.patch`, 51 lines |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | 0 | `apply-reverse.log` |
| 4b: rebuild without it | `cmake --build build --target zene HardwareIoTest -j4` | 0 | `build-4-red.log` |
| **4b RED** | `ctest -R '^(HardwareIoTest)$' --output-on-failure` | **8** | `test-4b-red.log` |
| 4b: restore it | `git apply .../logs/fix.patch` | 0 | `apply-forward.log` |
| 4b: rebuild with it | `cmake --build build --target zene HardwareIoTest HardwareOutputBusTest MixerInsertLatencyTest GranularPitchShifterRealtimeTest -j4` | 0 | `build-5-green.log` |
| **4b GREEN** | `ctest -R '^(HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | **0** | `test-5-green.log` (4/4) |
| Rate guard reverted (temporary edit, captured as a patch) | `git diff -- src/core/HardwareInsert.cpp > .../logs/rate-guard.patch` | 0 | `rate-guard.patch`, 18 lines |
| Rate guard RED | `cmake --build build --target HardwareIoTest -j4`; `ctest -R '^(HardwareIoTest)$' --output-on-failure` | 0; **8** | `build-6-rate-red.log`, `test-6-rate-red.log` |
| Rate guard restored | `git apply -R .../logs/rate-guard.patch` | 0 | `apply-rate-back.log` |
| Rate guard GREEN | `cmake --build build --target zene HardwareIoTest -j4`; `ctest -R '^(HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | 0; **0** | `build-7-rate-green.log`, `test-7-green.log` (4/4) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

The failures, verbatim. Round-3 RED and 4b RED (`test-1-red.log`, `test-4b-red.log`):

```
FAIL!  : HardwareIoTest::aDeviceReplacementCancelsARequestedPing() 'insert.pingState() == HardwareInsert::PingState::Idle' returned FALSE. (a ping requested before the device was replaced survived the swap)
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(346)]
FAIL!  : HardwareIoTest::aDeviceReplacementCancelsAWaitingPing() 'insert.pingState() == HardwareInsert::PingState::Idle' returned FALSE. (a ping already waiting for its answer survived the swap)
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(381)]
Totals: 41 passed, 2 failed, 0 skipped
```

The rate guard's own RED (`test-6-rate-red.log`) - the new cancellation present, only the
`process()` guard reverted:

```
FAIL!  : HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate() Compared values are not the same
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(302)]
Totals: 42 passed, 1 failed, 0 skipped
```

Gate table, final tree (`gates-3.log`), unpiped exit 0 - the same eight rows passed in
`gates-1.log` as well; `gates-2.log` is the run the registration commit fixes (see below):

```
feature-check kads-Q050-306-port (base 34b5e30a2, 13 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: `tests/src/core/FixedRateAudioDevice.h` (new fork test support) enters
`tests/fork-sources.txt` in the position the manifest's own recipe derives, and
`tests/all-sources.txt` in the same sorted position (both manifests must reproduce: the first
attempt appended it at the end and the fork-sources gate refused it - `gates-2.log`, both
manifest rows FAIL; corrected and re-run, `fork-gate-3.log` PASS, `all-sources-1.log` REPRODUCES,
`gates-3.log` all PASS; the two manifest gates on their own: `fork-gate-3.log` exit 0,
`all-sources-1.log` exit 0). `include/Mixer.h` and `src/core/Mixer.cpp` are inherited files, so their
two changes are appended to `tests/upstream-modifications.txt` with a reason. All three lists end
with a newline. The other changed files were already registered as fork sources.

## Round 2 (kept for the record): the rate guard

The finding's first half was ported in round 2 from `feat/050-Q050-306-oc` (`2138c5eeaa`,
`8c9200562a`, `7abccd006c`): `requestPing()` records the rate the device runs at when the request
is made (`src/core/HardwareInsert.cpp:178-187`), `process()` reads it after the acquiring load of
the ping word (`:238`) and drops a `Requested` **or** `Waiting` ping whose rate differs before the
claim (`:239`), and `m_pingSampleRate` is an atomic because the interface thread writes it
(`include/HardwareInsert.h:208-209`). Its evidence is in
`/home/kruzzzzy/.config/kads/zene/state/runs/Q050-306-port.r2/logs/` (`test-1-red.log` exit 8,
`test-2-green.log` exit 0, `test-3-red-without-fix.log` exit 8, `test-4-green.log` exit 0,
`gates-1.log`..`gates-3.log` exit 0), and it is re-proved this round by `test-6-rate-red.log`
(exit 8) and `test-7-green.log` (exit 0).

## Collateral damage and realtime

* Old projects: the saved `<hardwareinsert>` element, `loadMeasurement()` and the `Settings`
  struct are untouched; a replacement that keeps the rate keeps the measured figure (the cancel is
  `cancelPing()`, which keeps the figure - only an in-flight ping is dropped), so delay
  compensation reads exactly what it read before.
* The new code runs on the interface thread (the thread that installs the device), never on the
  audio thread: one loop over the mixer channels and one CAS per insert. Nothing allocates, frees,
  locks, waits, does I/O or emits a signal; the per-period code is unchanged since round 2.
* The connection is context-bound to the `Mixer`, made once in its constructor, and the sender is
  the engine: `Engine::destroy()` deletes both, so no slot outlives its receiver. `Mixer` built
  without an engine (a few unit tests) simply makes no connection.
* Undo, commands and formats: nothing added or changed. `ControlCommandsSnapshot` is untouched.
* The pitch-shifter test still passes with the extracted device (`test-1-red.log`,
  `GranularPitchShifterRealtimeTest`), so the extraction changed no behaviour.

## Self-check

This unit's id starts with `Q050-`, so `submit_check.py` asks the feature questions; each is
answered with the evidence of this session.

* **1. Each new test FAILS with the product change reverted, then PASSES restored.** Yes, twice
  over. The device-cancel tests: `git apply -R logs/fix.patch` (exit 0) + rebuild (exit 0,
  `build-4-red.log`) + `ctest -R '^HardwareIoTest$'` -> **exit 8** (`test-4b-red.log`); restored
  (`git apply`, exit 0) + rebuild (exit 0) + family ctest -> **exit 0** (`test-5-green.log`). The
  rate test: `rate-guard.patch` reverts only the `process()` guard, rebuild (exit 0), ctest ->
  **exit 8** (`test-6-rate-red.log`); `git apply -R` restores it (exit 0), ctest -> **exit 0**
  (`test-7-green.log`).
* **2. Every acceptance criterion is proven by a test I ran.** Round-3 criterion 1 (a requested
  ping does not survive a same-rate replacement or click into it):
  `aDeviceReplacementCancelsARequestedPing`, exit 0 in `test-3-green-direct.log` and
  `test-5-green.log`, exit 8 reverted in `test-4b-red.log`. Criterion 2 (a waiting ping does not
  publish an answer that arrives after the replacement): `aDeviceReplacementCancelsAWaitingPing`,
  same logs. Round-2 criterion (a ping requested at the old rate is dropped on a rate reset):
  `aDeviceResetDropsAPingRequestedAtTheOldRate`, exit 0 `test-7-green.log`, exit 8
  `test-6-rate-red.log`.
* **3. Each edit is ONE undo step, no new command.** No command file appears in the diff
  (`include/Mixer.h`, `src/core/Mixer.cpp`, `include/HardwareInsert.h`, two test sources, the new
  test header, two registration lists, two documents), so no reversibility class moved and the
  canary is untouched. The ping's undo path is unchanged and still one step under the change lock
  (`src/core/ControlCommandsHardwareInsert.cpp:65-76`); `anUndoCancelsThePingItRequested` and
  `aPingMeasuresTheLoopAndFeedsDelayCompensation` pass in the 43 (`test-3-green-direct.log`).
* **4. Nothing added on the audio thread allocates, frees, locks, waits, does I/O or emits a
  signal.** The only new per-device-install code is `Mixer::cancelPendingHardwareInsertPings()`
  (`src/core/Mixer.cpp:1089-1098`), which runs on the installing thread: a range-for over the
  channel vector and `HardwareInsert::cancelPing()` - a bounded compare-and-swap with no
  allocation, lock, wait, `qDebug` or signal. The audio thread's `process()` is byte-identical
  to round 2 (`src/core/HardwareInsert.cpp:232-243`): one relaxed atomic load and one comparison
  more than the base. submit_check's own audio-path scan reports `PASS no allocation, lock, signal
  or I/O added inside audio-path functions`. TSan does not run on this box, so the ordering is
  argued: the swap cancels while the device is stopped (`stopProcessing()` before the emission),
  and the cancel itself is atomic against a period that is still finishing.
* **5. Old projects load and render as before; new data round-trips.** No format change (see
  above); `everythingSurvivesASaveAndLoad`, `savedInsertMeasurementAtAnotherSampleRateIsDiscarded`,
  `liveInsertMeasurementIsDiscardedWhenSampleRateChanges`,
  `malformedInsertLatencyUsesTheMeasuredFigure` and
  `malformedInsertMeasurementKeepsUnknownSentinel` pass in `Totals: 43 passed, 0 failed, 0 skipped`
  (`test-3-green-direct.log`).
* **6. Completeness, real path and agent path.** The user path is the existing Hardware I/O menu
  entry "Measure Insert Latency" (`src/gui/MixerHardwareMenu.cpp:142`) and the agent path is the
  same registered command `mixer.hardware_insert_ping`
  (`src/core/ControlCommandsHardwareInsert.cpp:174`); both reach `requestPing()`, so both are
  covered by the two guards. The device paths covered are `setAudioDevice()` and
  `restoreAudioDevice()` (the round-3 test drives the first, the guard's destructor the second);
  `initDevices()` emits the same signal and cancels nothing because no ping exists yet. Edge cases
  tried: replacement between request and period; replacement while waiting; answer arriving after
  the replacement; rate change without a swap (rate test); a fresh request after either; disable,
  route change and undo (existing tests).
* **7. The GUI test drives the visible control.** Not applicable: no GUI file changed, so the two
  GUI rows are WARN. The existing entry point and its driver
  (`tests/src/gui/MixerInsertLatencyTest.cpp:133`) are unchanged and pass (`test-7-green.log`,
  exit 0).
* **8. Qt 5.15 / MSVC / macOS portability.** The connection uses the Qt 5-and-6 pointer-to-member
  `connect` overload with an explicit `Qt::DirectConnection`; the device double implements the two
  virtuals `AudioDevice` already declares; `setSampleRateForTesting` is the existing
  `LMMS_TESTING` seam. No Qt-6-only API, no `windows.h` names, no `std::filesystem`.
* **Unverified here:** ThreadSanitizer does not run on this box, so the cross-thread argument is a
  design argument plus the fact that both swap paths stop the device first. The `Waiting`-at-a-
  foreign-rate branch of `process()` is no longer unit-driven - after the public `requestPingAt()`
  rewrite there is no seam that changes a waiting ping's recorded rate without also restarting it -
  so it stays as the defensive second line, and the same-rate replacement path it cannot see is
  covered by the swap tests instead.

## Round 4: re-verification of the round-3 fix on this tree

Round 3's checkpoint was confirmed in code on this branch, then re-proved from scratch in
round 4 (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-306-port.r4/logs`):

| Phase | Exact command | Exit | Log |
|---|---|---:|---|
| Baseline build (branch tip `88113c7dff`) | `cmake --build build --target HardwareIoTest -j4` | 0 | `build-1-baseline.log` |
| **Baseline (with fix)** | `ctest -R '^HardwareIoTest$' --output-on-failure` (from `build/tests`) | **0** | `test-1-baseline-green.log` (1/1 passed) |
| 4b: save the swap-cancel patch | `git diff 34b5e30a24..25c117cc8e -- include/Mixer.h src/core/Mixer.cpp > .../logs/fix-mixer-swap.patch` | 0 | `fix-mixer-swap.patch`, 51 lines |
| 4b: reverse it | `git apply -R .../logs/fix-mixer-swap.patch` | 0 | — |
| 4b: rebuild without it | `cmake --build build --target HardwareIoTest -j4` | 0 | `build-2-red.log` |
| **4b RED** | `ctest -R '^HardwareIoTest$' --output-on-failure` | **8** | `test-2-red.log` |
| 4b: restore it | `git apply .../logs/fix-mixer-swap.patch` | 0 | — |
| 4b: rebuild with it | `cmake --build build --target zene HardwareIoTest GranularPitchShifterRealtimeTest HardwareOutputBusTest MixerInsertLatencyTest -j4` | 0 | `build-3-green.log` |
| **4b GREEN (family)** | `ctest -R '^(HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest\|GranularPitchShifterRealtimeTest)$' --output-on-failure` | **0** | `test-3-green-family.log` (4/4) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (all 8 PASS) |
| Pre-submit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> Q050-306-port` | 0 | `submit-1.log` (RESULT: PASS; 4 WARN, 8 ASK) |

Round-4 RED verbatim (`test-2-red.log`) - the rate guard alone is present, only the swap
cancel is reverted:

```
FAIL!  : HardwareIoTest::aDeviceReplacementCancelsARequestedPing() 'insert.pingState() == HardwareInsert::PingState::Idle' returned FALSE. (a ping requested before the device was replaced survived the swap)
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(346)]
FAIL!  : HardwareIoTest::aDeviceReplacementCancelsAWaitingPing() 'insert.pingState() == HardwareInsert::PingState::Idle' returned FALSE. (a ping already waiting for its answer survived the swap)
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(381)]
Totals: 41 passed, 2 failed, 0 skipped
```

Checkpoint audit on this tree:

* `Mixer::cancelPendingHardwareInsertPings()` iterates `m_mixerChannels` calling each insert's
  `cancelPing()` (`src/core/Mixer.cpp:1089-1098`); connected once in `Mixer::Mixer()`
  (`:1081-1085`) to `AudioEngine::sampleRateChanged` with `Qt::DirectConnection`. Both swap paths
  stop the device before emitting (`src/core/AudioEngine.cpp:1424` before `:1429`;
  `:1452` before `:1456`) and restart after (`:1431`, `:1458`); `initDevices()` emits at `:814`
  with no ping possible yet (the mixer is constructed before it, `src/core/Engine.cpp:74-86`).
  `ProjectRenderer::startProcessing()` calls `setAudioDevice` on the GUI thread
  (`src/core/ProjectRenderer.cpp:265-268`), so the direct call lands synchronously.
* The rate guard in `process()` is untouched (`src/core/HardwareInsert.cpp:238-244`).
* The shared double is at `tests/src/core/FixedRateAudioDevice.h:39`, used by both tests; the
  `DeviceReplacement` RAII guard (`tests/src/core/HardwareIoTest.cpp:152-172`) calls
  `storeAudioDevice()`/`setAudioDevice(new FixedRateAudioDevice(engine, engine->outputSampleRate()), false)`
  and restores in its destructor, so the shared engine returns to its original device even on an
  early `QVERIFY` return.
* The rate test uses the public `requestPingAt()` (`tests/src/core/HardwareIoTestParts2.h:299`,
  `include/HardwareInsert.h:117`); no test writes `m_pingSampleRate` (that member appears only in
  the product header/source).
* `git status --porcelain` is empty and there is no untracked `Testing/` in the worktree root
  (only the build tree's own `build/Testing`). The tree is byte-identical to the round-3 tip
  `88113c7dff`: round 3's commits already carry the fix, so round 4 adds only this section and
  the r4 proof manifest - no product change was needed.

## Other findings (not fixed here)

* The ping word still has no generation counter, so a `request -> cancel -> request` cycle returns
  the identical word and a period that read the first request can claim the second. That only
  sends the click for a ping the user asked for again.
* `movePingTo()` and `setMeasured()` give up silently after eight failed swaps
  (`src/core/HardwareInsert.cpp:194-209`, `:211-225`). Bounded by design on the audio path,
  unreachable in practice.
* `Mixer::cancelPendingHardwareInsertPings()` is not called for a `Mixer` built without an engine
  (the connection is skipped); such a mixer has no engine to install a device on either, so no ping
  can be in flight.
