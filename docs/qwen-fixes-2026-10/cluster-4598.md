FIXED

4598: FIXED

# Cluster 4598: "JACK shutdown can leave capture status falsely open"

## Verdict: REAL, fixed

When the JACK server shuts the client down, `AudioJack::shutdownCallback()`
(`src/core/audio/AudioJack.cpp:553`) sets `m_client` to null and emits `zombified()`.
`zombified()` is connected with a queued connection to `restartAfterZombified()` (`:107`, `:139`).
That slot reopens through `reopenAfterShutdown()` (`:163`), and before this fix nothing on the
path told `AudioInputPath` anything. The last thing published was
`AudioInputPath::publishOpen(...)` in `startProcessingImpl()` (`:371`). So after a shutdown, and
for good if the restart failed, `AudioInputPath::live().open` stayed true with the dead client's
channel count. `AudioInputPath::recordableChannelCount()` (`src/core/AudioInputPath.cpp:242`) then
kept validating record routes against the old device's channels. The destructor (`:130`) does not
publish a close for the dead client either, because it only publishes when `m_client != nullptr`.

## Fix

- Commit 1 (seam, no behaviour change): `reopenAfterShutdown()` runs its reopen step through a new
  private static, `AudioJack::restartCapture(const std::function<bool()>& reopen)`
  (`include/AudioJack.h:130`, `src/core/audio/AudioJack.cpp:176`). The regression injects its own
  reopen step through it, so the test needs no JACK server.
- Commit 2 (the fix): `restartCapture` calls `AudioInputPath::publishClosed("JACK server shut the
  client down")` before the reopen (`:181`). If the reopen fails, it calls
  `AudioInputPath::publishUnavailable(configuredPlan().device, reason)` (`:183`). A successful
  reopen goes through `startProcessing()`, and `startProcessingImpl()` publishes the new client's
  capture open as before (`:371`). A reopen that opens a client but cannot activate it now leaves
  capture reported closed. Before the fix it reported the dead device as open.
- Thread choice: the publish happens in the queued slot on the control thread, not in
  `shutdownCallback`. JACK's API says the shutdown callback "is executed from another thread" and
  "must be written as if it were an asynchronous POSIX signal handler ... use only async-safe
  functions" (https://jackaudio.org/api/group__ClientCallbacks.html). `AudioInputPath::publish*`
  takes a `std::mutex` and assigns `QString`s (`src/core/AudioInputPath.cpp:205-224`), so it must
  not run there. Nothing new runs on the audio or process thread.
- Trade-off: between the shutdown callback and the queued slot, `live()` still reports the old
  device open for one event-loop turn. Closing that window would mean taking a lock in the
  async-signal-safe callback, which is a larger realtime risk than the window itself.
- Callers and siblings: `restartCapture` is called only from `reopenAfterShutdown`, and that only
  from `restartAfterZombified`. The destructor path (`:125-133`) is unchanged: after a failed
  restart `m_client` is null, so it does not publish a second time, and after a successful restart
  it publishes closed as before. ALSA already publishes unavailable or closed on its own failure
  paths (`src/core/audio/AudioAlsa.cpp:376`). Nothing else about a working JACK session changes.
  No control commands, saved data or undo are involved.

## Regression test

`tests/src/core/AudioJackPortRestartTest.cpp` (existing JACK restart test, `ctest -R AudioJackPortRestartTest`):
- `failedRestartAfterShutdownClosesCapture` (`:76`): publishes a 4-channel capture as open, then
  runs `restartCapture` with a reopen step that fails. It expects `live().open == false`, a
  non-empty reason, and `recordableChannelCount() == DefaultChannels`.
- `restartPublishesClosedBeforeReopening` (`:97`): the reopen step records `live().open` (it must
  be false), publishes a 6-channel capture as open and succeeds. It expects open with 6 channels.

Neither slot uses timing, sleeps or a JACK server.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4598.r1/logs)

RED, test written on top of the seam commit, before the fix:
- `cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/01-build-red.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R AudioJackPortRestartTest --output-on-failure > logs/02-test-red.log 2>&1` → EXIT=8
  - `FAIL! failedRestartAfterShutdownClosesCapture() '!AudioInputPath::live().open' returned FALSE. AudioJackPortRestartTest.cpp(91)`
  - `FAIL! restartPublishesClosedBeforeReopening() '!openDuringReopen' returned FALSE. AudioJackPortRestartTest.cpp(118)`

GREEN, with the fix:
- `cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/03-build-green.log 2>&1` → EXIT=0
- `ctest -R AudioJackPortRestartTest --output-on-failure > logs/04-test-green.log 2>&1` → EXIT=0 (`Test #686: AudioJackPortRestartTest ... Passed`)

Step 4b, proof that the test catches the bug:
- `git diff -- src/core/audio/AudioJack.cpp > logs/fix.patch && git apply -R logs/fix.patch` → EXIT=0
- `cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/05-build-revert.log 2>&1` → EXIT=0
- `ctest -R AudioJackPortRestartTest --output-on-failure > logs/06-test-revert.log 2>&1` → EXIT=8 (same two FAIL! lines; `Totals: 4 passed, 2 failed`)
- `git apply logs/fix.patch` → EXIT=0
- `cmake --build build --target zene AudioJackPortRestartTest -j4 > logs/07-build-reapply.log 2>&1` → EXIT=0
- `ctest -R AudioJackPortRestartTest --output-on-failure > logs/08-test-reapply.log 2>&1` → EXIT=0

Header includers and the family that shares the capture state:
- `cmake --build build --target AudioDeviceDiagnosticsTest -j4 > logs/10-build-diagnostics.log 2>&1` → EXIT=0 (the other test that includes `AudioJack.h`)
- `ctest -R "AudioDeviceDiagnosticsTest|AudioJackPortRestartTest|RecordingInputPathTest" --output-on-failure > logs/11-test-family.log 2>&1` → EXIT=8: `RecordingInputPathTest (Not Run)`, because its executable had not been built yet. The other two passed.
- `cmake --build build --target RecordingInputPathTest -j4` → EXIT=0. DeepSeek ran this. Its log redirect was not writable from its session, so there is no log file in the folder, and I am relying on DeepSeek's report for this build. The ctest rerun below found and ran the binary.
- `ctest -R "AudioDeviceDiagnosticsTest|AudioJackPortRestartTest|RecordingInputPathTest" --output-on-failure > logs/12-test-family.log 2>&1` → EXIT=0 (`100% tests passed out of 3`)

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/09-gates.log 2>&1` → EXIT=0
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length: all PASS; `RESULT: PASS`)

Registration: `tests/upstream-modifications.txt` already had the cluster 4598 lines for
`include/AudioJack.h` and `src/core/audio/AudioJack.cpp`. I updated the header line to name
`restartCapture()`. No new product file was added.

Delegation: Sonnet wrote the two regression slots I designed and ran the RED build and test
(logs 01/02). Haiku ran the GREEN run, the step 4b revert and re-apply runs, and the gates
(logs 03-09). A second Haiku run rebuilt and ran the other `AudioJack.h` includer and the
capture-state family (logs 10/11). DeepSeek built `RecordingInputPathTest`, and I reran that family's ctest myself (log 12). I wrote the seam and the fix myself (about 10 product lines),
reviewed every diff and log, and wrote the report, the manifest and the commits.

## Other findings

- None.

## Self-check

- **Fails without the fix, passes with it:** with `src/core/audio/AudioJack.cpp` reverted
  (`git apply -R logs/fix.patch`, EXIT=0) the rebuilt test exits EXIT=8, and both new slots fail
  (`logs/06-test-revert.log`). With the fix re-applied (`git apply logs/fix.patch`, EXIT=0) it exits
  EXIT=0 (`logs/08-test-reapply.log`). The first RED run, before the fix was written, was also
  EXIT=8 (`logs/02-test-red.log`).
- **Deterministic:** the test drives the private static seam `AudioJack::restartCapture(reopen)`
  (`include/AudioJack.h:130`) with an injected lambda in place of the JACK reopen, and fixed
  values: 4 then 6 channels at 48000 Hz, through `AudioInputPath::publishOpen`. No JACK server, no
  clock, no sleeps, no threads. The two existing slots are unchanged.
- **Cause and completeness:** the cause is that the shutdown and restart path never published
  capture state (`AudioJack.cpp:553` callback, `:139` slot, `:163` reopen). The fix publishes in
  `restartCapture` (`:176-186`), which is reached only from `reopenAfterShutdown`, which is called
  only from `restartAfterZombified`. A successful reopen still publishes open through
  `startProcessingImpl` (`:371`). The destructor (`:125-133`) neither double-publishes after a failed
  restart (`m_client` is null) nor stops publishing closed after a successful one. The publish is
  kept out of `shutdownCallback`, which JACK requires to be async-signal-safe, so nothing new runs
  on JACK's threads. The other `AudioJack.h` includer (`AudioDeviceDiagnosticsTest`) and
  `RecordingInputPathTest` pass (`logs/12-test-family.log`, EXIT=0).
- **No collateral damage:** no project, save-file, control-command, undo or limit code is touched.
  The only state that changes is `AudioInputPath::live()` after a JACK shutdown, which is the bug.
  A working JACK session follows exactly the same publishes as before. Gates `RESULT: PASS`
  (`logs/09-gates.log`, EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The verdict is FIXED.
