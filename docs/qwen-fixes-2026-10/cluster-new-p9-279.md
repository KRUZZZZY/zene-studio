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

`tests/src/core/MidiWorkerShutdownTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`). Round 3 rewrote the cases per the
diagnostic checkpoint: each case runs the client's **real, unsubclassed worker**, holds the
worker's wait through the client's own weak seam, and asserts on what that wait was handed
and how it ended. No assertion reads a clock.

Seams (the only product change of round 3, both weak and defaulting to the old call):
- `zeneSndioPoll` - `MidiSndio.cpp:47` (declaration), `:470` (the reader's poll now goes
  through it), `:495` (weak default `::poll`). Same shape as `zeneOssDevicePoll`.
- `zeneJackStopWait` - `MidiJack.cpp:43` (declaration), `:316` (`run()` waits through it,
  handed `&m_stopEvent`), `:322` (weak default `tryAcquire`).

Cases (one per client):
- `ossShutdownWakesTheReaderOutOfItsDeviceWait` (kept; now on the shared held-poll helper).
- `sndioStopPipeEndsTheHeldPollAndTheDestructorJoins` - a plain `MidiSndio`; `mio_pollfd`
  is mocked to hand back one quiet pipe descriptor; the test's `zeneSndioPoll` holds a
  10 s `::poll` on the set it was handed.
- `jackStopPermitEndsTheHeldWaitAndTheDestructorJoins` - a plain `MidiJack` (dummy engine,
  no JACK server); the test's `zeneJackStopWait` holds `tryAcquire(1, 10 s)` on the
  semaphore it was handed.

Shared assertions (`verifyJoinedAfterStopWake`): the worker reached the held wait; the wait
returned exactly once; it ended because the LAST poll entry (the stop pipe, never the quiet
device descriptor) became readable - for JACK because the stop permit was acquired, not
because the timeout expired (`woken`); the worker's tail after the wake ran (`tailDone`);
and the thread's `finished` signal (emitted on the worker, before `wait()` can return) had
fired when the destructor returned. After a real wake the hook keeps the worker busy 2500 ms,
longer than the 2000 ms warn bound at which the old path called `terminate()`: a terminate
lands inside that tail, so `tailDone` and the return count never arrive. The 2500 ms and the
10 s hold are branch selectors against product constants, not measured.

**Mutation proof, three independent reversals per client** (`logs/mutate.py`; each was
applied to the committed product code, rebuilt, run with ctest from `build/tests`, then
restored by `git checkout`). Every one is RED (ctest EXIT 8), fails only its own client's
case (4 passed, 1 failed in every log) and for the intended reason:

| Client | Reversal | Failing assertion |
|---|---|---|
| OSS | `terminate()` restored before the final `wait()` | `returns == 1` (terminated worker never returns) |
| OSS | `wakeWorker()` removed, join kept | `woken` false: the poll timed out |
| OSS | stop entry dropped from the poll set (`count` 1) | `woken` false |
| sndio | `terminate()` restored | `returns == 1` |
| sndio | `wakeWorker()` removed | `woken` false |
| sndio | stop entry dropped (`count = deviceCount`) | `woken` false |
| JACK | `terminate()` restored | `returns == 1` |
| JACK | `m_stopEvent.release(1)` removed | `woken` false: the wait timed out |
| JACK | wait handed a different semaphore than `m_stopEvent` | `woken` false |

Logs: `mut-<name>-test.log` for `oss-terminate oss-nowake oss-nostoppipe sndio-terminate
sndio-nowake sndio-nostoppipe jack-terminate jack-norelease jack-otherwait`; the batch
summaries are `mutate-summary-a.log` (first two, then the session's 10-minute background
limit stopped the batch and left `oss-nostoppipe` applied; I restored it with
`git checkout` and reran the remaining seven in `mutate-summary-b.log`, including
`oss-nostoppipe`).

**Whole-fix reversal (procedure 4b)**: `git diff 8e48d6bd35 HEAD -- src/core/midi
include/MidiOss.h include/MidiSndio.h include/MidiJack.h > fix.patch; git apply -R` ->
build EXIT 0 -> `test-red.log` EXIT 8: OSS `Compared values are not the same`, sndio and
JACK `out.reachedWait returned FALSE`; restored with `git apply fix.patch` (APPLY=0).

**Test matrix.** Normal path: an idle worker of each client is woken by its stop and
joined. Failure path: a worker still busy after its wake is waited out, never killed (the
tail); device-failure paths are unchanged (`MidiOssTest` passes). Exhaustion: the stop
pipe write end is `O_NONBLOCK`; the 100 ms / 1000 ms timeouts are the backstop. Idempotence:
`stopWorker()` returns at once for a worker that is not running. Audio thread: nothing
changed in `sendByte()`, `processOutEvent()`, `JackMidiWrite()` or `JackMidiRead()`; the
seams sit in `run()` only. Platforms: the file is built only `UNIX AND (OSS|SNDIO|JACK)`;
the weak `extern "C"` hooks use the same GCC/Clang attribute as the existing OSS hooks.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-279.r3/logs`.

| Phase | Command | Log | EXIT |
|---|---|---|---:|
| Build with seams + new test | `cmake --build build --target MidiWorkerShutdownTest -j4` | `build-1.log` | 0 |
| GREEN | `cd build/tests && ctest -R MidiWorkerShutdown --output-on-failure` | `test-1.log` | 0 |
| 9 mutations | `python3 logs/mutate.py <name>...` (build + ctest each) | `mut-*-build.log`, `mut-*-test.log` | build 0, ctest 8 each |
| Reverse whole fix | `git apply -R logs/fix.patch` | - | 0 |
| Build reversed | `cmake --build build --target MidiWorkerShutdownTest -j4` | `build-red.log` | 0 |
| **RED** | `cd build/tests && ctest -R MidiWorkerShutdown --output-on-failure` | `test-red.log` | **8** (2 passed, 3 failed) |
| Restore | `git apply logs/fix.patch` | - | 0 |
| Build restored + family | `cmake --build build --target zene MidiWorkerShutdownTest MidiOssTest MidiSndioTest MidiJackOutScheduleTest MidiInputGateTest MidiAlsaRawShutdownTest MidiAlsaSeqShutdownTest -j4` | `build-family.log` | 0 |
| **GREEN, family** | `cd build/tests && ctest -R '^(MidiWorkerShutdownTest\|MidiOssTest\|MidiSndioTest\|MidiJackOutScheduleTest\|MidiInputGateTest\|MidiAlsaRawShutdownTest\|MidiAlsaSeqShutdownTest)$' --output-on-failure` | `test-family.log` | **0** (7/7) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature_check.log` | 0 (all 8 rows PASS) |

`test-green.log` (EXIT 8) is NOT a failure of the fix: it was a broad `ctest -R Midi` run
after building only some targets, and every failure line there is `***Not Run` for an
unbuilt, unrelated test. It is superseded by `test-family.log`, which builds and runs the
exact affected family.

## Self-check

- **Regression test fails without the fix and passes with it.** `test-red.log` EXIT=8 with
  all six product files reversed; `test-1.log` / `test-family.log` EXIT=0 with them restored.
  Plus nine independent reversals, all red (table above).
- **Deterministic: no wall-clock timing, sleeps or races.** The only sleep is the hook's
  post-wake `QThread::msleep(TailMs)`, which is simulated worker work chosen to outlast the
  product's 2000 ms warn bound; no assertion compares a time, and the outcome is selected by
  product constants. Release points are the semaphore `entered` and the product's own stop
  pipe / stop event.
- **Fix at the cause, complete.** One `stopWorker()` per client, joined, no `terminate()`
  left in the three clients. Siblings: `MidiAlsaRaw`/`MidiAlsaSeq` already join through a
  wake pipe (their shutdown tests pass in `test-family.log`); `MidiWinMM`/`MidiApple` have
  no worker thread.
- **No collateral damage.** The round-3 product change is two weak hooks that default to
  the previous calls (`::poll`, `tryAcquire`); behaviour is unchanged. No save format,
  limit, undo step or control command touched.
- **Realtime.** Nothing in the audio-path entry points changed.
- **Verdict ALREADY-FIXED/FALSE-POSITIVE?** Not applicable to the shutdown half; the
  atomic-flag half is cited above.
- **Unverified.** Local TSan does not run on this box; the absence of a race on `m_quit`
  rests on the `std::atomic<bool>` type and the join, not on a sanitizer run.

Delegation: none - Haiku and DeepSeek were both unavailable this session (account limit;
worker stalled), so the builds, tests and mutations were run directly.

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
