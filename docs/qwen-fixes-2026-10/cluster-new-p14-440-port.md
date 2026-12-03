FIXED

# Cluster new-p14-440-port — project-file loop values can overflow during playback

Finding (Luna's patrol, port of cluster `new-p10-4`): *"Project-file loop values can overflow during playback."*

## Verdict and evidence

**REAL on this line, and FIXED at the cause.** The audio-clip loop's three stored values (`loopfrom`,
`loopframes`, `loopoffset`) are read from the project file as signed 64-bit source frames and clamped only to
non-negative values; the playback path then added them together and narrowed them to the Sample's `int` frame
fields. Both steps are undefined behaviour for the values a project file can hold. This is the defect cluster
`new-p9-10` filed under "Other findings" and deferred to `new-p10-4`
(`docs/qwen-fixes-2026-10/cluster-new-p9-10.md:37`); `new-p10-4` closed as NEEDS-CONTEXT because that worktree
had no audio-clips feature (`docs/qwen-fixes-2026-10/cluster-new-p10-4.md:1-24`). This line has it, so the fix is
made here.

### Where the values come from (project file, unconstrained)

- `src/core/Clip.cpp:722` — `edits.audioLoopFrames = std::max<qlonglong>(0, element.attribute("loopframes", "0").toLongLong());`
- `src/core/Clip.cpp:725` — `edits.audioLoopStart = std::max<qlonglong>(0, element.attribute("loopfrom", "0").toLongLong());`
- `src/core/Clip.cpp:726` — `edits.audioLoopOffset = element.attribute("loopoffset", "0").toLongLong();` (no clamp at all;
  `toLongLong` saturates only at `INT64_MIN`/`INT64_MAX`).

### Where they overflowed (before this change)

- `src/core/ClipAudioLoop.cpp:45-49` (pre-fix `insideWindow`) — `start + frames <= sourceOut`. Both are the loaded
  64-bit values, so the sum overflows. A range starting at `INT64_MAX - 16` for 64 frames wraps to a negative end,
  which passes `<= sourceOut`, so `engaged()` (`:100-104`) reported a loop that is nowhere near the audio.
- `src/core/ClipAudioLoop.cpp:101-105` (pre-fix `fold`) — the same addition in `end = audioLoopStart + audioLoopFrames`,
  and `position - audioLoopStart` with no guard on `position`.
- `src/core/ClipAudioLoop.cpp:203-216` (pre-fix `snapshotAudioLoop`) — `in + audioLoopOffset + elapsed` (the offset is
  unconstrained, and `elapsed` is non-zero for any pass that starts inside the clip), then the loop points and the
  cursor were narrowed with `static_cast<int>` and handed to the Sample.
- `src/core/Sample.cpp:220-226` — `Sample::render`'s `Loop::On` branch only wraps a cursor that is at or past the loop
  end (`:225`); it has no lower bound. `:244` then indexes `m_buffer->data()[state->m_frameIndex]` unchecked, so a
  narrowed negative or huge frame reads outside the buffer on the render thread.

### What the regression shows on the unmodified tree (RED, `test-1-red.log`, EXIT=8)

```
FAIL!  : AudioClipLoopTest::aLoopRangeTheStoredFrameCountCannotHoldDoesNotPlay() '!audioloop::engaged(*subject)' returned FALSE. ()
   Loc: [../../tests/src/core/AudioClipLoopTest.cpp(439)]
FAIL!  : AudioClipLoopTest::aLoopOffsetTheStoredFrameCountCannotHoldStaysInsideTheLoop() 'buffer[2][0] >= stepLevel(4) - 0.003f && buffer[2][0] <= stepLevel(7) + 0.003f' returned FALSE. (the pass began outside its loop, at level 0.05)
   Loc: [../../tests/src/core/AudioClipLoopTest.cpp(464)]
```

The second line is the audible half: level `0.05` is the staircase's frame 0, the clip's intro, so the wrapped
negative position had pinned the pass there instead of inside the loop the project authored.

## The fix (`src/core/ClipAudioLoop.cpp`, 1 product file)

1. `saturatedAdd()` (`:42-51`) — `a + b` held at the 64-bit limits. Used at both sites that add the stored
   `loopoffset` into a frame position: `rotated()` (`:201-203`, the control path) and
   `SamplePlayHandle::snapshotAudioLoop()` (`:231-234`, the render path).
2. `insideWindow()` (`:53-64`) — the end is compared as a DISTANCE, never as a sum:
   `start >= in && start <= out && frames <= out - start`. Equivalent to the old test for every range that fits
   (so `withLoop`/`engaged` accept exactly what they accepted), and defined for every range that does not.
3. `fold()` (`:116-127`) — a range whose end does not fit the 64-bit frame count is not a loop: it returns the
   position itself, as it already did for `frames <= 0`. The subtraction is guarded by the branch
   (`position >= end > start`), so it cannot overflow either.

After 2 and 3, `snapshotAudioLoop`'s narrowing at `:236-237` and `:239` is bounded: `engaged()` has proved
`0 <= start` and `start + frames <= sourceOut`, and `fold()` returns a frame in `[0, sourceOut]`, so every value
handed to `setAllPointFrames`/`setFrameIndex` is already inside the buffer that `Sample::render` indexes. The
premise the function already relied on for `sampleSize()` — a Sample's frame fields are `int` — is unchanged.

Realtime (I8): two `TimePos`/int comparisons in `insideWindow`, two compares and a modulo in `fold`, and one
saturating add — no allocation, free, lock, wait, log or Qt call, and nothing new per period. No undo step
changed, no control command added, no serialisation changed (old projects load exactly as before: the loader is
untouched, so a stored loop is still read and saved verbatim and an ordinary project's bytes and render are
unchanged).

## Test matrix (procedure step 3)

| Path | Test |
| --- | --- |
| Normal path | `aLoopedClipRepeatsItsLoopAcrossTheClip` (an ordinary loop still engages and repeats; unchanged, passes) and `aLoopOffsetTheStoredFrameCountCannotHoldStaysInsideTheLoop` asserts `engaged()` is true for the valid range it corrupts only by offset |
| Failure (the bug), both bound values | `aLoopRangeTheStoredFrameCountCannotHoldDoesNotPlay`: `loopfrom = INT64_MAX-16`, `loopframes = 64` restored from a project element → not engaged, `fold` names the position itself, render identical to the no-loop render |
| Failure (the bug), the rotation offset | `aLoopOffsetTheStoredFrameCountCannotHoldStaysInsideTheLoop`: valid loop, `loopoffset = INT64_MAX`, a pass that begins 16 ticks inside the clip → the pass starts on the loop's own audio (steps 4..7), not on the intro |
| Exhaustion | the same two cases use the extreme representable values (`INT64_MAX-16`, `INT64_MAX`); no loop iteration is unbounded, the fold is one modulo |
| Reconfiguration | `aLoopOutsideTheTrimmedWindowIsNotEngaged` re-configures the window and re-engages (passes); `theLoopIsAnAdditiveAttributeAndUndoes` sets, undoes and clears the loop (passes) |
| Audio-thread constraints | `theLoopedRenderAllocatesNothing` (allocation probe on the looped render, passes); the fix itself adds only comparisons and one saturating add |
| Supported platforms | `std::numeric_limits`, `std::max`, plain `int64_t` arithmetic; no `__int128`, no Qt-6-only API, no `windows.h` name |

Prerequisites checked before editing: the `AudioClipLoopTest` target exists and builds
(`tests/CMakeLists.txt:1236`), `src/core/ClipAudioLoop.cpp` is registered as a fork-NEW file
(`tests/fork-sources.txt:1727`, `tests/all-sources.txt:1647`) so no `upstream-modifications.txt` entry is needed,
and the `SamplePlayHandle(SampleClip*, SampleWindow)` seam used by the second test is public
(`include/SamplePlayHandle.h:72`).

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-440-port`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-440-port.r2/logs`.

| Step | Command | EXIT | Log |
| --- | --- | ---: | --- |
| build, baseline | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-1.log` |
| baseline test | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | 0 | `test-0-baseline.log` (1/1 passed) |
| RED build (tests only, no product change) | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-2-red.log` |
| RED run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | **8** | `test-1-red.log` (2 failed, quoted above) |
| GREEN build | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | 0 | `test-2-green.log` |
| GREEN slots proved to run | `cd build/tests && ctest -R AudioClipLoopTest -V` | 0 | `test-3-green-verbose.log` (`PASS : ...aLoopRange...`, `PASS : ...aLoopOffset...`, `Totals: 18 passed, 0 failed, 0 skipped`) |
| family build | `cmake --build build --target SampleClipWindowTest SampleClipWindowRemainderTest ClipConsolidateTest ControlSessionRecordLandPlaybackTest -j4` | 0 | `build-4-family.log` |
| family run | `cd build/tests && ctest -R "AudioClipLoopTest\|SampleClipWindowTest\|SampleClipWindowRemainderTest\|ClipConsolidateTest\|ControlSessionRecordLandPlaybackTest" --output-on-failure` | 0 | `test-7-family.log` (5/5 passed) |
| 4b — reverse the product fix | `git diff -- src/core/ClipAudioLoop.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `test-8-4b-revert.log` |
| 4b RED build | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-5-4b-red.log` |
| 4b RED run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | **8** | `test-9-4b-red.log` (the same two failures) |
| 4b — reapply | `git apply .../logs/fix.patch` | 0 | `test-10-4b-reapply.log` |
| 4b GREEN build | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-6-4b-green.log` |
| 4b GREEN run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | 0 | `test-11-4b-green.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` |

`gate-1.log` prints `RESULT: PASS` with all eight rows `PASS` (`fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`).

## Changes

- `src/core/ClipAudioLoop.cpp` — `saturatedAdd`; `insideWindow` distance form; `fold` end guard; both
  offset sums saturated.
- `tests/src/core/AudioClipLoopTest.cpp` — two new slots (the regression), no existing assertion touched.

## Other findings

- The comment `insideWindow` carried before this change (`src/core/ClipAudioLoop.cpp:44` pre-fix) claimed "Both
  operands are 64-bit (frames is at most f_cnt_t's range), so the sum cannot overflow", and
  `docs/qwen-fixes-2026-10/cluster-new-p16-326.md:23` describes the same test as being "in 64-bit". Both were wrong:
  the operands are the project file's 64-bit values, not frame counts. The comment is corrected and the test is now
  overflow-free.
- `src/core/Clip.cpp:726` still loads `loopoffset` with no bound at all. It is harmless now (every use saturates or
  folds), but a loader-side bound would reject the data earlier; a real bound needs the clip's sample frame range,
  which the loader does not have, so it was left alone rather than guessed.

## Self-check

The completion check (`submit_check.py`, `submit-1.log`, `RESULT: PASS`, EXIT=0) asks five questions; each is
answered here by the matching item below.

- **ASK: "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — RED:
  `git diff -- src/core/ClipAudioLoop.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0
  (`test-8-4b-revert.log`), `cmake --build build --target zene AudioClipLoopTest -j4` EXIT=0
  (`build-5-4b-red.log`), `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` **EXIT=8**
  (`test-9-4b-red.log`, both new slots failing with the messages quoted above). GREEN: `git apply logs/fix.patch`
  EXIT=0 (`test-10-4b-reapply.log`), build EXIT=0 (`build-6-4b-green.log`), ctest EXIT=0 (`test-11-4b-green.log`).
  The same two slots also fail on the untouched tree (`test-1-red.log`, EXIT=8) and pass in the verbose run
  (`test-3-green-verbose.log`, EXIT=0, `PASS` for both, `Totals: 18 passed, 0 failed, 0 skipped`).
- **ASK: "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses)."** — No clock, sleep, thread or retry. The values are injected, not timed: the first slot restores a fixed
  project element (`loopfrom = INT64_MAX-16 = 9223372036854775791`, `loopframes = 64`,
  `loopoffset = INT64_MAX-32 = 9223372036854775775`) into a clip built from a fixed 64-tick staircase buffer, and
  asserts `engaged()`, `fold(1000) == 1000` and that the export equals the no-loop export. The second slot injects the pass
  through the public seam `SamplePlayHandle(SampleClip*, const SampleWindow&)` (`include/SamplePlayHandle.h:72`) with
  a fixed window starting 16 ticks in, and reads the first rendered frames. `initTestCase` stops the dummy audio
  device (`Engine::audioEngine()->audioDev()->stopProcessing()`), so the pass runs on one thread with no device
  callback. Both slots passed twice (before the 4b revert and after it) with identical values.
- **ASK: "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent."** — The three uses of the loaded values were each fixed where the arithmetic happens
  (`insideWindow` for `engaged`/`withLoop`, `fold` for both folds, `saturatedAdd` for the two offset sums; all four
  are in `src/core/ClipAudioLoop.cpp`, no header changed). Callers checked: `engaged` (`:100-105`, used by
  `SampleTrack::play`'s window choice and by `snapshotAudioLoop`), `withLoop` (`:137-163`, `clip.set_loop`),
  `rotated` (`:195-215`, `note.rotate`), `window` (`:129-135`). The narrowing in `snapshotAudioLoop` (`:236-239`)
  is bounded by the two fixed functions: `engaged()` proves `0 <= start` and `start + frames <= sourceOut`, and
  `fold()` returns a frame in `[0, sourceOut]`, so every value handed to the Sample is inside its buffer. The
  `sampleSize()` narrowing on the same line is the pre-existing `int` premise of the Sample's own frame fields.
- **ASK: "No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** — The loader (`src/core/Clip.cpp:722-727`) and the
  writer are untouched, so a project still loads and re-saves exactly its own bytes. `insideWindow`'s new form is
  equivalent to the old one for every range that does not overflow (`start + frames <= out` ⟺
  `start <= out && frames <= out - start`), and `fold`'s guard only fires where the old code would have overflowed,
  so no playable loop is rejected. Evidence: the family run `test-7-family.log` EXIT=0 (5/5) and the 18 slots of
  `AudioClipLoopTest` pass, including the set/undo/clear and the trimmed-window cases; no new control command, no
  new undo step.
- **ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** — Not applicable: the verdict is FIXED.
- **Verdict backed by evidence:** REAL. `src/core/Clip.cpp:722-726` (the values), `src/core/ClipAudioLoop.cpp:45-49`
  and `:101-105` and `:203-216` (the overflowing arithmetic, pre-fix line numbers in the diff), and the RED log
  quoted above, which shows `engaged()` accepting a range no frame position holds.
- **Realtime, undo, commands:** comparisons and one saturating add on the pass path; `theLoopedRenderAllocatesNothing`
  passes; no undo step, no command, no serialisation change.
- **Registration and gates:** `src/core/ClipAudioLoop.cpp` was already a fork-NEW registered file; the test file
  already existed. `gate-1.log`: `RESULT: PASS`, EXIT=0.

