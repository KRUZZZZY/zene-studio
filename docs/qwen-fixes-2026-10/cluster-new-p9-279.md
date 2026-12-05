FIXED

# Cluster new-p9-279: MIDI worker shutdown — atomic flags and a join without terminate()

Verdict: **FIXED**. The finding has two halves. The stop flag itself was already atomic
on this branch (round 1 of this job, evidence retained below). The second half — "a
shutdown path that joins the worker without relying on `terminate()`" — was still open:
`~MidiOss()` and `~MidiSndio()` waited 1000 ms and then terminated the reader, and
`~MidiJack()` terminated its worker after an unconditional 1000 ms wait. All three now
stop their worker through a wake, then **join** it: no `terminate()` remains in the three
clients, and a worker that is slow to stop is waited out, never killed.

## The defect and the fix

| Client | Before | Now |
|---|---|---|
| OSS | `src/core/midi/MidiOss.cpp:128-135` `m_quit.store(true); if (!wait(1000)) { terminate(); wait(); }` | `~MidiOss()` (`MidiOss.cpp:207`) calls `stopWorker()` (`MidiOss.cpp:141`): `m_quit.store(true)`, one non-blocking byte on a new stop pipe (`wakeWorker()`, `MidiOss.cpp:131`), `wait(2000)` then `wait()` (a warning, never a kill). `run()` (`MidiOss.cpp:356-405`) polls the device **and** the stop pipe, so the stop request returns the poll at once; `IdleTimeoutMs = 100` (`MidiOss.cpp:62`) remains only as the backstop. |
| sndio | `src/core/midi/MidiSndio.cpp:237-245` the same `wait(1000)` + `terminate()` | `~MidiSndio()` (`MidiSndio.cpp:253`) calls `stopWorker()` (`MidiSndio.cpp:324-339`): store, wake byte on the new stop pipe (`openWakePipe()`, `:284`), `wait(2000)` then `wait()`. `run()` (`MidiSndio.cpp:440-486`) polls the sndio descriptor and the stop pipe; `IdleTimeoutMs = 100` (`MidiSndio.cpp:57`) is the backstop. |
| JACK | `src/core/midi/MidiJack.cpp:156-160` `m_quit.store(...); wait(1000); terminate();` — the terminate ran even when the wait succeeded | `~MidiJack()` (`MidiJack.cpp:127`) calls `stopWorker()` (`MidiJack.cpp:164-178`): store, `m_stopEvent.release(1)`, `wait(2000)` then `wait()`. `run()` (`MidiJack.cpp:304-313`) waits on that stop event in 1000 ms slices (`StopWaitSliceMs`, `MidiJack.cpp:51`) instead of sleeping a whole second between flag checks. |

Declarations changed with their definitions: `include/MidiOss.h:76-93` (stop pipe +
`stopWorker()/wakeWorker()/openWakePipe()/closeWakePipe()`), `include/MidiSndio.h:96-112`
(the same), `include/MidiJack.h:136-144` (`stopWorker()` and the `QSemaphore m_stopEvent`).

The stop pipe's write end is non-blocking (`openWakePipe()`, `MidiOss.cpp:98-115`,
`MidiSndio.cpp:284-300`), so a shutdown never waits; a full pipe already holds a wake-up.
Every wake has a bounded timeout behind it, so a lost wake byte can never hang a close,
and nothing in the three clients calls `terminate()` any more (`awk '/terminate\(\)/'` on
the three `.cpp` files prints nothing).

## Decision on the finding

- The data-race half: **already fixed on this branch** and unchanged by this commit —
  `include/MidiOss.h:89`, `include/MidiSndio.h:109`, `include/MidiJack.h:142` are
  `std::atomic<bool> m_quit`, written with `store()` and read with `load()`, fixed by
  `342df12175` (JACK), `178d2dbb4d` (sndio) and `06e8e33d9e` (OSS), all ancestors of HEAD.
  The three `quitFlagIsAtomic` cases remain in their tests.
- The shutdown half: **real and fixed here**, exactly as the reviewer reported
  (`MidiOss.cpp:129`, `MidiSndio.cpp:240`, `MidiJack.cpp:150` before this commit).

## Regression test

New file `tests/src/core/MidiWorkerShutdownTest.cpp` (registered in
`tests/CMakeLists.txt:2154-2160`, `tests/fork-sources.txt`, `tests/all-sources.txt`), with
one case per client:

- `ossShutdownWakesTheReaderOutOfItsDeviceWait` — the device is a quiet FIFO and the
  reader's poll is held far beyond every product bound (the `zeneOssDevicePoll` hook the
  client already had, `HeldWaitMs`); only the client's own stop descriptor can end it. The
  case asserts the poll returned exactly once and returned because the last (stop)
  descriptor became readable.
- `sndioShutdownJoinsASlowReaderInsteadOfTerminatingIt` — a `MidiSndio` subclass whose
  `run()` is inside a 1500 ms cancellable wait when the destructor starts; it records its
  own exit. The case asserts the exit is already visible when the destructor returns.
- `jackShutdownJoinsASlowWorkerInsteadOfTerminatingIt` — the same shape for `MidiJack`,
  with `Engine::init(true)` and the dummy device (no JACK server, as
  `MidiInputGateTest.cpp:124-126` does).

**Test matrix.** Normal path: an idle worker of each client is stopped by the wake and
joined (all three cases). Failure path: a worker that does not listen is waited out, not
killed (the two slow-worker cases); the clients' existing device-failure paths are
unchanged (`MidiOssTest::readerStopsWhenPollReportsAVanishedDevice`,
`readerReportsPermanentPollError`, `readerReportsPermanentReadError` all still pass).
Exhaustion: a full stop pipe makes the wake write short and must not block — the write end
is `O_NONBLOCK` (`openWakePipe()`), and the idle timeout is the backstop. Reconfiguration
and idempotence: `stopWorker()` returns at once when the worker is not running, so a
second stop is harmless. Audio thread: nothing was added to `sendByte()`,
`processOutEvent()`, `JackMidiWrite()` or `JackMidiRead()`; the new code runs only in the
workers and in destructors. Platforms: the cases drive POSIX pipes, so the CMake guard is
`UNIX AND (OSS|SNDIO|JACK)`; the JACK stop uses `QSemaphore` (Qt 5/6, no platform
attribute), and the only `__attribute__((weak))` hooks are the pre-existing OSS ones.

Determinism: every release point is a semaphore or a stop descriptor. The slow waits are
1500 ms — longer than the old 1000 ms grace, shorter than the fix's 2000 ms warn bound —
so the outcome is the product's branch (join versus terminate), selected by constants,
not a measurement of the machine.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-279.r2/logs`. Builds
ran from the worktree root, ctest from `build/tests`.

| Phase | Exact command | Log | EXIT |
|---|---|---|---:|
| Test compiled against the fix (first attempt: a `pollfd` typo in the test) | `cmake --build build --target zene MidiWorkerShutdownTest -j4` | `build-2.log` | 2 |
| Build with the fix | `{ cmake --build build --target zene MidiWorkerShutdownTest -j4; echo EXIT=$?; }` | `build-3.log` | 0 |
| **GREEN, fixed** | `cd build/tests && ctest -R '^MidiWorkerShutdownTest$' --output-on-failure` | `test-1.log` | **0** (5 passed, 3.78 s) |
| Save the product patch | `git diff -- include/MidiOss.h include/MidiSndio.h include/MidiJack.h src/core/midi/MidiOss.cpp src/core/midi/MidiSndio.cpp src/core/midi/MidiJack.cpp > .../logs/fix.patch` | `fix.patch` | 0 |
| Reverse the product change | `git apply -R .../logs/fix.patch` | — | 0 |
| Build with the change reversed | `{ cmake --build build --target zene MidiWorkerShutdownTest -j4; echo EXIT=$?; }` | `build-4.log` | 0 |
| **RED, product change reversed** | `cd build/tests && ctest -R '^MidiWorkerShutdownTest$' --output-on-failure` | `test-2.log` | **8** (1 passed, 3 failed) |
| Restore the product change | `git apply .../logs/fix.patch` | — | 0 |
| Build restored, plus the family | `{ cmake --build build --target zene MidiWorkerShutdownTest MidiOssTest MidiSndioTest MidiJackOutScheduleTest MidiInputGateTest MidiAlsaRawShutdownTest MidiAlsaSeqShutdownTest -j4; echo EXIT=$?; }` | `build-5.log` | 0 |
| **GREEN, restored, affected family** | `cd build/tests && ctest -R '^(MidiWorkerShutdownTest\|MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest\|MidiInputGateTest\|MidiAlsaRawShutdownTest\|MidiAlsaSeqShutdownTest)$' --output-on-failure` | `test-3.log` | **0** (7/7) |
| Gates, before the manifests were regenerated | `python3 .../feature_check.py <worktree>` | `gates-1.log` | 1 |
| Gates, after `git add tests/src/core/MidiWorkerShutdownTest.cpp` | the same command | `gates-2.log` | 0 |
| Build after the CMake guard became `UNIX AND (OSS\|SNDIO\|JACK)` | `{ cmake --build build --target zene MidiWorkerShutdownTest -j4; echo EXIT=$?; }` | `build-6.log` | 0 |
| **GREEN, final tree** | `cd build/tests && ctest -R '^(MidiWorkerShutdownTest\|MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest\|MidiInputGateTest\|MidiAlsaRawShutdownTest\|MidiAlsaSeqShutdownTest)$' --output-on-failure` | `test-4.log` | **0** (7/7) |
| Gates, final tree (13 changed files) | `python3 .../feature_check.py <worktree>` | `gates-3.log` | 0 |

The RED run, quoted from `test-2.log`:

```
FAIL!  : MidiWorkerShutdownTest::ossShutdownWakesTheReaderOutOfItsDeviceWait() Compared values are not the same
FAIL!  : MidiWorkerShutdownTest::sndioShutdownJoinsASlowReaderInsteadOfTerminatingIt() 'state.exited.load()' returned FALSE. (the reader was terminated instead of joined)
QFATAL : MidiWorkerShutdownTest::jackShutdownJoinsASlowWorkerInsteadOfTerminatingIt() QThread: Destroyed while thread '' is still running
FAIL!  : MidiWorkerShutdownTest::jackShutdownJoinsASlowWorkerInsteadOfTerminatingIt() Received a fatal error.
Totals: 1 passed, 3 failed, 0 skipped, 0 blacklisted, 3232ms
```

The OSS case reads 0 polls returned instead of 1 (the terminated reader never left
`poll()`); the sndio reader never ran its last statement; and the JACK client was
destroyed while its terminated-but-still-running worker existed — the exact hazard the
finding describes. `gates-1.log` failed `fork-sources` and `all-sources-reproduce` because
both manifests reproduce from `git ls-files` and the new test file was untracked; staging
it fixed both (`gates-2.log`, all eight rows PASS).

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  `test-2.log` EXIT=8 with the six product files reverted by `git apply -R fix.patch`
  (`build-4.log` EXIT=0); `test-1.log` EXIT=0 and `test-3.log` EXIT=0 after
  `git apply fix.patch` (`build-3.log`, `build-5.log` EXIT=0). The failing assertions are
  quoted above.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The releases are
  a QSemaphore (worker entered) and the product's own stop descriptor; the slow waits are
  1500 ms chosen between the old 1000 ms grace and the new 2000 ms bound, so the outcome is
  a branch on constants. No `QTest::qWait`, no `sleep` and no retry loop in any case.
- **"The fix is at the cause and complete: every caller and sibling checked."** The stop
  path is one `stopWorker()` per client, called by its destructor; `sendByte()` and
  `processOutEvent()` never touch it, and `MidiJack::stopInput()` is unchanged. Siblings:
  `MidiAlsaRaw` and `MidiAlsaSeq` already joined through a wake pipe and never terminated
  (`MidiAlsaRaw.cpp:160-192`, `MidiAlsaSeq.cpp:246-304`) — the shape this fix copies; their
  shutdown tests still pass (`test-3.log`). `MidiWinMM` and `MidiApple` have no worker
  thread. Every target that includes the three headers was rebuilt (`build-5.log`).
- **"No collateral damage."** No project, song or save format is touched. `MidiOssTest`,
  `MidiSndioTest`, `MidiJackOutScheduleTest` and `MidiInputGateTest` (which constructs a
  real `MidiJack`) pass unchanged. No limit or check was added, no undo step and no control
  command, so the `ControlCommandsSnapshot` canary is untouched; the gates' complexity and
  file-length rows report no new item.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE …"** Not the verdict for the
  shutdown half; the atomic-flag half is already fixed and cited above by file:line and
  commit.
- **Realtime.** The new code runs on the worker threads and in destructors only. The
  reader's poll, the semaphore wait and the stop-pipe write are all off the audio path;
  `processOutEvent()` (the audio-thread entry) is unchanged in all three clients.

## Other findings (not fixed here)

- The OSS and sndio readers still perform a blocking device read after `poll()` reports
  `POLLIN`. That is bounded by the driver's contract (data is ready), but unlike the ALSA
  raw client they are not opened non-blocking, because the OSS and sndio output writers
  share the same handle and a non-blocking handle would change their write semantics
  (`MidiSndio::OutputWriter::deliver()`, `MidiSndio.cpp:150-171`, treats `written == 0`
  with `errno != EINTR` as a dead device). Making the readers' handles non-blocking would
  need a separate output descriptor; that is a device-transport change, not this finding.
- `~MidiJack()` still closes a JACK connection before stopping the worker. With an active
  client the process callback can run during that window; the worker itself does no device
  work, so no new hazard was introduced, but the order is worth a look.
