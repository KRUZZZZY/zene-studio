FIXED

# Cluster new-p16-326: audio loops were checked against the whole file, not the clip's trimmed window

## Evidence the bug was real

`src/core/ClipAudioLoop.cpp` (before the fix):

- `engaged()` (old line 83) accepted a loop when `audioLoopStart + audioLoopFrames <= sampleSize()`, the whole file.
  It never compared with `sampleWindow()` (`include/SampleClip.h:108`), whose `[sourceIn, sourceOut)` is the part of
  the file the clip plays (`include/SampleWindow.h:35-41`).
- `withLoop()` (old lines 119-132) only refused `start < 0` and `start + frames > size` (the file size), so on a
  trimmed clip a loop ending after `sourceOut`, or starting (via a negative start tick, a direct C++ call) between 0
  and `sourceIn`, was stored and then played audio the trim had removed.

Reach: `clip.set_loop` (`src/core/ControlCommandsClipEnvelope.cpp:203-217`) calls `withLoop`. Its `start` is bounded
to >= 0 by the schema (see cluster-new-p16-328), so through the command the reachable half is the upper bound (loop
past `sourceOut`); the lower bound is reachable by direct C++ callers and by a saved loop or a window trimmed after
the loop was set (`engaged()`).

## Fix (`src/core/ClipAudioLoop.cpp`)

New helper `insideWindow(clip, start, frames)` (anonymous namespace): `start >= sourceIn && start + frames <= sourceOut`
in 64-bit. It replaces the whole-file size test in both `engaged()` and `withLoop()`; `withLoop` also refuses
`start < sourceIn` (the old `start < 0` check). `sampleOf()` became unused and was removed. An untrimmed clip has
`sourceIn == 0`, `sourceOut == sampleSize()`, so it behaves exactly as before; the window is clamped to the buffer
(`SampleWindow::clamped`), so the file bound still holds. No audio-thread change: `engaged()` runs only where it ran
before (two integer compares, no allocation). No command added.

## Regression tests (`tests/src/core/AudioClipLoopTest.cpp`)

- `aLoopOutsideTheTrimmedWindowIsRefused`: clip trimmed to source ticks 16..48 of a 64-tick staircase; `clip.set_loop`
  reaching tick 56 is refused (InvalidArgs); `withLoop` from before the in-point is refused; a loop over exactly the
  window is accepted and engaged.
- `aLoopOutsideTheTrimmedWindowIsNotEngaged`: loops before the in-point and past the out-point (stored directly in
  the clip's edits) are not engaged; one inside is; trimming the window past the loop's start disengages it.

No timing, sleeps or threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-326.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target AudioClipLoopTest -j4 > build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure > test-1.log` | 8 (2 failed: ...IsRefused at test.cpp:309, ...IsNotEngaged at :335) |
| GREEN build | `cmake --build build --target zene AudioClipLoopTest -j4 > build-2.log` | 0 |
| GREEN run | `ctest -R AudioClipLoopTest > test-2.log` | 0 |
| family | `ctest -R "Loop\|AudioEditing\|SampleClip\|ClipEdit" > test-3.log` (18 missing test targets built first, build-3.log, EXIT 0) | 0, 21/21 passed |
| 4b revert | `git diff -- src/core/ClipAudioLoop.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b RED build/run | `cmake --build build --target AudioClipLoopTest -j4 > build-4.log`; `ctest -R AudioClipLoopTest > test-4.log` | 0 / 8 (same 2 failures) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b GREEN build/run | build-5.log / test-5.log | 0 / 0 |
| gates | `feature_check.py <worktree> > gates-1.log` | 0, RESULT: PASS (all 8 rows PASS) |

## Other findings

None.

Delegation: Haiku ran the RED build+test, the GREEN build+test+family run (including building 18 missing test
targets), and the 4b reverted-fix build+test; I wrote the fix and tests, did the patch apply/revert and the 4b green
rerun myself, and reviewed the diff.
