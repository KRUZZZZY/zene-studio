FIXED

Cluster new-p23-161: MidiOss sendByte silently loses bytes when the output pipe is full.

## Verdict evidence

REAL on this branch. Before the fix, `MidiOss::sendByte` (`src/core/midi/MidiOss.cpp`, old lines 194-202) did
`[[maybe_unused]] const ssize_t queued = ::write( m_outPipe[1], &c, 1 );` and discarded the result.
`openOutputPipe` (same file) sets `O_NONBLOCK` on the pipe's write end, so a write to a full pipe
returns -1/EAGAIN, and a write interrupted by a signal returns -1/EINTR having written nothing.
Either way the byte vanished with no count, no retry and no report.

## Fix

- `src/core/midi/MidiOss.cpp:204-234` (`sendByte`): loop on EINTR (a signal-interrupted write wrote
  nothing, so the same byte is retried at once). Any other failed or short write - EAGAIN on a full
  pipe, or a dead pipe - refuses the byte and increments the refused-byte counter. Deliberately no
  loop on EAGAIN and no blocking for space: `sendByte` is reached from `MidiClientRaw::processOutEvent`
  on the audio thread, so waiting for pipe space would stall a render period. This is the same policy
  as the sibling backends that already count refusals: `MidiAlsaRaw::processOutEvent`
  (`src/core/midi/MidiAlsaRaw.cpp:272-277`, "Full: refuse and count") and `MidiSndio`'s
  `OutputWriter::submit` (`src/core/midi/MidiSndio.cpp:108-123`).
- `src/core/midi/MidiOss.cpp:266-304` (`runWriter`, lines 289-293): sibling path checked - bytes the
  writer had already read from the pipe but the device never took (a device write failing for good)
  were discarded by the same silent `break`. The remainder of that batch is now counted in the same
  counter, as MidiAlsaRaw/MidiSndio count undelivered output.
- The counter lives in `MidiOss::OutputWriter` (`src/core/midi/MidiOss.cpp:60-76`, `dropped`), the
  shared state that already outlives `MidiOss` during an abandoned teardown, so the writer needs no
  pointer back to the client. It is `std::atomic<std::uint64_t>` with a compile-time lock-free
  static_assert: on the refusal path `sendByte` does one relaxed fetch_add - no allocation, no lock,
  no wait, no log. The success path is unchanged apart from checking the return it already made.
- `include/MidiOss.h:55-59` and `src/core/midi/MidiOss.cpp:237-240`: `MidiOss` now overrides
  `MidiClient::outputQueueOverflowCount()` (base declaration `include/MidiClient.h:160-164`), so the
  existing consumer - the `out_queue_overflows` field in `src/core/ControlCommandsMidi.cpp:275-276` -
  reports these losses instead of the base class's constant 0. No new control command was added.
- `src/core/midi/MidiOss.cpp:47,260-263`: the pipe write goes through a new weak
  `zeneOssPipeWrite` seam whose default body is `::write`, exactly like the existing weak
  `zeneOssDeviceWrite`/`zeneOssDevicePoll`/`zeneOssDeviceClose` seams in the same file. A
  non-blocking write cannot be interrupted deterministically from outside, so EINTR can only be
  regression-tested through such a seam (no sleeps or races).
- Registration: `include/MidiOss.h` and `src/core/midi/MidiOss.cpp` appended to
  `tests/upstream-modifications.txt` for cluster new-p23-161; this report appended to
  `tests/fork-sources.txt`.

Behaviour outside the bug is unchanged: a byte that queues is delivered in the same order as before
(held by the pre-existing `queuedBytesReachTheDeviceInSendOrder`), an unopened device still writes
nothing (`failedOpenDoesNotWrite`), and no project/save format is touched.

## Regression tests (tests/src/core/MidiOssTest.cpp)

Test matrix: normal path (pre-existing tests, unchanged), pipe-full refusal (EAGAIN), device-failure
undelivered bytes, EINTR retry, audio-thread constraint (counter is lock-free; EAGAIN refuses instead
of waiting), platform (test registered only under `LMMS_HAVE_OSS`, `tests/CMakeLists.txt:2145-2147`;
this build has it, `build/lmmsconfig.h:29`).

- `fullOutputPipeCountsDroppedBytes` (line 261): the writer is held inside its first device write
  (the existing `stallWrites`/`writeGate` seam), the pipe is shrunk with `F_SETPIPE_SZ`, then
  `pipeCapacity + 2048` bytes are sent. The queued count is read back with `FIONREAD`, so the
  expected drop count needs no assumption about the kernel's pipe capacity. Asserts the dropped
  count, that `sendByte` returned instead of blocking, and that the queued bytes are then delivered
  in order with the count unchanged.
- `deviceWriteFailureCountsUndeliveredBytes` (line 300): the device-write stub fails with EIO;
  the three sent bytes are counted as undelivered (bounded spin on the counter, 5 s safety bound,
  no sleep-based assertion).
- `interruptedPipeWriteIsRetried` (line 234): the pipe-write seam returns -1/EINTR twice without
  writing, then delegates to `::write`; the byte reaches the device and the counter stays 0.

RED (tests first, no product change): build EXIT=0, `ctest -R '^MidiOssTest$'` EXIT=8 with exactly
the two counting tests failing (`Totals: 13 passed, 2 failed`): `fullOutputPipeCountsDroppedBytes`
compared-values mismatch (counter always the base-class 0) and
`deviceWriteFailureCountsUndeliveredBytes` (`overflowReaches` returned FALSE). The EINTR test passed
in RED only because the pre-fix code does not call the seam at all; the suite as a whole was RED.
Logs: `build-1.log`, `build-2.log`, `test-red-1.log`, `test-red-2.log` in the run log folder.

GREEN: `cmake --build build --target zene MidiOssTest -j4` EXIT=0 (build-green-1.log);
`ctest -R '^MidiOssTest$' --output-on-failure` EXIT=0 (`MidiOssTest .... Passed 1.35 sec`,
test-green-1.log). Sibling family built and run: `MidiSndioTest MidiOutQueueTest` build EXIT=0
(build-midi-siblings-1.log), `ctest -R '^(MidiSndioTest|MidiOutQueueTest|MidiOssTest)$'` EXIT=0
(test-midi-siblings-1.log). A first `ctest -R Midi` run EXIT=8 only because 47 of the 54 matching
test binaries were never built on this box ("Not Run", test-midi-family-1.log); the built siblings
above pass.

## Negative control (procedure 4b)

- `git diff -- include/MidiOss.h src/core/midi/MidiOss.cpp > .../logs/fix.patch` EXIT=0
- `git apply -R .../logs/fix.patch` EXIT=0
- `cmake --build build --target MidiOssTest -j4` EXIT=0 (build-rev-1.log)
- `ctest -R '^MidiOssTest$' --output-on-failure` EXIT=8 (test-rev-1.log):
  `FAIL! fullOutputPipeCountsDroppedBytes`, `FAIL! deviceWriteFailureCountsUndeliveredBytes`,
  `Totals: 13 passed, 2 failed`
- `git apply .../logs/fix.patch` EXIT=0
- `cmake --build build --target zene MidiOssTest -j4` EXIT=0 (build-reapply-1.log)
- `ctest -R '^MidiOssTest$' --output-on-failure` EXIT=0 (test-reapply-1.log): `100% tests passed`

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0
(feature-check-1.log with 4 changed files; re-run as feature-check-2.log with 6 changed files after
this report and its fork-sources entry were added, same table): PASS fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item);
`RESULT: PASS`.

## Self-check

- Regression test FAILS reverted / PASSES with the fix (exit codes): YES. Negative control above -
  `git apply -R fix.patch`, rebuild EXIT=0, `ctest -R '^MidiOssTest$'` EXIT=8 (test-rev-1.log:
  `fullOutputPipeCountsDroppedBytes` and `deviceWriteFailureCountsUndeliveredBytes` FAIL, 13 passed /
  2 failed); `git apply fix.patch`, rebuild EXIT=0, same ctest EXIT=0 (test-reapply-1.log,
  `100% tests passed`). The original RED run before any product change was likewise EXIT=8
  (test-red-2.log, same two failures).
- Deterministic, no wall-clock timing/sleeps/races: YES. `fullOutputPipeCountsDroppedBytes` holds
  the writer in its first device write via the existing `stallWrites`/`writeGate` synchronisation
  seam, shrinks the real pipe with `F_SETPIPE_SZ`, sends a fixed `capacity + 2048` bytes and reads
  the queued count back with `FIONREAD` - no sleeps, no timing assumption (the 5000 ms semaphore
  timeouts are deadlock safety bounds only, as in the pre-existing tests in this file).
  `deviceWriteFailureCountsUndeliveredBytes` uses the scripted EIO device-write seam and a bounded
  spin on the atomic counter (`overflowReaches`, 5 s safety bound). `interruptedPipeWriteIsRetried`
  injects EINTR through the new weak `zeneOssPipeWrite` seam (returns -1/EINTR without writing,
  twice), which is the only deterministic way to interrupt a non-blocking write.
- Fix at the cause, complete, callers/siblings consistent: YES. Cause was the discarded `::write`
  result in `sendByte` (`src/core/midi/MidiOss.cpp:204-234` now). All `sendByte` callers reach it
  through `MidiClientRaw`'s encoder (`src/core/midi/MidiClient.cpp` `processOutEvent` /
  `processNonAudioOutEvent`, one-byte clock pulses included) and get the same retry/refuse-count
  behaviour. Sibling drop paths were checked: the writer discarding the remainder of a batch the
  device failed to take (`runWriter`, lines 289-293) is now counted in the same counter, matching
  `MidiAlsaRaw` (`m_outUndelivered`) and `MidiSndio` (`undelivered`). The count is published through
  the pre-existing `outputQueueOverflowCount()` virtual and its existing `out_queue_overflows`
  consumer (`src/core/ControlCommandsMidi.cpp:275-276`); no new control command was added. The
  known remainder outside this scope (bytes unread in the pipe when the writer's `::read` itself
  fails) is listed under Other findings.
- No collateral damage: YES. No saved/project format is touched (no Song/Record/Undo/Transport file
  changed; `git status` shows only `include/MidiOss.h`, `src/core/midi/MidiOss.cpp`, the test, the
  two registration lists and this report). No new limit rejects any caller: a full pipe refuses and
  counts exactly as the byte was refused (lost) before - the only change is that the loss is now
  retried on EINTR or counted. Success-path behaviour is byte-identical: `queuedBytesReachTheDeviceInSendOrder`,
  `failedOpenDoesNotWrite`, `deviceWriteRunsOffTheCallerThread` and the stalled-teardown/reader
  tests all pass unchanged (13 pre-existing tests green in test-green-1.log and test-reapply-1.log;
  sibling backends `MidiSndioTest`/`MidiOutQueueTest` green in test-midi-siblings-1.log), and the
  full `zene` binary rebuilds EXIT=0 (build-green-1.log, build-reapply-1.log). Realtime: the added
  counter is a lock-free atomic (static_asserted) touched only on the refusal path; nothing allocs,
  locks, waits or logs on the audio path.
- ALREADY-FIXED / FALSE-POSITIVE evidence: NOT APPLICABLE - verdict is FIXED (REAL bug, see the
  evidence at the top: the discarded `::write` result in the pre-fix `sendByte`).

## Other findings

- `MidiOss::runWriter` still exits without counting bytes left unread in the pipe if its `::read`
  fails for a non-EINTR reason (the pipe contents are discarded when the read end closes). The
  queued byte count is not knowable at that point without an ioctl, and that path needs a broken
  read descriptor; left alone here as outside this finding's pipe-full/write-failure scope.
- `sendByte` on a never-opened device (`m_fd < 0`) still returns silently, as before; not counted,
  matching the siblings' treatment of a client that was never opened.
