FIXED

# Cluster Q050-306-port: port "Make hardware ping cancellation reset-safe"

IMPLEMENTED - Q050-306-port: the finding is a bug fix (FIXED, line 1); the ported subset of the
accepted Q050-306 feature line is recorded in `docs/050-features/Q050-306-port.md`.

## The finding

```json
{"cluster": "Q050-306-port", "title": "Port: Make hardware ping cancellation reset-safe"}
```

"Reset-safe" is the hardware insert's latency ping across the two resets a device can go
through: a **device reset** (the backend comes back at another sample rate) and a **project
reset** (`ChannelHardwareIo::clear`, `src/core/HardwareIo.cpp:200`, which puts the default
settings back through `setSettings`). The ping's cancellation was made a compare-and-swap
before this session (cluster review-2bc56f391, `src/core/HardwareInsert.cpp:187`), so a cancel
wins against a period already on its way. What was still not reset-safe is the **rate**: a ping
requested just before a device reset fired its click into the device that came back, and waited
for a loop measured at the rate the device no longer ran at.

## Verdict: REAL

The port source is branch `feat/050-Q050-306-oc`, which carries the upstream fix for this
finding:

```
$ git log --all --oneline --grep='Q050-306' -i
359da34e98 docs(mixer): record hardware insert ping cancellation (Q050-306)
261e3a88bd feat(mixer): document hardware insert ping cancellation (Q050-306)
0e3a684714 feat(mixer): cancel an insert latency ping from the Hardware I/O menu (Q050-306)
9f0041dfe9 feat(mixer): word the ping cancel's in-flight click honestly (Q050-306)
8202b11a68 feat(mixer): add mixer.hardware_insert_ping_cancel for the agent surface (Q050-306)
7abccd006c feat(mixer): read the ping's rate after the state it was published with (Q050-306)
8c9200562a feat(mixer): a device reset drops a requested ping instead of clicking (Q050-306)
2138c5eeaa feat(mixer): pin hardware insert ping cancellation against device and project resets (Q050-306)
$ git merge-base --is-ancestor 2138c5eeaa HEAD && echo YES || echo NO
NO
```

Three of those commits are the bug fix (`2138c5eeaa`, `8c9200562a`, `7abccd006c`); the rest
add the user-facing cancel command and the menu item, which this job does not port (the brief
forbids adding a control command for a bug fix - it moves the `ControlCommandsSnapshot`
canary). `git diff HEAD..359da34e98 -- include/HardwareInsert.h src/core/HardwareInsert.cpp`
shows exactly the product change this report describes and nothing else.

What was wrong on this branch before the fix (line numbers are those of the base,
`git show HEAD:...`):

* `src/core/HardwareInsert.cpp:177-180` - `requestPing()` only moved the state to `Requested`
  and recorded no rate, so the request carried no memory of the device it was made against.
* `src/core/HardwareInsert.cpp:225-227` - `process()` dropped a ping at another rate **only
  while it was `Waiting`** (`if (state == PingState::Waiting && m_pingSampleRate != rate)`).
  A ping still `Requested` ran into the claim (`src/core/HardwareInsert.cpp:331`) and sent its
  click, on a period that had never been asked to measure that loop.
* `src/core/HardwareInsert.cpp:330` - `claimPing()` then stored the *current* rate, so once the
  click was out the stale request had become a claim at the new rate and could not be told
  apart from a good one. That is the reset hole: the reset is invisible between the request and
  the period after it.
* `include/HardwareInsert.h:201` - `sample_rate_t m_pingSampleRate = 0;` was a plain member
  written on the audio thread (`claimPing`, `src/core/HardwareInsert.cpp:330`) and read on the
  interface thread (`setSettings`, `src/core/HardwareInsert.cpp:157`). The fix makes the
  interface thread write it too (at request time), so it has to be an atomic.

## The fix

Product files only (`include/HardwareInsert.h`, `src/core/HardwareInsert.cpp`):

* `requestPing()` now asks at the rate the device runs at
  (`src/core/HardwareInsert.cpp:178-181`), through a private `requestPingAt()`
  (`src/core/HardwareInsert.cpp:183-187`, declared at `include/HardwareInsert.h:156`) that
  stores the rate before the state moves to `Requested`.
* `process()` loads that rate after the acquiring load of the ping word
  (`src/core/HardwareInsert.cpp:238`, comment at `:234-237`) and drops the ping **before the
  claim** when the word says `Requested` or `Waiting` and the rate no longer matches
  (`src/core/HardwareInsert.cpp:239`). No click goes out; the ping goes to `Idle` through the
  same compare-and-swap `cancelPing()` uses, so a period already on its way cannot revive it.
* `m_pingSampleRate` is `std::atomic<sample_rate_t>` (`include/HardwareInsert.h:209`), written
  relaxed on both threads (`src/core/HardwareInsert.cpp:185`, `:342`) and read where the
  release compare-and-swap of the state word orders it (`:158`, `:238`). The type was already
  asserted lock-free for `m_measurementRate` (`src/core/HardwareInsert.cpp:42-46`), which is the
  same `std::atomic<sample_rate_t>`.
* `requestPing()`'s documented contract now says a reset in between drops the request
  (`include/HardwareInsert.h:109-112`).

Realtime: the new code on the audio path is one relaxed atomic load and the existing bounded
compare-and-swap. Nothing allocates, frees, locks, waits or logs; the unchanged static asserts
keep both atomics lock-free. Undo paths, settings, save/load and the control commands are
untouched - the undo cancel still takes the change lock and still checks in as one step
(`src/core/ControlCommandsHardwareInsert.cpp:65-76`).

## The regression

`tests/src/core/HardwareIoTest.cpp:238` (slot) and
`tests/src/core/HardwareIoTestParts2.h:283`
`HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate`.

Deterministic: no thread, no clock, no sleep. The device reset is injected as the rate the
request carries - the field a request writes and a period reads
(`insert.m_pingSampleRate = engine->outputSampleRate() + 1`), because no test backend can
restart at another rate. The test compiles against both the fixed and the unfixed header on
purpose (it never calls `requestPingAt`), so the "without the fix" run is a real test failure
and not a build failure.

Test matrix:

| path | what the test drives | expectation |
|---|---|---|
| normal | `requestPing()` at the current rate, then a period | click on the send, state `Waiting` |
| failure (the bug) | request recorded at another rate, then a period | state `Idle`, no click, `measured` stays -1 |
| waiting across a reset | claimed at one rate, recorded rate changed, next period | state `Idle`, nothing published |
| reconfiguration | a new request after the drop | still clicks and waits |
| audio thread | the added work per period | one relaxed load + a CAS; no allocation/lock/wait/log |
| platform | header/source | `std::atomic<std::uint32_t>` only; no Qt or platform API added |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/Q050-306-port.r2/logs`.
Builds and tests ran from the worktree root and from `build/tests`, as stated.

| Phase | Exact command | Exit | Log |
|---|---|---:|---|
| RED build - the test against the unfixed product | `cmake --build build --target HardwareIoTest -j4` | 0 | `build-1.log` |
| **RED** | from `build/tests`: `ctest -R '^HardwareIoTest$' --output-on-failure` | **8** | `test-1-red.log` |
| Fix build (header changed: every target that includes it) | `cmake --build build --target zene HardwareIoTest -j4` | 0 | `build-2.log` |
| **GREEN** | from `build/tests`: `ctest -R '^HardwareIoTest$' --output-on-failure` | **0** | `test-2-green.log` |
| Qt case count | from `build/tests`: `./HardwareIoTest` | 0 | `test-2-green-direct.log` |
| Sibling targets that include the header | `cmake --build build --target HardwareOutputBusTest MixerInsertLatencyTest -j4` | 0 | `build-3.log` |
| The `ctest -R` family | from `build/tests`: `ctest -R 'HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest' --output-on-failure` | **0** | `test-3-family.log` |
| 4b: save the product patch | `git diff -- include/HardwareInsert.h src/core/HardwareInsert.cpp > .../logs/fix.patch` | 0 | `fix.patch` (87 lines) |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | 0 | `apply-reverse.log` |
| 4b: rebuild without the fix | `cmake --build build --target HardwareIoTest -j4` | 0 | `build-3-red.log` |
| **4b RED** | from `build/tests`: `ctest -R '^HardwareIoTest$' --output-on-failure` | **8** | `test-3-red-without-fix.log` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | 0 | `apply-forward.log` |
| 4b: rebuild with the fix | `cmake --build build --target zene HardwareIoTest HardwareOutputBusTest MixerInsertLatencyTest -j4` | 0 | `build-4.log` |
| **4b GREEN** | from `build/tests`: `ctest -R 'HardwareIoTest\|HardwareOutputBusTest\|MixerInsertLatencyTest' --output-on-failure` | **0** | `test-4-green.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

The failure, verbatim from `test-1-red.log` and `test-3-red-without-fix.log` (identical):

```
FAIL!  : HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate() Compared values are not the same
   Actual   (static_cast<int>(insert.pingState()))             : 2
   Expected (static_cast<int>(HardwareInsert::PingState::Idle)): 0
   Loc: [../../tests/src/core/HardwareIoTestParts2.h(302)]
Totals: 40 passed, 1 failed, 0 skipped, 0 blacklisted, 585ms
```

State 2 is `Waiting`: the unfixed period claimed the stale request (and sent its click) instead
of dropping it. With the fix, `test-2-green-direct.log` reads
`PASS   : HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate()` and
`Totals: 41 passed, 0 failed, 0 skipped, 0 blacklisted, 517ms`.

Gate table, final tree, unpiped exit 0 (`gates-3.log`; the same eight rows passed in `gates-1.log`
before the two documents were added and in `gates-2.log` after the first commit):

```
feature-check kads-Q050-306-port (base 34b5e30a2, 6 changed files; logs in .../build/feature-check)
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

Pre-submit check: `python3 .../submit_check.py <worktree> Q050-306-port` - `RESULT: PASS - submit`,
exit 0 (`submit-2.log`); the four rows it leaves at WARN are the GUI path, the GUI test, an agent
command and the manual for a *new user-facing action*, which this bug-fix port deliberately does
not add (see `docs/050-features/Q050-306-port.md`), and the first run's two FAILs (the feature
verdict word and the missing feature record) are fixed in the second commit (`submit-1.log`,
`submit-2.log`).

Registration: all the changed files are already fork sources
(`tests/fork-sources.txt`: `include/HardwareInsert.h`, `src/core/HardwareInsert.cpp`,
`tests/src/core/HardwareIoTest.cpp`, `tests/src/core/HardwareIoTestParts2.h`); no inherited
file was changed, so `tests/upstream-modifications.txt` is untouched.

## Collateral damage check

* Old projects: the saved `<hardwareinsert>` element and `loadMeasurement()` are unchanged; the
  measurement's own rate binding (`normalizeMeasurementContext`, `m_measurementRate`) is
  untouched.
* `setSettings()` behaves as before for every state it already handled: it still drops a
  `Waiting` ping whose claim rate differs (`src/core/HardwareInsert.cpp:157-159`), still drops
  on a route change or a disable.
* The four existing ping tests (`aPingMeasuresTheLoopAndFeedsDelayCompensation`,
  `disablingAnInsertCancelsAnInProgressPing`, `changingAnInsertRouteCancelsAnInProgressPing`,
  `aCancelledPingIsNotRevivedByAPeriodThatHadReadTheRequest`) and the GUI latency test
  (`MixerInsertLatencyTest`) pass unchanged.
* No control command, no undo step, no saved-data format change.

## Self-check

This unit's id starts with `Q050-`, so `submit_check.py` reads it as a feature unit and asks the
feature questions. Each is answered below with the evidence from this session.

* **1. Each new test FAILS with the product change reverted, then PASSES restored.** Yes - step
  4b, in this order: `git diff -- include/HardwareInsert.h src/core/HardwareInsert.cpp >
  .../logs/fix.patch` (exit 0), `git apply -R .../logs/fix.patch` (exit 0), `cmake --build build
  --target HardwareIoTest -j4` (exit 0, `build-3-red.log`), `ctest -R '^HardwareIoTest$'
  --output-on-failure` from `build/tests` -> **exit 8** (`test-3-red-without-fix.log`), then
  `git apply .../logs/fix.patch` (exit 0), rebuild (exit 0, `build-4.log`), `ctest -R
  'HardwareIoTest|HardwareOutputBusTest|MixerInsertLatencyTest'` -> **exit 0**
  (`test-4-green.log`). The same test had already failed before the fix existed at all:
  `test-1-red.log`, exit 8.
* **2. Every acceptance criterion is proven by a test I ran.** The one product criterion this
  port carries - "a ping requested at the old device rate is dropped by a device reset instead
  of clicking into the new device" (the accepted record's criterion 1,
  `docs/050-features/Q050-306.md` on `feat/050-Q050-306-oc`) - is proven by
  `HardwareIoTest::aDeviceResetDropsAPingRequestedAtTheOldRate`: PASS in `test-2-green.log`
  (exit 0) and `test-4-green.log` (exit 0), FAIL at `HardwareIoTestParts2.h(302)` in
  `test-1-red.log` and `test-3-red-without-fix.log` (exit 8). The accepted record's other five
  criteria belong to the cancel command and the menu entry, which this job does not port (see
  `docs/050-features/Q050-306-port.md`), so they are not criteria here.
* **3. Each edit is ONE undo step, no new command.** Nothing in the diff registers, changes or
  reclassifies a command: the changed files are `include/HardwareInsert.h`,
  `src/core/HardwareInsert.cpp` and the two test files (`git diff --name-only` of the commit).
  No new undo step exists to make; the ping's undo path is untouched and still one step under
  the change lock (`src/core/ControlCommandsHardwareInsert.cpp:65-76`), and
  `anUndoCancelsThePingItRequested` + `aPingMeasuresTheLoopAndFeedsDelayCompensation` (undo
  depth assertions) pass in the 41 (`test-2-green-direct.log`).
* **4. Nothing added on the audio thread allocates, frees, locks, waits, does I/O or signals.**
  The audio-path functions touched, and what each gained: `HardwareInsert::process()` - one
  relaxed `std::atomic<sample_rate_t>` load (`src/core/HardwareInsert.cpp:238`) and one widened
  comparison (`:239`), the existing bounded compare-and-swap (`movePingTo`, `:194-209`) is
  reused; `claimPing()` (`:329-348`) - a plain store replaced by a relaxed atomic store
  (`:342`); `requestPingAt()` (`:183-187`) runs on the interface thread only. No allocation,
  free, mutex, wait, I/O or signal in any of them, and no Qt call at all. The two lock-free
  assertions for `std::atomic<std::int64_t>` and `std::atomic<sample_rate_t>`
  (`src/core/HardwareInsert.cpp:42-46`) still hold. submit_check's own audio-path scan reports
  `PASS no allocation, lock, signal or I/O added inside audio-path functions`. ThreadSanitizer
  does not run on this box, so the cross-thread ordering is argued, not measured: the rate is
  stored relaxed before the release compare-and-swap that publishes `Requested`/`Waiting`, and
  the period's acquiring load of the state word orders the rate with it (`:234-237`).
* **5. Old projects load and render as before; new data round-trips.** No format change: the
  saved `<hardwareinsert>` element, `loadMeasurement()` and the `Settings` struct are untouched
  (`git diff -- include/HardwareInsert.h src/core/HardwareInsert.cpp` writes no
  `Settings` field and no attribute). `everythingSurvivesASaveAndLoad`,
  `savedInsertMeasurementAtAnotherSampleRateIsDiscarded`,
  `liveInsertMeasurementIsDiscardedWhenSampleRateChanges`,
  `malformedInsertLatencyUsesTheMeasuredFigure` and `malformedInsertMeasurementKeepsUnknownSentinel`
  all pass in `Totals: 41 passed, 0 failed` (`test-2-green-direct.log`).
* **6. Completeness, real path and agent path.** The user path is the existing Hardware I/O
  menu item "Measure Insert Latency" (`src/gui/MixerHardwareMenu.cpp:142`) and the agent path is
  the same registered command `mixer.hardware_insert_ping`
  (`src/core/ControlCommandsHardwareInsert.cpp:174`); both reach `requestPing()`, which now
  records the rate, so both are reset-safe. Edge cases tried: reset between the request and the
  next period (the regression); reset while the ping waits; a fresh request after the reset
  (still clicks - no over-rejection); disable, route change and the undo cancel (existing
  tests, still green); project reset through `setSettings(defaults)` (existing
  `disablingAnInsertCancelsAnInProgressPing` and `changingAnInsertRouteCancelsAnInProgressPing`).
  No target, row or generation is renamed, added or removed.
* **7. The GUI test drives the visible control.** Not applicable: no GUI file changed here, so
  submit_check's two GUI rows are WARN, not FAIL. The GUI entry point that exists
  (`src/gui/MixerHardwareMenu.cpp:142`) is unchanged and its driver,
  `tests/src/gui/MixerInsertLatencyTest.cpp:133`, is unchanged and passes (`test-3-family.log`,
  exit 0) - driving it here would re-test the same unchanged widget.
* **8. Qt 5.15 / MSVC / macOS portability.** The fix adds no Qt API and no platform API: the
  header already included `<atomic>`, `<bit>`, `<cstdint>` and already held a
  `std::atomic<sample_rate_t>` member; the change makes a second member of that same type and
  moves a store into a small private method. No `windows.h` names, no `std::filesystem`, no
  Qt-6-only call. `sample_rate_t` is `std::uint32_t` (`include/LmmsTypes.h:42`), and the existing
  `static_assert(std::atomic<sample_rate_t>::is_always_lock_free)` would refuse a target where
  it is not.
* **Unverified here:** the device reset is exercised through the injected rate (the field a
  request writes and a period reads), not by restarting a real backend at another rate - no test
  backend on this box can do that. Local TSan does not run, so concurrency is argued, not
  measured.

## Other findings (not fixed here)

* The ping word has no generation counter, so a `request -> cancel -> request` cycle returns
  the identical word and a period that read the first request can claim the second one. That
  only sends the click for a ping the user asked for again, so it is not a defect; a generation
  counter would close it.
* `movePingTo()` and `setMeasured()` give up silently after eight failed swaps
  (`src/core/HardwareInsert.cpp:194-209`, `:211-225`). Bounded by design on the audio path,
  unreachable in practice, but a lost move would be silent.
