FIXED

# Cluster new-p14-180: WinMM device refresh drops active subscriptions

## Verdict: REAL

- `src/core/midi/MidiWinMM.cpp` (`updateDeviceList()` = `closeDevices()` + `openDevices()`): `closeDevices()` did `m_inputSubs.clear()` and called `MidiWinMMOutput::clearDevices()`, which did `m_subscriptions.clear()` (`include/MidiWinMMOutput.h`, `clearDevices()`). `openDevices()` / `setDevices()` rebuild only the device lists, so after a refresh no port was routed to any device although the port still showed its selection.
- Subscriptions are keyed by device *name* (`m_inputSubs[dest]`, `m_subscriptions[dest]`), not by handle, and routes are built from devices x subscriptions (`publishRoutes()`), so keeping the maps is enough to serve the reopened handles. `removePort()` / `applyPortMode()` still drop a port's entries, so a destroyed or mode-changed port is not kept.
- Note: nothing in the tree connects a signal to `updateDeviceList()` (private, no caller found with fff grep in `src/core/midi`), so today it is only reachable through that method; the defect is in the method and fixed there.

## Fix

- `include/MidiWinMMOutput.h`: `clearDevices()` no longer clears `m_subscriptions` (still refuses submits, bumps the generation, waits out in-flight sends, empties the device list, republishes).
- `src/core/midi/MidiWinMM.cpp`: `closeDevices()` no longer clears `m_inputSubs`. This Windows-only half is not compiled on Linux (`LMMS_HAVE_WINMM`), so no test drives it; it is the same one-line removal and is unverified by a build here.
- Subscriptions to a device that is absent after a refresh stay stored and become active again when that device name returns (tested). Explicit unsubscribe after a refresh still works (tested).
- No audio-thread change: `processOutEvent` is untouched; `m_subscriptions` is only touched on the GUI thread as before. No control command added. TSan does not run here; reasoning only.
- `tests/mutations/new-p9-276/{allocating-search,inline-send,no-generation-bump,no-inflight-wait}.patch`: only hunk offsets / one context line (`m_subscriptions.clear();` -> `publishRoutes();`) updated so the same mutations still apply (`git apply --check` EXIT 0 for all seven patches). The mutations themselves are unchanged.

## Test matrix

Tests: `MidiWinMMShortMessageTest::subscriptionSurvivesDeviceRefresh` and `::subscriptionFollowsDeviceAcrossRefresh` (bodies in the companion header `tests/src/core/MidiWinMMSubscriptionRefreshTest.h`, because the test file was at 485/500 lines). They drive the production `MidiWinMMOutput` with the non-threaded test pump (no sleeps, no timing).

| Path | Case |
| --- | --- |
| normal | subscribe, refresh (clearDevices + setDevices with new handle), event reaches the new handle |
| reconfiguration | device absent -> nothing sent; device returns -> sent to new handle; unsubscribe -> nothing sent |
| failure/exhaustion | unchanged queue-full tests still pass (14 pre-existing cases) |
| audio thread | `submissionIsAllocationFree` still passes |
| platform | Windows input half compiled out here; not built |

## Commands

RED (test added, fix not applied):
- `cmake --build build --target MidiWinMMShortMessageTest -j4` EXIT=0 (`build-1-red.log`)
- `cd build/tests && ctest -R '^MidiWinMMShortMessageTest$' --output-on-failure` EXIT=8 (`test-1-red.log`): `FAIL! subscriptionSurvivesDeviceRefresh() ... Actual (output.drainForTesting()): 0 Expected: 1`, same for `subscriptionFollowsDeviceAcrossRefresh()`; 14 passed, 2 failed.

GREEN:
- `cmake --build build --target zene MidiWinMMShortMessageTest -j4` EXIT=0 (`build-2-green.log`)
- `ctest -R '^MidiWinMMShortMessageTest$'` EXIT=0 (`test-2-green.log`)

4b (`git diff -- include src > logs/fix.patch`):
- `git apply -R logs/fix.patch` EXIT=0; build EXIT=0 (`build-3-red-reversed.log`); ctest EXIT=8 (`test-3-red-reversed.log`, 14 passed, 2 failed)
- `git apply logs/fix.patch` EXIT=0; build `zene MidiWinMMShortMessageTest` EXIT=0 (`build-4-green.log`); ctest EXIT=0 (`test-4-green.log`)

Gates: see `gate-*.log` in the log folder; results are recorded in the Self-check section.

## Other findings

- `MidiWinMM::handleInputEvent` runs on the WinMM callback thread while the GUI thread mutates `m_inputSubs` (already reported as BLOCKED in cluster new-p9-277); not changed here.
- `updateDeviceList()` in `MidiWinMM` has no trigger at all (never connected), so device hot-plug is not detected on Windows; not changed here.

Delegation: none. Haiku was unavailable (plan limit) and the DeepSeek worker was not used; the builds, test runs and edits were small enough to do directly.

## Self-check

- Red/green: with the product diff reversed the test run exits 8 (2 failed: `test-3-red-reversed.log`); with it applied exit 0 (`test-4-green.log`). The first RED (before any fix) was also exit 8 (`test-1-red.log`). The test builds and fails on its behaviour assertion (`drainForTesting()` 0, expected 1), not on a missing helper: it only uses `MidiWinMMOutput` API that exists on the base.
- Deterministic: `MidiWinMMOutput(sink, false)` is the non-threaded test pump; the test calls `drainForTesting()` itself. No sleeps, timestamps, threads or waits; port identities are fixed fake pointers that are never dereferenced.
- Cause and completeness: both stores of the subscriptions were checked: `m_inputSubs` (`MidiWinMM.cpp`, `closeDevices()`) and `m_subscriptions` (`MidiWinMMOutput.h`, `clearDevices()`); `clearDevices()` has one production caller (`closeDevices()`) and the destructor path (`~MidiWinMM` -> `closeDevices()`) just destroys the members afterwards. `removePort()` and `applyPortMode()` still remove a port's entries. The input half is Windows-only and not built or run here (unverified).
- No collateral damage: no saved-data or project format involved; no limit added. `clearDevices()` still refuses submits, bumps the generation, waits out in-flight sends and empties the device list, so the p9-276 tests (`clearDevicesDiscardsQueuedCommandsAndStopsSends`, `clearDevicesWaitsForInFlightSink`) still pass (14 pre-existing cases pass). The p9-276 mutation patches still apply (`git apply --check` EXIT 0).
- Not ALREADY-FIXED / FALSE-POSITIVE: verdict is FIXED.
- Gates: `feature_check.py` EXIT=0, RESULT PASS (`gate-2.log`); the first run failed only because the new header was untracked.
