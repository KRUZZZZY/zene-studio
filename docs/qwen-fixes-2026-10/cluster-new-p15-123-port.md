FIXED

Cluster new-p15-123-port: OSS shutdown against a potentially blocked reader.

## Decision and evidence

The target branch already carries the new-p9-279 design in `include/MidiOss.h`
and `src/core/midi/MidiOss.cpp`: `stopWorker()`, `openWakePipe()`,
`wakeWorker()` and `m_wakePipe`, with `run()` breaking on the wake descriptor
and `~MidiOss()` joining the reader instead of terminating it
(`src/core/midi/MidiOss.cpp:151-165`, `:404-469`). What was still missing on
this target was the blocked-read delta:

- `src/core/midi/MidiOss.cpp:184` and `:187`: the shared device descriptor was
  opened with `O_RDWR` / `O_RDONLY` (blocking). A reader that entered `::read()`
  after `poll()` reported `POLLIN` (spurious readiness, or a byte consumed
  between poll and read) could not be reached by the quit flag or the wake pipe,
  so `~MidiOss()` waited forever in `stopWorker()`. Both opens now add
  `O_NONBLOCK`.
- `src/core/midi/MidiOss.cpp:472`: the reader treats `EAGAIN` (and
  `EWOULDBLOCK`) as "no data yet" and returns to the loop, which re-checks
  `m_quit`.
- `src/core/midi/MidiOss.cpp:376-386`: because the writer shares that
  descriptor, `runWriter()` now retries a device write refused with
  `EAGAIN`/`EWOULDBLOCK` after a 1 ms pause instead of dropping the remaining
  batch. A device that never drains leaves the writer in the retry; teardown
  already abandons a stalled writer after `writerTeardownGrace`.
- The target's wake-aware `run()` exit is untouched and there is no
  `drainWakePipe()` on this branch, so the previous round's wake-drain/fcntl
  case does not apply here (no wake-pipe read exists in the reader).

## Regression tests

Added to the target harness `tests/src/core/MidiOssTest.cpp`:

- `shutdownJoinsAReaderInTheDeviceReadPath` (`:487`): the poll seam reports
  `POLLIN` on an empty FIFO every round, so the reader reaches the real
  `::read()`. Two seam entries prove a completed read round before deletion;
  the destructor (own thread) must finish. On a blocking descriptor the reader
  parks in `::read()` and this fails.
- `deviceWriteRetriesAfterEagain` (`:455`): the write seam refuses three writes
  with `EAGAIN`; the byte must still be delivered exactly once (three refusals
  plus one accepting write).

Existing target tests are preserved unchanged: `MidiOssTest`'s 13 prior cases
(including the output queue/descriptor ownership cases from new-p23-161 and
new-p16-131/132) and `MidiWorkerShutdownTest`'s new-p9-279 OSS wake/join case.

Test matrix: normal path (queued/ordered writes, existing cases), failure paths
(permanent poll/read errors, failed device writes, vanished device), exhaustion
(full output pipe counted, dropped-byte accounting), reconfiguration/teardown
(stalled writer keeps descriptor, reader in poll and in read joined),
audio-thread constraint (no new work on `sendByte()`; reader-only EAGAIN and
writer-thread retry sleep stay off the caller/audio thread), and platform build
(features remain inside `LMMS_HAVE_OSS`; no new dependencies).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-123-port.r3/logs`

- `git diff -- src/core/midi/MidiOss.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` — EXIT=0 (`APPLY_REV_EXIT=0`)
- RED build: `cmake --build build --target zene MidiOssTest -j4 > .../logs/build-red-2.log 2>&1` — EXIT=0
- RED test: `cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^MidiOssTest$' --output-on-failure > .../logs/test-red-1.log 2>&1` — EXIT=8
  - `deviceWriteRetriesAfterEagain` FAILED (`delivered` FALSE, line 474)
  - `shutdownJoinsAReaderInTheDeviceReadPath` FAILED (`enteredTwice` FALSE, line 509)
  - Totals: 15 passed, 2 failed, 0 skipped.
- GREEN apply: `git apply .../logs/fix.patch` — EXIT=0 (`APPLY_EXIT=0`)
- GREEN build: `cmake --build build --target zene MidiOssTest -j4 > .../logs/build-green-1.log 2>&1` — EXIT=0
- Family build: `cmake --build build --target MidiWorkerShutdownTest -j4 > .../logs/build-green-2.log 2>&1` — EXIT=0
- GREEN family test: `cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^(MidiOssTest|MidiWorkerShutdownTest)$' --output-on-failure > .../logs/test-green-1.log 2>&1` — EXIT=0
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` — EXIT=0; RESULT: PASS (8/8).

## Self-check

- Decision cites current code lines above.
- Regression fails without the product diff (`test-red-1.log` EXIT=8) and passes
  with it (`test-green-1.log` EXIT=0); 4b reverse/reapply commands both EXIT=0.
- Tests are deterministic: seams are the weak `zeneOssDevicePoll` forced-POLLIN
  mode, the `zeneOssDeviceWrite` EAGAIN counter, a FIFO, and semaphore
  synchronisation; no sleeps or clock assertions in the tests (the 1 ms retry
  pause is product code in the writer thread). Bounded `tryAcquire(..., 5000)`
  waits are failure-only.
- Siblings: `run()`'s read treats both `EAGAIN` and `EWOULDBLOCK`; the writer
  retry preserves output delivery; `MidiSndio`/`MidiJack` are untouched.
- No audio-thread change; no command surface or saved-data change.
- Registration updated: `tests/upstream-modifications.txt` records the
  `src/core/midi/MidiOss.cpp` change; `tests/src/core/MidiOssTest.cpp` is
  already a fork source.

## Other findings

- TSan is unavailable on this box; the non-blocking descriptor plus joined
  wake design was reasoned about rather than race-checked under TSan.
- None observed beyond the previous round's note that `MidiJack` uses a
  different stop-event design and is out of scope here.
