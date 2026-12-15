FIXED

4598: FIXED

# Cluster 4598: "JACK shutdown can leave capture status falsely open"

## Verdict: REAL, fixed (round 2)

When the JACK server drops the client, JACK calls `AudioJack::shutdownCallback()`
(`src/core/audio/AudioJack.cpp:527`). At the branch base (`3436a808`) that callback only set
`m_client` to null and emitted `zombified()`, which is queued to `restartAfterZombified()`
(`:107`, `:139`). Nothing on that path called `AudioInputPath`, so the last thing published stayed
in force: the `publishOpen` in `startProcessingImpl()` (`:345`). `AudioInputPath::live().open`
remained true with the dead client's channel count, and `recordableChannelCount()`
(`src/core/AudioInputPath.cpp:242`) kept validating record routes against them. That held
indefinitely when the restart failed: the failure branch of `restartAfterZombified()` only shows
a message box. The destructor does not repair it either, because it publishes closed only while
`m_client != nullptr` (`:125-131`).

## Round 3: what changed after the review

The submit check flagged the two `if (opened) { QSKIP(...) }` lines as weakening the test. Round 3
replaces both with the hard precondition
`QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name");`
(`tests/src/core/AudioJackPortRestartTest.cpp:100`, `:121`). The product code is unchanged since
round 2 (HEAD `b8fec1d88e`).

I reran the proof. DeepSeek ran it with logs under `build/`; I moved them to
`/home/kruzzzzy/.config/kads/zene/state/runs/4598.r3/logs` and checked them myself.
Each command's EXIT is recorded in `NN.exit` beside its log:
1. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 01-build-green.log 2>&1` → EXIT=0
2. `cd build/tests && ./AudioJackPortRestartTest > 02-slots-green.log 2>&1` → EXIT=0 (`Totals: 6 passed, 0 failed, 0 skipped`)
3. `git diff 3436a808 -- src/core/audio/AudioJack.cpp include/AudioJack.h > fix.patch && git apply -R fix.patch` → EXIT=0
4. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 03-build-revert.log 2>&1` → EXIT=0 (the test builds against base product code)
5. `cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > 04-test-revert.log 2>&1` → **EXIT=8**
   - `FAIL! shutdownClosesCaptureAndAFailedRestartKeepsItClosed() '!AudioInputPath::live().open' returned FALSE.` (`:106`)
   - `FAIL! captureReadsClosedWhenTheRestartIsRequested() '!openWhenRequested' returned FALSE.` (`:134`)
   - `Totals: 4 passed, 2 failed, 0 skipped`
6. `git apply fix.patch` → EXIT=0
7. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 05-build-reapply.log 2>&1` → EXIT=0
8. `cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > 06-test-reapply.log 2>&1` → **EXIT=0**
9. `ctest -R "AudioDeviceDiagnosticsTest|AudioJackPortRestartTest|RecordingInputPathTest" --output-on-failure > 07-test-family.log 2>&1` → EXIT=0 (`100% tests passed out of 3`)
10. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 08-gates.log 2>&1` → EXIT=0 (`RESULT: PASS`)

After the re-apply, `git diff 3436a808 -- src include` is byte-identical to `fix.patch` (`cmp`).

Delegation (round 3): Sonnet and Haiku were unavailable. DeepSeek ran steps 1-10. I made the
two-line test edit, checked the logs and wrote the report, the manifest and the commit.

## Round 2: what changed after the review

The reviewer found that the round-1 tests called a helper (`restartCapture`) that the change itself
introduced, so with the whole product change reversed the test could not compile. Round 2:
- Removes the round-1 seam. `include/AudioJack.h` and `src/core/audio/AudioJack.cpp` are restored
  to `3436a808`, so `reopenAfterShutdown()` and `restartCapture()` are gone.
- Fixes at the cause instead. The product change against the base is now one hunk
  (`logs/fix.patch`, 16 lines).
- The regression drives only code that exists at the base: the `AudioJack` constructor,
  `shutdownCallback()`, `initJackClient()` (the restart's reopen) and the `zombified()` signal.
  `AudioJackPortRestartTest` is already a friend at the base.

## Fix

`shutdownCallback()` publishes `AudioInputPath::publishClosed("JACK server shut the client down")`
before it queues the restart (`src/core/audio/AudioJack.cpp:535`).
- A restart that fails, or never runs, now leaves capture reported closed.
- A successful restart republishes open through `startProcessingImpl()` (`:345`), as before.

Thread reasoning (I could not run TSan locally; this is from the design):
- JACK's API says the callback "is executed from another thread"
  (https://jackaudio.org/api/group__ClientCallbacks.html).
- In jack2 (https://raw.githubusercontent.com/jackaudio/jack2/develop/common/JackClient.cpp),
  `ShutDown()` runs the callback once (it then clears it). It is called from two places:
  - `JackClient::Error()`, which first calls `fThread.DropSelfRealTime()` and deactivates the
    client, and terminates the thread straight after;
  - the server's `kShutDownCallback` notification.
- Either way no process cycle of this client follows, so the lock in `publishClosed` cannot cost
  a period.
- The existing `emit zombified()` on the queued connection already posts a Qt event from the same
  place, which takes a lock and allocates. The fix adds nothing of a new kind there.
- The `AudioInputPath` mutex is taken only by short publish/read sections that never call back
  into JACK, so there is no lock-order cycle. The process callback's capture counters are atomics.

Callers and siblings:
- `shutdownCallback` is registered once, by `jack_on_shutdown` in `initJackClient()`.
- The destructor path (`:125-131`) is unchanged. After a shutdown `m_client` is null, so it does
  not publish again.
- ALSA publishes on its own failure paths (`src/core/audio/AudioAlsa.cpp:376`).

No control command, project file, saved data or undo path is touched.

## Regression test

`tests/src/core/AudioJackPortRestartTest.cpp`, an existing file:
- `initTestCase` sets `JACK_DEFAULT_SERVER` to a per-process server name nobody runs and
  `JACK_NO_START_SERVER=1` (`:49`), the same technique `AudioDeviceDiagnosticsTest.cpp:301` uses.
  Every `jack_client_open` therefore fails at once: no server, no timing, no sleeps. It then calls
  `Engine::init(true)` for the `AudioEngine*` the device needs.
- `shutdownClosesCaptureAndAFailedRestartKeepsItClosed` (`:96`) does the following:
  1. Builds an `AudioJack`, whose open fails.
  2. Publishes a 4-channel capture as open.
  3. Calls `AudioJack::shutdownCallback(&jack)`, what JACK runs.
  4. Expects the client to be null, `live().open == false`, a non-empty reason and
     `recordableChannelCount() == DefaultChannels`.
  5. Runs the restart's reopen, `initJackClient()`, which fails.
  6. Expects capture still closed with `DefaultChannels`.
- `captureReadsClosedWhenTheRestartIsRequested` (`:117`): a direct-connection slot on
  `zombified()` records `live().open` when the restart is requested. It expects exactly one
  request and `open == false`.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4598.r2/logs)

DeepSeek ran steps 1-10 with logs under `build/`. Its sandbox could not write to the log folder,
so I moved the logs there afterwards and checked them myself.
1. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 01-build-green.log 2>&1` → EXIT=0
2. `cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > 02-test-green.log 2>&1` → EXIT=0
3. `git diff 3436a808 -- src/core/audio/AudioJack.cpp include/AudioJack.h > fix.patch && git apply -R fix.patch` → EXIT=0
   - This reverses the whole product change against the branch base.
4. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 03-build-revert.log 2>&1` → EXIT=0
   - The test builds against base product code.
5. `ctest -R AudioJackPortRestartTest --output-on-failure > 04-test-revert.log 2>&1` → **EXIT=8**
   - `FAIL! shutdownClosesCaptureAndAFailedRestartKeepsItClosed() '!AudioInputPath::live().open' returned FALSE. AudioJackPortRestartTest.cpp(106)`
   - `FAIL! captureReadsClosedWhenTheRestartIsRequested() '!openWhenRequested' returned FALSE. AudioJackPortRestartTest.cpp(134)`
   - `Totals: 4 passed, 2 failed, 0 skipped`
6. `git apply fix.patch` → EXIT=0
7. `cmake --build build --target zene AudioJackPortRestartTest -j4 > 05-build-reapply.log 2>&1` → EXIT=0
8. `ctest -R AudioJackPortRestartTest --output-on-failure > 06-test-reapply.log 2>&1` → **EXIT=0**
9. `ctest -R "AudioDeviceDiagnosticsTest|AudioJackPortRestartTest|RecordingInputPathTest" --output-on-failure > 07-test-family.log 2>&1` → EXIT=0 (`100% tests passed out of 3`)
10. `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 08-gates.log 2>&1` → EXIT=0 (all eight gates PASS, `RESULT: PASS`)
11. (me) `cd build/tests && ./AudioJackPortRestartTest > 09-slots-green.log 2>&1` → EXIT=0
    - `Totals: 6 passed, 0 failed, 0 skipped`. Both new slots PASS and none was skipped.

I confirmed that `fix.patch` is byte-identical to `git diff 3436a808 -- src include` after the
re-apply (`cmp`).

Registration (`tests/upstream-modifications.txt`):
- The cluster 4598 line for `include/AudioJack.h` is removed, since the header is back to base.
- The `src/core/audio/AudioJack.cpp` line now describes the `shutdownCallback` change.

Delegation: Sonnet and Haiku were unavailable this session (model rest limit). DeepSeek ran the
build, test, revert and re-apply sequence, the family run and the gates. I wrote the fix, the test
rewrite and the registration myself; each was under about 60 lines. I also reviewed the logs and
wrote the report, the manifest and the commit.

## Self-check

- **Fails without the fix, passes with it:** with every product hunk reversed against the base
  `3436a808`, the test builds (step 4, EXIT=0) and fails on its behavioural assertions (step 5,
  EXIT=8, the two FAIL! lines above). Restored, it passes (step 8, EXIT=0; step 11, 6 passed and
  0 skipped).
- **Deterministic:**
  - The server name nobody runs plus `JACK_NO_START_SERVER` makes every client open fail
    immediately.
  - The shutdown is driven by calling `shutdownCallback` directly.
  - The restart request is observed through a `Qt::DirectConnection` slot.
  - There is no clock, sleep, server or second thread.
  - The failed open is a hard precondition. Each slot asserts
    `QVERIFY2(!opened, "a JACK server accepted the client despite the unreachable server name")`,
    so if a host's JACK ever accepted the client, the test fails instead of skipping. Round 3: the
    green run shows 6 passed, 0 skipped (`r3/logs/02-slots-green.log`).
- **Cause and completeness:** the publish sits where the client dies
  (`AudioJack.cpp:535`), before the restart is queued. It therefore covers a failed restart, a
  restart that opens but cannot activate, and a device destroyed after a shutdown. The destructor
  and `startProcessingImpl` publishes are unchanged. Thread safety is argued under "Fix".
  `AudioDeviceDiagnosticsTest` and `RecordingInputPathTest` still pass (step 9).
- **No collateral damage:** no project, save-file, command, undo or limit code changed. Only the
  capture state after a JACK shutdown changes, and that is the bug. Gates `RESULT: PASS` (step 10).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is FIXED.

## Other findings

- `restartAfterZombified()` (`AudioJack.cpp:139`) calls `gui::getGUI()->mainWindow()`
  unconditionally, so a JACK shutdown in a session without a GUI would dereference null. It is
  outside this cluster and not fixed here.
