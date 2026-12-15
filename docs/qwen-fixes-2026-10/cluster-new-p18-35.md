FIXED

# cluster new-p18-35: InputChannelRing::read() could overflow a consumer buffer after a width change

## Verdict: REAL (API contract defect), fixed at the cause

Before the fix, `InputChannelRing::read(float* dst, std::size_t frames, int* width)`
(`include/InputChannelRing.h:141` on base 8e48d6bd35) documented "dst must hold at
least frames * channels() floats", but it loads the width itself
(`m_channels.load(...)` after the write index, old line 148) and copies
`toRead * channels` floats (old lines 151-161), with no bound from the destination.
`adoptWidth()` (`include/InputChannelRing.h:94-100`) may switch the width whenever
the ring is empty. So a consumer that follows the documented contract (it reads
`channels()` == 2 and sizes `dst` for 2 channels) overflows `dst` when the producer
adopts width 8 and publishes frames before `read()` runs. That contract cannot be
met from the consumer's side.

Impact today: the only production caller, `AudioWideInputStage::drain`
(`src/core/AudioWideInputStage.cpp:120-122`), passes a buffer sized
`maxChannels * capacityFrames` (constructor, `src/core/AudioWideInputStage.cpp:47-52`)
and never asks for more than `capacityFrames` frames. So the engine's wide-input path
was not overflowing. The defect is in the ring's public consumer API, which the test
drives directly. The ring has no other callers: fff search for `InputChannelRing` finds
only `include/AudioWideInputStage.h:128` (private `m_stage`) and the ring's own test.

## Fix

- `include/InputChannelRing.h:145`: `read(float* dst, std::size_t dstFloats, std::size_t frames, int* width = nullptr)`.
  The copy is bounded at line 156: `toRead = min(frames, available, dstFloats / width)`,
  so only whole frames that fit are read and the rest stay in the ring. `m_channels`
  is never below 1 (constructor clamp, and `adoptWidth` refuses values below 1), so the
  division is safe. There is no allocation, lock or syscall, so read() is still
  realtime-safe.
- `src/core/AudioWideInputStage.cpp:121-122`: drain passes `buffer.size()`. That buffer
  is sized for `maxChannels * capacityFrames`, so in production the bound never cuts a
  read short, and the stage's behaviour does not change.
- An old 3-argument call `read(dst, frames, &width)` no longer compiles (there is no
  conversion from `int*` to `std::size_t`), so no caller can silently keep the
  unbounded form.
- The class is header-only and has no saved data, commands or undo, so saved projects
  are not affected.

## Regression test

`tests/src/core/InputChannelRingTest.cpp`, two new slots:
- `readNeverWritesPastTheConsumersBufferAfterAWidthChange`: the ring is at width 2 and the consumer sizes 4 frames x 2 = 8 floats. The producer then calls `adoptWidth(8)` and writes 4 frames. read() must return 1 frame at width 8 and leave the guard area untouched; the 3 frames that did not fit can be read next.
- `readOfLessThanOneFrameTakesNothing`: with 7 floats of room and an 8-channel frame, read() returns 0, writes nothing, and the frame stays in the ring.

The interleaving runs sequentially on one thread, so the test has no threads, sleeps or
timing. The helper `readInto` uses a C++20 `requires` check. With it the test also
compiles against the old 3-argument API, so the red run fails at runtime on the overrun
rather than failing to compile. The guard is inside the vector, so the old API's overrun
causes no undefined behaviour.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-35.r1/logs)

RED (test added, fix not applied):
- `cmake --build build --target InputChannelRingTest -j4 > $L/build-1-red.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R InputChannelRingTest --output-on-failure > $L/test-1-red.log 2>&1` → EXIT=8
  - `FAIL! readNeverWritesPastTheConsumersBufferAfterAWidthChange() ... Actual (got): 4, Expected: 1` (InputChannelRingTest.cpp(135))
  - `FAIL! readOfLessThanOneFrameTakesNothing() ... Actual (got): 1, Expected: 0` (InputChannelRingTest.cpp(157))

GREEN:
- `git apply $L/fix.patch` → EXIT=0
- `cmake --build build --target zene InputChannelRingTest CapturePublisherTest -j4 > $L/build-2-green.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R 'InputChannelRingTest|CapturePublisherTest' --output-on-failure > $L/test-2-green.log 2>&1` → EXIT=0 ("100% tests passed out of 2")

Step 4b, proving the test catches the bug:
- `git diff -- include/InputChannelRing.h src/core/AudioWideInputStage.cpp > $L/fix.patch && git apply -R $L/fix.patch` → EXIT=0
- `cmake --build build --target zene InputChannelRingTest -j4 > $L/build-3-4b-red.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R InputChannelRingTest --output-on-failure > $L/test-3-4b-red.log 2>&1` → EXIT=8 (same two FAIL! lines; 5 passed, 2 failed)
- `git apply $L/fix.patch` → EXIT=0
- `cmake --build build --target zene InputChannelRingTest CapturePublisherTest -j4 > $L/build-4-4b-green.log 2>&1` → EXIT=0
- `cd build/tests && ctest -R 'InputChannelRingTest|CapturePublisherTest' --output-on-failure > $L/test-4-4b-green.log 2>&1` → EXIT=0 ("100% tests passed out of 2")

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` → EXIT=0. All rows passed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files"). RESULT: PASS.

The DeepSeek worker that ran step 4b and the gates could not write to the log folder,
because its shell saw it as a read-only mount. It wrote to a scratch directory, and I
copied those logs into the log folder. I checked with `cmp` (EXIT=0) that its
`fix.patch` is byte-identical to `$L/fix.patch`, and I read the tails of
test-3-4b-red.log and gates-1.log myself.

## Concurrency reasoning (TSan does not run on this box)

The fix adds no new shared state. The width is still loaded after the acquire of the
write index. `adoptWidth` is refused while frames are unread, so every frame that
`read()` copies has the width it reports. The new bound uses only the consumer's own
argument.

## Self-check

- Red/green: with the product change reverted, the test FAILS (step 4b: `ctest -R InputChannelRingTest`, EXIT=8, test-3-4b-red.log). With the change applied it PASSES (EXIT=0, test-4-4b-green.log). The earlier RED/GREEN pair gave the same result (EXIT=8 / EXIT=0).
- Deterministic: no threads, sleeps or clock reads. The race interleaving (consumer reads `channels()`, then the producer runs `adoptWidth(8)` + `writeBlock`, then the consumer runs `read()`) is played in that order on one thread with fixed values (ring 16 frames, width 2 to 8, 4 frames, values 1..32, sentinel -1234). The seam is the `readInto` helper.
- Fix at the cause and complete: the bound is inside `read()` itself. Every caller was checked: `AudioWideInputStage::drain` (`src/core/AudioWideInputStage.cpp:122`) is the only production caller, and fff finds no other user of the ring. The producer-side siblings, `writeBlock` (bounded by the ring's own storage) and `adoptWidth` (bounded by `maxChannels`), do not write into caller memory. The old 3-argument form no longer compiles, so no caller can be left on it.
- No collateral damage: no saved data, commands or undo are involved. Drain's buffer is `maxChannels * capacityFrames` and it reads at most `capacityFrames` frames, so the new bound never cuts a production read short. CapturePublisherTest passes (EXIT=0).
- Verdict is FIXED (REAL), not ALREADY-FIXED or FALSE-POSITIVE. The evidence for the defect is the old contract at `include/InputChannelRing.h:137-161` on base 8e48d6bd35.
- Registration: there are no new product files. `include/InputChannelRing.h` and `src/core/AudioWideInputStage.cpp` are fork files (`tests/fork-sources.txt:1233` and `:1709`), so they need no upstream-modifications entry. The fork-sources gate passed (gates-1.log).
- Skips: none. The new slots contain no QSKIP or QEXPECT_FAIL.
- Complexity and file length: the gate reports "no new item in your files". The test file is about 165 lines and the header is about 240.
- Realtime: `read()` still does no allocation, locking or logging; the only change is a `std::min` over three values.
- No control commands were added. No undo, transport, Song or AudioEngine files were touched, so no state-sequence artifact is needed.
- Every build named its target (`zene`, `InputChannelRingTest`, `CapturePublisherTest`).

Delegation: Sonnet wrote the regression test (to my design) and ran the RED and GREEN builds and tests. DeepSeek ran the step-4b revert/reapply cycle and feature_check.py. I diagnosed the bug, wrote the product fix (two files, 12+/7-), reviewed the test diff, checked the log tails and wrote this report. Haiku was unavailable this session.

## Other findings

None.
