FIXED

# cluster new-p21-219 - LinkAudioStream::sendFrames dropped the tail of a partially written chunk

The finding is real. At HEAD, `LinkAudioStream::sendFrames` advanced its copy position by the
chunk length `n` whatever the ring took (`src/core/LinkAudioStream.cpp:176-192` at HEAD; the two
decisive lines were `written += m_tx.write(m_txBuf.data(), n);` and `done += static_cast<f_cnt_t>(n);`).
`AudioRing::write` is documented to take "up to `frames` (all or what fits)" and to return what it
took (`include/LinkAudioStream.h:126-127`), so a partial take left every frame between `w` and `n`
unsent, silently: the counter still fired once, the audio did not.

## Decision: REAL

- The contract the code violated, in the header: `include/LinkAudioStream.h:126-127`
  (`//! Producer: write up to \a frames (all or what fits); returns the frames written.` then
  `std::size_t write(const float* interleaved, std::size_t frames);`).
- The defect, at HEAD: `src/core/LinkAudioStream.cpp:189-190`. `written` kept the true count and
  `done` advanced by the chunk, so the loop never retried the refused frames and the frames after
  them were copied from the wrong offset.
- Consequence: a period the TX ring could only partly accept lost `n - w` frames per partial chunk
  with no error; `txOverruns` (`include/LinkAudioStream.h:168`, "periods the TX ring had no room
  for") did count the period, so the report showed the event while the wire had a hole. The
  finding's "instead of retried **or counted as overflow**" is half right: the overflow was
  counted, the frames were not retried. The discarding half is the defect, and it is real.

## The fix, at the cause

The loop moved into a header-only helper so the retry can be tested at the seam the ring itself
provides, and the audio thread's path calls it:

- `include/LinkAudioSend.h:56-73` - `sendFramesInChunks(frames, count, chunk, buf, write)`:
  `const std::size_t w = write(buf, n); written += w; if (w == 0) { break; }`. Only the frames the
  writer took advance the copy, so the next chunk starts at the first refused frame; a writer that
  takes nothing ends the loop instead of being asked again (no spin on the audio thread).
  Header-only template argument, no allocation, no lock, no logging, no I/O; one preallocated
  `float` buffer of `chunk` frames, and the writer is a stack lambda inlined at the call site.
- `src/core/LinkAudioStream.cpp:184-186` - `sendFrames` calls it with `TxChunkFrames` (1024) and
  `[this](const float* buf, std::size_t n) { return m_tx.write(buf, n); }`; `txOverruns` keeps its
  documented meaning: one increment per period when `written < count` (not one per partial chunk).
- The sample-rate guard stays first (`:180`), so the reconfiguration path is unchanged.
- Registered as fork-NEW product code in `tests/fork-sources.txt` and `tests/all-sources.txt`.

Callers and siblings checked:

| path | file:line | verdict |
| --- | --- | --- |
| the only caller of the helper | `src/core/LinkAudioStream.cpp:184` | calls it, no other caller exists |
| the only caller of `sendFrames` | `src/core/LinkAudioStream.cpp:169` (`process`) | unchanged |
| the ring's consumer (I/O thread) | `src/core/LinkAudioSocket.cpp:200` `sendPending` | consistent: it reads `min(available, AudioMaxPacketFrames)` and returns on `n == 0`; it never reads past what is queued |
| the receive mirror | `src/core/LinkAudioStream.cpp:189` `addFromRing` | not this defect: a short RX read is the documented underrun path (`anUnderrunDiscardsTheStalePartialFrames`) |
| the wider type | `f_cnt_t` -> `std::size_t` | `count >= 0` is a period length; the cast is the same one the old loop made |

## Regression test

`tests/src/core/LinkAudioStreamTestParts1.h:392-473`,
`LinkAudioStreamTest::aPartiallyTakenChunkIsResentFromItsFirstRefusedFrame`, declared in
`tests/src/core/LinkAudioStreamTest.cpp:187-195`, includes `include/LinkAudioSend.h`.

The ring drains on the I/O thread, so a partial take at a chosen frame cannot be made without a
race. The test's seam is a scripted writer with the ring's own contract, and no thread, clock or
sleep is involved:

| case | writer script | what it pins |
| --- | --- | --- |
| 1 (the bug) | `{300, 724}`, count 1024 = one chunk | two calls at frame offsets 0 and 300, all 1024 frames delivered in order, values compared sample by sample |
| 2 (exhaustion) | `{0}` | exactly one call, returns 0, no spin |
| 3 (fill-up between calls) | `{256, 0}` | two calls, 256 frames sent, loop ends on the empty take |
| 4 (normal path) | all taken, count 2048 | one call per 1024-frame chunk, contiguous offsets |
| 5 (wiring) | - | `src/core/LinkAudioStream.cpp` routes through `sendFramesInChunks(`, so the audio thread gets the retry |

Case 1 fails on the pre-fix loop with `Actual 300` vs `Expected 1024` (log `test-red-a.log`).
Audio-thread constraint: the helper adds no allocation, lock, wait, log or I/O to `process()`; the
existing `audioThreadAllocatesNothing` case (same binary) still counts zero.

## Commands and exit codes (all run in the worktree, logs in the run's `logs/`)

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target LinkAudioStreamTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R LinkAudioStreamTest --output-on-failure` (baseline, before the fix) | `test-1-baseline.log` | 0 (1/1, 6.20 s) |
| 3 | `cmake --build build --target LinkAudioStreamTest -j4` (fix + test) | `build-2.log` | 0 |
| 4 | `cd build/tests && ctest -R LinkAudioStreamTest --output-on-failure` | `test-2.log` | 0 |
| 5 | `cd build/tests && ./LinkAudioStreamTest aPartiallyTakenChunkIsResentFromItsFirstRefusedFrame` | `test-3-newcase-green.log` | 0 (PASS) |
| 6 | RED: `cp logs/LinkAudioSend.red-a.h include/LinkAudioSend.h` (pre-fix loop, same seam), `cmake --build build --target LinkAudioStreamTest -j4` | `build-red-a.log` | 0 |
| 7 | RED: `cd build/tests && ./LinkAudioStreamTest aPartiallyTakenChunkIsResentFromItsFirstRefusedFrame` | `test-red-a.log` | **1** (`Actual 300`, `Expected 1024`, `Parts1.h(428)`) |
| 8 | restore: `cp logs/LinkAudioSend.fixed.h include/LinkAudioSend.h`, `cmake --build build --target LinkAudioStreamTest -j4` | `build-green-a.log` | 0 |
| 9 | GREEN: same focused test | `test-green-a.log` | 0 |
| 10 | 4b: `git diff -- include/LinkAudioSend.h src/core/LinkAudioStream.cpp > logs/fix.patch` | `fix.patch` (119 lines) | 0 |
| 11 | 4b: `git apply -R logs/fix.patch` | `revert-4b.exit` | 0 |
| 12 | 4b: `cmake --build build --target LinkAudioStreamTest -j4` (reverted) | `build-4b-red.log` | **2** (`tests/src/core/LinkAudioStreamTest.cpp:62:10: fatal error: LinkAudioSend.h: No such file or directory`) |
| 13 | 4b: `git apply logs/fix.patch` | `reapply-4b.exit` | 0 |
| 14 | 4b: `cmake --build build --target LinkAudioStreamTest -j4` (restored) | `build-4b-green.log` | 0 |
| 15 | 4b: `cd build/tests && ./LinkAudioStreamTest aPartiallyTakenChunkIsResentFromItsFirstRefusedFrame` | `test-4b-green.log` | 0 |
| 16 | `cmake --build build --target zene -j4` (production target) | `build-5-zene.log` | 0 |
| 17 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (8/8 PASS) |

Step 12 is a build failure, not a test failure: the prescribed reverse patch removes the new
header, so the test cannot compile against it. That is why step 6-7 exists - it reverts only the
loop's semantics at the same seam, so the RED is a runtime assertion failure (step 7) rather than
a missing file. The header was restored byte-for-byte: sha256
`84e0dd2399121d24c3bebced67a023a7c47290b5808668c5f89c3ccaa3f60bc9` before, after step 8 and
after step 13 (`sha-fixed.txt`, `sha-restored-a.txt`, `sha-reapplied-4b.txt`).

Gates (`gates-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures PASS; complexity and file-length report "no new item in your files";
`RESULT: PASS`.

## Self-check

Answers to the five ASK items `submit_check.py` prints for a bug fix (its run: `EXIT=0`,
`RESULT: PASS - submit`, log `submit-check-1.log`).

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Reverted: exit **1** on `Actual 300` vs `Expected 1024` (step 7, `test-red-a.log`). Restored: exit
  **0** (steps 5, 9, 15; `test-3-newcase-green.log`, `test-green-a.log`, `test-4b-green.log`). The
  prescribed reverse patch (step 12) also stops the build, exit **2**, because it removes the header
  the test includes; step 6-7 is the same revert at the seam, which keeps the build and fails the
  behaviour.
- **"The test is deterministic: no wall-clock timing, sleeps or races."**
  The seam is the scripted writer passed to `sendFramesInChunks` (`{300, 724}`, `{0}`, `{256, 0}`,
  and all-taken); the assertions are call count, call offset and the delivered samples. No thread,
  no sleep, no `QTest::qWait`, no clock.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent."** `sendFramesInChunks` (`include/LinkAudioSend.h:56`) has one caller,
  `sendFrames` (`src/core/LinkAudioStream.cpp:184`), which has one caller, `process` (`:169`). The
  ring's consumer `sendPending` (`src/core/LinkAudioSocket.cpp:200`) already reads only what is
  queued and returns on an empty read. `txOverruns` keeps one increment per period
  (`include/LinkAudioStream.h:168`). The sample-rate guard stays before the copy (`:180`).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it."** No save/load, project format,
  config, command surface or wire format changed, and no control command was added; the only
  behaviour change is a period the ring could not fully accept, which now reports the true offset
  instead of skipping frames. The other 21 cases of `LinkAudioStreamTest` pass in the same run
  (`test-2.log`), including the loopback sample-exact exchange, the rate-change cases and
  `audioThreadAllocatesNothing`.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended contract."**
  Not claimed: the verdict is FIXED, on the pre-fix code at `src/core/LinkAudioStream.cpp:189-190`
  (HEAD before this commit) and the contract at `include/LinkAudioStream.h:126-127`.

Audio-thread constraint: the helper adds no allocation, lock, wait, log or I/O to `process()`;
the buffer is the caller's preallocated `m_txBuf`, the writer is a stack lambda, and the existing
`audioThreadAllocatesNothing` case still counts zero allocations in the same binary.

## Other findings

- The brief said the build tree was configured and `zene` built, but
  `build/tests/LinkAudioStreamTest` did not exist; it was built first (step 1). No product change
  follows from that, only the extra build cycle.
- The finding's own "fix" sentence says the remainder should be "counted as overflow"; the old code
  already counted the period once (`written < count` -> one `m_txOverruns` per period). The counter
  is not the defect - the discarded frames are.
- Unrelated, untouched: `addFromRing` (`src/core/LinkAudioStream.cpp:189`) ignores `AudioRing::read`'s
  return like the old send loop did, but a short RX read there is the documented underrun path (it
  re-primes instead of losing audio), so it is not the same defect and is left as it is.
