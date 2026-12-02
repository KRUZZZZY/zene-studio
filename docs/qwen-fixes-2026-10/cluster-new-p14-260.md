FIXED

# cluster new-p14-260 — a client that died between periods stayed reported as not failed

Verdict: **REAL, FIXED**. `RemotePlugin::processFinished()` recorded the client's exit (log line,
`oop::HostTracker`, connection invalidation) but never recorded the instance's own failure, and
`process()` returns from its "failed or not running" check before it records anything. A client
that died between periods therefore left `failed()` false for good; the exit is now the failure,
unless this host asked for it.

## The defect (REAL — evidence in the code on this branch)

| Fact | Code |
|---|---|
| `process()` returns on `m_failed \|\| !isRunning()` and only zero-fills; it records `m_connectionLost`/`m_deferredWork` on the *period* path only | `src/core/RemotePlugin.cpp:513-517` and `:532-537` |
| `processFinished()` cleared the cached running state, logged the crash/exit, wrote the tracker record and invalidated — no failure | `src/core/RemotePlugin.cpp:1012-1066` |
| the only other writer of `m_failed` from deferred work needs `m_deferredWork`, which nothing sets on an exit (only the period lost path `:536` and a full MIDI queue `:789`) | `src/core/RemotePlugin.cpp:697-701` |
| `failed()` is the health half of the instrument's own hosting state: `isRunning() && !failed()` means "separate-process", anything else means "separate-process-exited" | `plugins/ZynAddSubFx/ZynAddSubFx.cpp:498-500` |
| `init()`'s reset of a dead connection's state (abandoned queries, owed replies, cached visibility, queued MIDI) is keyed on `m_failed` | `src/core/RemotePlugin.cpp:260-276` |
| the documented crash-isolation contract calls the audio-thread behaviour on a dead client "the pre-existing `failed()` zero-fill" | `include/OutOfProcessHosting.h:54-56` |

So after a crash between periods: audio goes silent (the `!isRunning()` half), the tracker records
the exit, and the instance itself still answers `failed() == false` — indefinitely. `init()` on the
same, reused object then skips its reset block, because that block is guarded by `m_failed` and the
object was never failed. The client's own exit is only ever a `QProcess` signal; no other code path
turns it into the instance's failure.

## The fix (at the cause)

`src/core/RemotePlugin.cpp:1049-1061` — `processFinished()` now records the exit as this instance's
failure:

```cpp
if (!m_hostShutdownRequested)
{
    m_failed = true;
    qCritical() << "RemotePlugin: the connection to the remote plugin client was lost; the plugin is silenced";
}
```

- The exit is the fact that makes the instance unusable, so it is recorded where the exit is known,
  not inferred later from `isRunning()` on the audio thread. `failed()` is true from the moment the
  client's `finished()` has been handled, whether or not any audio period runs afterwards.
- The warning reuses the wording of the audio-thread lost-connection report
  (`src/core/RemotePlugin.cpp:709-714`): one event, one way to say it. No duplicate line is produced
  for the usual order — once `m_failed` is set, `process()` returns at its `m_failed` test and never
  sets `m_connectionLost`.
- `!m_hostShutdownRequested` keeps a deliberate shutdown out of the failure state:
  `m_hostShutdownRequested` is set by the destructor before its `IdQuit`/`terminate`/`kill` path
  (`src/core/RemotePlugin.cpp:223-225`) and is the same distinction `oop::HostTracker` draws for its
  crash accounting (`:1030-1046`, `include/OutOfProcessHosting.h:183`).
- `include/RemotePlugin.h:315-316` — the `m_failed` contract comment names the new writer. It
  matters: `processFinished()` is connected to `QProcess::finished` with `Qt::DirectConnection`
  (`src/core/RemotePlugin.cpp:191-193`), and for the client's whole life the `QProcess` lives in the
  watcher thread (`init()`: `:328-330` `moveToThread(&m_watcher)`, `ProcessWatcher::run()`:
  `:96-138`), so the store runs on the thread that owns the `QProcess` — never on the audio thread.
  `m_failed` is already `std::atomic<bool>` (`include/RemotePlugin.h:317`) because `process()` reads
  it on the audio thread, and the `qCritical` in `processFinished()` is pre-existing (`:1021`).

Realtime: `process()` and `processPeriod()` are unchanged — no new store, no lock, no allocation, no
log on the audio path. The new work is in a main/process-thread slot that already logs.

Callers and siblings checked:

- **The deliberate-shutdown path** (`~RemotePlugin`, `:223-225`) is excluded, as above; the exit it
  causes is still reported as a shutdown in the tracker, and the destructor's own decision to ask
  the client to quit (`if (m_failed == false)`, `:227-229`) is taken *before* any exit arrives.
- **`processErrored()`** (`:1068-1074`) records no failure for `QProcess::FailedToStart`. That is
  not a second instance of this bug: both product callers follow `init(..., false, ...)` with a
  bounded handshake wait that fails the instance when the client never answers
  (`plugins/VstBase/VstPlugin.cpp:193-199` → `waitForHostInfoGotten()`,
  `plugins/ZynAddSubFx/ZynAddSubFx.cpp:626` → `waitForInitDone(false)`), and no `finished()` follows
  a failure to start, so there is no exit to record. Left unchanged on purpose.
- **`init()`** (`:260-276`) now sees `m_failed == true` for a crashed client and clears the dead
  connection's state, which is the contract its own comment states.
- **The audio-thread lost-connection path** (`:532-537` → `applyDeferredClientRequests()`
  `:697-724`) is unchanged; an exit handled by `processFinished()` is no longer also discovered
  there.

## Regression test

`tests/src/core/RemotePluginAudioPortsTest.cpp` (the existing test binary for the area):

- `clientThatGoesAwayBetweenPeriodsIsReportedFailed()` (`:486-540`) — puts the host in the state a
  completed handshake leaves (`CachedRunningState<RemotePlugin>::steer(plugin, true)`,
  `plugin.m_failed = false`, ports for 2 in / 2 out), writes a marker into the output plane, then
  delivers the client's exit through the seam that emits the `QProcess` `finished()` signal
  (`CachedRunningState<RemotePlugin>::finishProcess(plugin)`, connected directly to
  `processFinished()`). It requires: `!isRunning()`; **`plugin.failed()`** (the regression);
  `process()` false; and the output planes silent, not the last period's samples.
- `deliberateShutdownIsNotReportedFailed()` (`:542-565`) — the same exit with
  `plugin.m_hostShutdownRequested = true` (the flag the destructor sets): `!isRunning()` and
  **`!failed()`**. This pins that the fix does not turn a normal end of use into a failure.

Nothing is timed, slept on or raced: no client process is started, the exit is a signal emitted
synchronously on the test thread, and the running state is steered through the existing
`LMMS_TESTING` friend seam (`include/RemotePlugin.h:494-499`).

## Commands (exact, with exit codes)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-260.r1/logs`.

| Step | Command | Exit | Log |
|---|---|---|---|
| baseline build | `cmake --build build --target RemotePluginAudioPortsTest -j4` | 0 | `build-1.log` |
| baseline run | `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` | 0 (1/1) | `test-1-baseline.log` |
| RED build (test added, no fix) | `cmake --build build --target RemotePluginAudioPortsTest -j4` | 0 | `build-2-red.log` |
| RED run | `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` | **8** — `FAIL! ... 'plugin.failed()' returned FALSE`, `Loc: [../../tests/src/core/RemotePluginAudioPortsTest.cpp(527)]` | `test-2-red.log` |
| GREEN build (header also changed: zene, lmmsobjs, the three RemotePlugin tests, vstbase, zynaddsubfx) | `cmake --build build -j4 --target zene lmmsobjs RemotePluginAudioPortsTest RemotePluginClientE2ETest ZynSeparateProcessTest vstbase zynaddsubfx` | 0 | `build-3-green.log` |
| GREEN run | `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` | 0 (1/1) | `test-3-green.log` |
| the two new tests alone | `cd build/tests && ./RemotePluginAudioPortsTest clientThatGoesAwayBetweenPeriodsIsReportedFailed deliberateShutdownIsNotReportedFailed` | 0 — `Totals: 4 passed, 0 failed` | `test-3b-green-new-tests.log` |
| family, first run | `cd build/tests && ctest -R 'RemotePlugin\|ZynSeparateProcess' --output-on-failure` | 8 — `RemotePluginShmFifoTest ... Not Run` (its binary had never been built in this tree) | `test-4-family.log` |
| build that test | `cmake --build build -j4 --target RemotePluginShmFifoTest` | 0 | `build-4-shmfifo.log` |
| family rerun | `cd build/tests && ctest -R 'RemotePlugin\|ZynSeparateProcess' --output-on-failure` | 0 — 7/7 passed | `test-5-family-rerun.log` |
| 4b: patch of the product files | `git diff -- src/core/RemotePlugin.cpp include/RemotePlugin.h > .../logs/fix.patch` | 0 | `proof-1-reverse.log` |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | 0 | `proof-1-reverse.log` |
| 4b: rebuild | `cmake --build build -j4 --target RemotePluginAudioPortsTest` | 0 | `build-5-reversed.log` |
| 4b: run without the fix | `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` | **8** — same assertion at `RemotePluginAudioPortsTest.cpp(527)` | `test-6-reversed-red.log` |
| 4b: restore | `git apply .../logs/fix.patch` | 0 | `proof-2-restore.log` |
| 4b: rebuild | `cmake --build build -j4 --target RemotePluginAudioPortsTest` | 0 | `build-6-restored.log` |
| 4b: run with the fix | `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` | 0 (1/1) | `test-7-restored-green.log` |
| commit | `git commit -F .../logs/commit-msg-1.txt` | 0 — `b68322a9e`, 4 files changed | `commit-1.log` |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-260`
— the unpiped exit code is echoed by the subshell, not by a pipe.

| Run | Log | Result |
|---|---|---|
| before the commit | `gate-1.log` | EXIT=0 — all 8 rows PASS |
| after the commit (`b68322a9e`), so Gate 6 reads the committed ledger | `gate-2-post-commit.log` | EXIT=0 — fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length: all PASS |

Gate 6 classified the two product files from this cluster: `build/feature-check/no-upstream-regression.log`
has `src/core/RemotePlugin.cpp  declared divergence -> cluster new-p14-260 (BUG 14): ...` and
`include/RemotePlugin.h  declared divergence -> cluster new-p14-260: ...`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R fix.patch`, EXIT 0, rebuild EXIT 0): `ctest` EXIT **8**,
  `FAIL! : RemotePluginAudioPortsTest::clientThatGoesAwayBetweenPeriodsIsReportedFailed()
  'plugin.failed()' returned FALSE` at `RemotePluginAudioPortsTest.cpp(527)` —
  `test-6-reversed-red.log`. Restored (`git apply fix.patch`, EXIT 0, rebuild EXIT 0): `ctest` EXIT
  **0** — `test-7-restored-green.log`. `fix.patch` holds exactly the two product files; the test
  and the ledger were never reverted.
- **The test is deterministic.** No wall clock, no sleeps, no threads, no client process. The
  running/not-failed precondition is injected through the `LMMS_TESTING` friend seam
  (`CachedRunningState<RemotePlugin>::steer()` and `plugin.m_failed = false`), and the client's
  exit is the `QProcess::finished` signal emitted synchronously by
  `CachedRunningState<RemotePlugin>::finishProcess()` on the test thread — the same code path a
  real exit takes, because that signal is connected to `processFinished()` with
  `Qt::DirectConnection` (`src/core/RemotePlugin.cpp:191-193`).
- **The fix is at the cause and complete.** Every way a client can go away was walked:
  a crash between periods (`finished(CrashExit)`), a plain exit (`finished(0, NormalExit)`), a
  connection lost mid-period (the audio-thread path, unchanged and already reports through
  `applyDeferredClientRequests()`), and a deliberate shutdown (excluded by
  `m_hostShutdownRequested`). `processErrored()`/`FailedToStart` is the one sibling that records no
  failure, and it is not a defect: no `finished()` follows a failure to start, and both product
  callers follow `init()` with a handshake wait that fails the instance
  (`plugins/VstBase/VstPlugin.cpp:193-199`, `plugins/ZynAddSubFx/ZynAddSubFx.cpp:626`). `init()`'s
  reconfiguration block consumes the new state correctly (`:260-276`).
- **No collateral damage.** No limit, range or check was added or changed, so no other caller can be
  rejected; the change adds a state transition, not a gate. Nothing serialises `m_failed`, so old
  projects load exactly as before — `ZynSeparateProcessTest` (save/reload of the separate-process
  choice, and `hostSurvivesAndNoticesTheClientExit()` which SIGKILLs a real client) passed in the
  family run, and so did `RemotePluginClientE2ETest` (real and fake clients, exact sample offsets).
  A crashed instance already renders silence (`!isRunning()`); it now also says so.
- **Realtime, undo and commands.** Nothing added on the audio thread: `process()`/`processPeriod()`
  are byte-identical, the new store and log are in `processFinished()` (the thread that owns the
  `QProcess`), and the allocation tests still pass (`refusedChannelCountsAllocateNothing`,
  `debugMessageDuringPeriodDoesNotAllocate`, and the E2E realtime test). No model, undo step or
  command is touched; no command was added, so `commands_snapshot.json` cannot move, and this
  diff touches no `ControlCommands*` file, so there are no sibling commands to reconcile.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.** Not applicable —
  the verdict is **REAL, FIXED**. The evidence that it is real rather than already fixed: on the
  code as committed before this change, `processFinished()` ended at `invalidate()` without
  touching `m_failed` (`src/core/RemotePlugin.cpp:1012-1047` in `b68322a9e^`), and the RED run above
  (EXIT 8, `'plugin.failed()' returned FALSE`) is that code's behaviour, executed.

## Other findings (not fixed here)

- `RemotePluginShmFifoTest` had never been built in this build tree, so the first
  `ctest -R 'RemotePlugin|ZynSeparateProcess'` run reported it `Not Run` (EXIT 8). It builds and
  passes after `cmake --build build --target RemotePluginShmFifoTest`; a tree that builds the test
  targets from scratch will not show this.
- `processErrored()` does not record a failure for `QProcess::FailedToStart`; today the failure is
  recorded by the handshake wait that every caller runs afterwards. It is a separate, latent
  inconsistency (an instance whose client never started has `failed() == false` until such a wait
  runs), not part of this finding, and it was left alone.
