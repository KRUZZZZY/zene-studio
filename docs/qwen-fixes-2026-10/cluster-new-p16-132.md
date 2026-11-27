FIXED

# new-p16-132: OSS input can spin continuously after a read error

## Verdict: REAL (narrower than reported), FIXED

The literal report (a failed read re-enters the loop) is already handled: `MidiOss::run()` breaks on a
read error other than EINTR/EAGAIN and on EOF (`src/core/midi/MidiOss.cpp:~310-322`, `n < 0` / `n == 0`
branches). But the same symptom (a CPU core burned until shutdown, `isOpen()`-style state unchanged)
was reachable one step earlier: when the device vanishes, `poll()` returns at once with
POLLHUP / POLLERR / POLLNVAL and **without** POLLIN. The old code did
`if( !( pfd.revents & POLLIN ) ) { continue; }`, so it polled again immediately, forever. That is the
tight loop.

## Fix
- `src/core/midi/MidiOss.cpp:262` `reportDeviceFailure(short revents)`: true (and one `qWarning`, which
  surfaces the device error) when revents has POLLERR|POLLHUP|POLLNVAL.
- `src/core/midi/MidiOss.cpp:300` the `!POLLIN` branch of `MidiOss::run()` now breaks when that is true.
  POLLHUP together with POLLIN still reads the pending bytes first (read then returns 0 and breaks).
- QA follow-up: a permanent read error also emits a warning before the existing exit; the
  `readerReportsPermanentReadError` test exercises that path.
- Seam (separate commit 3de4cfd392): the reader's `poll()` goes through the weak
  `extern "C" zeneOssDevicePoll` (same pattern as `zeneOssDeviceWrite`/`zeneOssDeviceClose`).
- Reader thread only; nothing on the audio thread changed. No control commands added.
- `tests/upstream-modifications.txt` has the registration line for MidiOss.cpp.

## Regression test
`tests/src/core/MidiOssTest.cpp:203-225` `readerStopsWhenPollReportsAVanishedDevice` (rows POLLHUP,
POLLERR, POLLNVAL). The poll hook reports the error revents on every call; a safety limit of 100
calls ends a spinning reader with a poll error, so the failure is a count, not a hang. The test
waits on `QThread::wait` (a bound, not a timing assertion) and asserts exactly one poll call.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-132.r1/logs)
- RED (seam in, no fix): `cmake --build build --target MidiOssTest -j4 > build-red.log` EXIT=0;
  `cd build/tests && ctest -R MidiOss --output-on-failure > test-red.log` EXIT=8 - 7 passed, 3 failed:
  `readerStopsWhenPollReportsAVanishedDevice(POLLHUP|POLLERR|POLLNVAL)`: Actual 100, Expected 1.
- GREEN: build-green.log EXIT=0; `ctest -R MidiOss` -> test-green.log EXIT=0 (1/1 passed).
- 4b: `git diff -- src/core/midi/MidiOss.cpp > fix.patch && git apply -R fix.patch` EXIT=0; rebuild
  (build-revert.log) EXIT=0; ctest test-revert.log EXIT=8 (same 3 failures, Actual 100);
  `git apply fix.patch` EXIT=0; rebuild (build-reapply.log) EXIT=0; ctest test-reapply.log EXIT=0.
- The sibling test `stalledWriteTeardownKeepsTheDescriptorUntilTheWriterFinishes` and the other
  MidiOssTest cases still pass (same ctest run).

## Gates
`python3 .../feature_check.py <worktree>` -> gates-1.log EXIT=1: NOT RUN. The script's own
`git -C .../gate-baselines/tree checkout -q --detach <sha>` is refused by the bunny-guard
(AGENTS.md rules 1, 2, 11, 12), so no table exists. I did not work around it. Unverified: complexity /
file-length gates. By hand: the new function has CCN 2, `run()` gains one branch, MidiOss.cpp is ~330 lines.

## Delegation
Haiku ran the RED build/test, then the green / revert / reapply cycle (one first attempt stopped on my
own mistake: the loop edit had not applied because of an indentation mismatch, which I fixed). I checked
the logs and fix.patch myself.

## Other findings
- docs/MIDI-INPUT-SUPPORT.md cites `MidiOss.cpp:293` for the parseData call; it is stale (not edited here).
- `src/core/midi/MidiSndio.cpp:216` has the same shape: `!( mio_revents(...) & POLLIN )` -> `continue`;
  sndio's mio_revents() reports POLLHUP after EOF/error, so it can spin the same way. Not fixed here
  (different backend, not buildable/testable on this machine). `MidiAlsaRaw.cpp:440` already breaks on
  POLLERR/POLLHUP.

## Self-check
- Test fails with the product change reverted and passes with it: revert run `ctest -R MidiOss` EXIT=8
  (3 rows, Actual 100 / Expected 1, test-revert.log); re-applied run EXIT=0 (test-reapply.log); the
  original green run EXIT=0 (test-green.log).
- Deterministic: no sleeps or timing. The seam is the weak `zeneOssDevicePoll` hook, which the test
  overrides to report a fixed revents; a 100-call safety limit ends a spinning reader with a poll error
  (not EINTR), so a regression is a wrong count, not a hang. `QThread::wait(5000)` is only a failure
  bound for a reader that has already ended.
- Fix at the cause and complete: the only poll loop of this reader is `MidiOss::run()`; the read-error
  and EOF branches already broke out; the writer (`runWriter`) is a separate thread and not part of this
  bug. Siblings checked: MidiAlsaRaw already handles it (:440); MidiSndio has the same defect and is
  listed under Other findings.
- No collateral damage: no saved data or project format is touched. Poll error flags without POLLIN now
  stop the reader, and permanent read errors now produce a warning. POLLHUP with POLLIN
  still reads pending bytes. Normal poll()/read() are unchanged (the hook forwards to ::poll). No limit
  is added.
- Audio thread: not touched; `run()` is the input reader. The `qWarning` is on that thread, once.
- Gates: feature_check.py could not run (the guard refused its internal git checkout, see above), so
  submit_check's gates line is FAIL for that reason, not for a gate finding.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.

## Round 2: surfacing the device error (sent back: "permanent read errors stopped the reader silently")
- src/core/midi/MidiOss.cpp:314 - a permanent read failure (not EINTR/EAGAIN) now logs
  `qWarning("MidiOss: MIDI input read failed (errno %d); input is stopped")` before it stops the reader
  (added by the QA commit a73cd18748).
- src/core/midi/MidiOss.cpp:289 - the sibling exit, a permanent poll() failure (not EINTR), was silent
  too; it now logs `MidiOss: polling the MIDI input device failed (errno %d); input is stopped`
  (commit d009c25be5). The POLLHUP/POLLERR/POLLNVAL exit already warned (:268). EOF (`n == 0`) is an
  orderly end of the stream and stays quiet.
- Tests (tests/src/core/MidiOssTest.cpp): `readerReportsPermanentReadError` (read of a directory ->
  EISDIR) and `readerReportsPermanentPollError` (poll hook fails with EIO); each uses
  `QTest::ignoreMessage`, so a missing warning fails the test, and asserts the reader stopped after
  exactly one poll call. Both are deterministic: the poll hook and the device file are the injected inputs.
- Proof (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-132.r2/logs):
  `git diff 9f8c1400de HEAD -- src/core/midi/MidiOss.cpp > fix.patch` (the two warning lines) EXIT=0.
  Green: build-green.log EXIT=0, `ctest -R MidiOss` test-green.log EXIT=0.
  Reverted (`git apply -R fix.patch` EXIT=0): build-revert.log EXIT=0, test-revert.log EXIT=8 -
  `readerReportsPermanentPollError` and `readerReportsPermanentReadError` FAIL ("Did not receive
  message ... Not all expected messages were received"); Totals 10 passed, 2 failed.
  Re-applied (`git apply fix.patch` EXIT=0): build-reapply.log EXIT=0, test-reapply.log EXIT=0.
- Gates: `feature_check.py` again exit 1 (gates-1.log): the guard refuses its internal
  `git -C .../gate-baselines/tree checkout --detach 23cd3568d9` (exit 97). Environment block, not a
  gate finding; no table exists, complexity gates are unverified. `run()` was already over CCN 10
  before this work; this round adds one `qWarning` statement and no branch.
- git status was clean after the runs (no `Testing/` directory present in this worktree).
- Delegation: Haiku ran the green / revert / reapply build-and-test cycle; I read fix.patch and the logs.

## Self-check (round 2, additions)
- Test fails with the product change reverted and passes with it: test-revert.log EXIT=8 vs
  test-green.log / test-reapply.log EXIT=0 (above).
- Deterministic: poll hook (`zeneOssDevicePoll`) and a directory/regular-file device are the seams; no
  sleeps or timing; `QThread::wait(5000)` is only a failure bound.
- Complete: every exit of `MidiOss::run()` other than orderly EOF and shutdown now surfaces an error
  (poll failure :289, device-failed revents :268, read failure :314).
- No collateral damage: log lines only, on the input reader thread, once per stop; no change in what
  stops the reader or in saved data. Audio thread untouched.
