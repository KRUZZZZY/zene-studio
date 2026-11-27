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
