FIXED

# Cluster new-p14-440-port — project-file loop values can overflow during playback

Finding (Luna's patrol, port of cluster `new-p10-4`): *"Project-file loop values can overflow during playback."*

## Round 3: what the review sent back, and the correction

Round 2 held each sum of the stored rotation offset at the 64-bit limit (`saturatedAdd`) and folded from the limit.
That fixed the overflow and lost the phase: for a loop of three frames starting at 0, an offset of `INT64_MAX` and
passes that begin 1 and 2 frames apart, both folded **from `INT64_MAX`** and started on the same loop frame. The
review's counter-example is now a test (`aStoredOffsetKeepsEachPassesPhase`, `tests/src/core/AudioClipLoopTest.cpp:480`),
and it fails on the round-2 code (`test-1-red.log`, `test-11-4b2-red.log`: *"the pass beginning 1 frames in played 0.2,
expected 0.3"*).

The sums are now **exact**. One helper, `sumFrames` (`src/core/ClipAudioLoop.cpp:62-85`), adds the three terms with
unsigned 64-bit arithmetic (well defined, it wraps modulo 2^64) and reports which side of the range the true value is
on:

- **Inside** — the exact value, and `foldedFrom` (`:101-119`) passes it to `fold` unchanged, so before-the-loop,
  inside-the-loop and folded positions behave exactly as they did.
- **Above** — the true value is past the loop's end (the end is representable; that is checked first), so the frame is
  the loop's start plus the remainder of the true position modulo the loop. Each term is reduced first
  (`residueOf`, `:88-91`) and the three are added pairwise with a reduction after each add, so no unsigned sum can
  wrap: exact for every 64-bit value, with no `__int128` and no undefined behaviour.
- **Below** — 0, which is what `fold` already gives a position before the loop.

Both call sites use that one helper: the render path (`SamplePlayHandle::snapshotAudioLoop`, `:294-311`, call at
`:304`) and the rotation path (`rotated`, `:263-272`, call at `:272`). No loop, or a range whose end the frame count
cannot hold, keeps `fold`'s clamp.

## Verdict and evidence

**REAL, and FIXED.** The audio-clip loop's three stored values (`loopfrom`, `loopframes`, `loopoffset`) are read from
the project file as signed 64-bit source frames and clamped only to non-negative values; the playback path then added
them together and narrowed them to the Sample's `int` frame fields. Both were undefined behaviour for the values a
project file can hold. This is the defect cluster `new-p9-10` filed under "Other findings" and deferred to
`new-p10-4` (`docs/qwen-fixes-2026-10/cluster-new-p9-10.md:37`); `new-p10-4` closed as NEEDS-CONTEXT because that
worktree had no audio-clips feature (`docs/qwen-fixes-2026-10/cluster-new-p10-4.md:1-24`). This line has it.

### Where the values come from (project file, unconstrained)

- `src/core/Clip.cpp:722` — `edits.audioLoopFrames = std::max<qlonglong>(0, element.attribute("loopframes", "0").toLongLong());`
- `src/core/Clip.cpp:725` — `edits.audioLoopStart = std::max<qlonglong>(0, element.attribute("loopfrom", "0").toLongLong());`
- `src/core/Clip.cpp:726` — `edits.audioLoopOffset = element.attribute("loopoffset", "0").toLongLong();` (no clamp at all;
  `toLongLong` saturates only at `INT64_MIN`/`INT64_MAX`).

### Where they overflowed (before this cluster's fix)

- `src/core/ClipAudioLoop.cpp:126-131` (fixed `insideWindow`) — the pre-fix body compared `start + frames <= sourceOut`.
  Both are the loaded 64-bit values, so the sum overflows; a range starting at `INT64_MAX - 16` for 64 frames wraps to
  a negative end, which passed `<= sourceOut`, so `engaged()` (`:168-172`) reported a loop that is nowhere near the
  audio.
- `src/core/ClipAudioLoop.cpp:184-191` (`fold`, end guard) — the same addition in `end = audioLoopStart + audioLoopFrames`,
  and `position - audioLoopStart` with no guard on `position`.
- The pass's start frame, `in + offset + elapsed` at `:304` and `:272` — the offset is unconstrained and `elapsed` is
  non-zero for any pass that starts inside the clip; the narrowed result reached the Sample.
- `src/core/Sample.cpp:220-226` — `Sample::render`'s `Loop::On` branch only wraps a cursor at or past the loop end
  (`:225`); it has no lower bound. `:244` then indexes `m_buffer->data()[state->m_frameIndex]` unchecked, so a narrowed
  negative or huge frame reads outside the buffer on the render thread.

### What the regression shows on the pre-fix code (RED)

`test-1-red.log`, `test-11-4b2-red.log`, EXIT=8, identical:

```
FAIL!  : AudioClipLoopTest::aStoredOffsetKeepsEachPassesPhase() 'std::abs(heard - expected) < 1e-4f' returned FALSE. (the pass beginning 1 frames in played 0.2, expected 0.3)
   Loc: [../../tests/src/core/AudioClipLoopTest.cpp(529)]
FAIL!  : AudioClipLoopTest::aStoredOffsetKeepsEachPassesPhase() 'std::abs(heard - expected) < 1e-4f' returned FALSE. (the pass beginning 2 frames in played 0.2, expected 0.1)
   Loc: [../../tests/src/core/AudioClipLoopTest.cpp(529)]
FAIL!  : AudioClipLoopTest::aStoredOffsetKeepsTheRotationsPhase() Compared values are not the same
   Actual   (after.audioLoopOffset): 3157
   Expected (std::int64_t{7})      : 7
   Loc: [../../tests/src/core/AudioClipLoopTest.cpp(513)]
```

Three frames of a 0.1/0.2/0.3 staircase: a pass that begins one frame later must play the next frame (0.3, 0.1), and a
rotation by 8 ticks off a 24-tick loop must leave a 7-frame phase, whatever offset the file holds.

## Test matrix (procedure step 3)

| Path | Test |
| --- | --- |
| Normal path | `aLoopedClipRepeatsItsLoopAcrossTheClip` (an ordinary loop still engages and repeats; unchanged); `aStoredOffsetKeepsEachPassesPhase`'s first pass, whose sum (`INT64_MAX` with nothing elapsed) is Inside and folds through `fold` unchanged |
| Failure, the two bounds | `aLoopRangeTheStoredFrameCountCannotHoldDoesNotPlay` (`tests/…/AudioClipLoopTest.cpp:432`): `loopfrom = INT64_MAX-16`, `loopframes = 64` restored from a project element → not engaged, `fold` names the position itself, render identical to the no-loop render |
| Failure, the offset on the render path | `aStoredOffsetKeepsEachPassesPhase` (`:480`): a 3-frame 0.1/0.2/0.3 buffer at the output rate, loop `[0,3)`, `loopoffset = INT64_MAX`, three passes whose windows start 0, 1 and 2 source frames in — the first rendered frame must be 0.2, 0.3, 0.1 (phases 1, 2, 0 of the loop) |
| Failure, the offset on the rotation path | `aStoredOffsetKeepsTheRotationsPhase` (`:497`): `buildTrimmed` (in-point 6300), loop `[in, in+3*step)`, offset `INT64_MAX`, `note.rotate` by 8 ticks → `after.audioLoopOffset == 7` and `fold(after, in + 7) == 6307` |
| Inside and below the range | `aRotationByIntMinTurnsByItsWidenedMagnitude`, `aProjectFileCannotSupplyANegativeLoopStart`, `aLoopOffsetTheStoredFrameCountCannotHoldStaysInsideTheLoop` — unchanged, passing: the Inside branch is `fold` itself, the Below branch is the 0 `fold` already returned |
| Exhaustion | the extreme representable values (`INT64_MAX-16`, `INT64_MAX`, `INT_MIN` rotations); `sumFrames` covers all three carries of a three-term sum, and the Above branch reduces each term before adding, so no intermediate can wrap |
| Reconfiguration | `aLoopOutsideTheTrimmedWindowIsNotEngaged` re-trims and re-engages (passing); `theLoopIsAnAdditiveAttributeAndUndoes` sets, undoes and clears the loop (passing) |
| Audio-thread constraints | `theLoopedRenderAllocatesNothing` (allocation probe on the looped render, passing); the fix adds unsigned adds, compares and two signed `%` — no allocation, lock, wait or log |
| Supported platforms | `std::uint64_t` wrapping, signed `%`, `std::numeric_limits`; no `__int128`, no compiler builtins, no Qt-6-only API. The one narrowing (`static_cast<std::int64_t>(low)` for `low >= 2^63`) is C++20's modulo conversion |

Prerequisites checked before editing: the `AudioClipLoopTest` target exists and builds (`tests/CMakeLists.txt:1236`),
`src/core/ClipAudioLoop.cpp` is registered as a fork-NEW file (`tests/fork-sources.txt:1727`,
`tests/all-sources.txt:1647`), so no `upstream-modifications.txt` entry is needed, and the
`SamplePlayHandle(SampleClip*, SampleWindow)` seam the phase test drives is public (`include/SamplePlayHandle.h:72`).

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-440-port`; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-440-port.r3/logs`.

| Step | Command | EXIT | Log |
| --- | --- | ---: | --- |
| RED build (tests only, product unchanged) | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-1-red.log` |
| RED run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | **8** | `test-1-red.log` (18 passed, 2 failed; quoted above) |
| GREEN build | `cmake --build build --target zene AudioClipLoopTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R AudioClipLoopTest --output-on-failure` | 0 | `test-2-green.log` |
| GREEN slots proved to run | `cd build/tests && ctest -R AudioClipLoopTest -V` | 0 | `test-3-green-verbose.log` (`Totals: 20 passed, 0 failed, 0 skipped`; all four slots `PASS`) |
| family run | `cd build/tests && ctest -R "AudioClipLoopTest\|SampleClipWindowTest\|SampleClipWindowRemainderTest\|ClipConsolidateTest\|ControlSessionRecordLandPlaybackTest" --output-on-failure` | 0 | `test-4-family.log` (5/5 passed) |
| 4b — reverse the product fix (first cycle, pre-split code) | `git diff -- src/core/ClipAudioLoop.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `test-5-4b-revert.log` |
| 4b RED build / run (first cycle) | `cmake --build build --target zene AudioClipLoopTest -j4`; `ctest -R AudioClipLoopTest --output-on-failure` | 0 / **8** | `build-3-4b-red.log`, `test-6-4b-red.log` |
| 4b — reapply (first cycle) | `git apply .../logs/fix.patch` | 0 | `test-7-4b-reapply.log` |
| 4b GREEN build / run (first cycle) | `cmake --build …`; `ctest -R AudioClipLoopTest --output-on-failure` | 0 / 0 | `build-4-4b-green.log`, `test-8-4b-green.log` |
| gate (before the complexity split) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **1** | `gate-1.log` (`FAIL complexity`: `sumFrames` CCN 11) |
| complexity repair: `isNegative` extracted from `sumFrames` | no behaviour change | — | `src/core/ClipAudioLoop.cpp:56` |
| rebuild + rerun after the split | `cmake --build …`; `ctest -R AudioClipLoopTest --output-on-failure` | 0 / 0 | `build-5-green.log`, `test-9-green.log` |
| gate (final) | `python3 …/feature_check.py <worktree>` | 0 | `gate-2.log` (`RESULT: PASS`, 8/8 rows) |
| 4b — reverse the final fix | `git diff -- src/core/ClipAudioLoop.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | `test-10-4b2-revert.log` |
| 4b RED build / run (final) | `cmake --build …`; `ctest -R AudioClipLoopTest --output-on-failure` | 0 / **8** | `build-6-4b2-red.log`, `test-11-4b2-red.log` (18 passed, 2 failed; the same three lines) |
| 4b — reapply (final) | `git apply .../logs/fix.patch` | 0 | `test-12-4b2-reapply.log` |
| 4b GREEN build / run (final) | `cmake --build …`; `ctest -R AudioClipLoopTest --output-on-failure` | 0 / 0 | `build-7-4b2-green.log`, `test-13-4b2-green.log` |

`gate-2.log` prints `RESULT: PASS` with all eight rows `PASS` (`fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`).
`gate-1.log` is the run before the complexity split and is kept because the split happened after it.

## Changes

- `src/core/ClipAudioLoop.cpp` — `insideWindow` compares the window's end as a distance (round 1); `fold` refuses an end
  the frame count cannot hold (round 1); `sumFrames` / `residueOf` / `foldedFrom` replace round 2's `saturatedAdd` and
  fold the true, exact sum (round 3), used by both the render path and the rotation path; `isNegative` extracted so
  `sumFrames` stays under the complexity gate.
- `tests/src/core/AudioClipLoopTest.cpp` — four new slots and three small fixtures (`cycle`, `buildCycle`,
  `firstFrameOfPass`/`expectFirstFrame`); no existing assertion touched.

## Other findings

- The comment `insideWindow` carried before this cluster (`src/core/ClipAudioLoop.cpp:44` pre-fix) claimed "Both operands
  are 64-bit (frames is at most f_cnt_t's range), so the sum cannot overflow", and
  `docs/qwen-fixes-2026-10/cluster-new-p16-326.md:23` describes the same test as being "in 64-bit". Both were wrong:
  the operands are the project file's 64-bit values, not frame counts. The comment is corrected and the test is now
  overflow-free.
- `src/core/Clip.cpp:726` still loads `loopoffset` with no bound at all. It is harmless now (every use is exact), but a
  loader-side bound would reject the data earlier; a real bound needs the clip's sample frame range, which the loader
  does not have, so it was left alone rather than guessed.

## Self-check

- **ASK: "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — Final
  cycle, on the code that is committed: `git diff -- src/core/ClipAudioLoop.cpp > logs/fix.patch && git apply -R
  logs/fix.patch` EXIT=0 (`test-10-4b2-revert.log`), `cmake --build build --target zene AudioClipLoopTest -j4` EXIT=0
  (`build-6-4b2-red.log`), `ctest -R AudioClipLoopTest --output-on-failure` **EXIT=8** (`test-11-4b2-red.log`: 18
  passed, 2 failed, the three lines quoted above); `git apply logs/fix.patch` EXIT=0 (`test-12-4b2-reapply.log`), build
  EXIT=0 (`build-7-4b2-green.log`), ctest EXIT=0 (`test-13-4b2-green.log`). The same three failures were seen before
  any product change (`test-1-red.log`) and in the first 4b cycle (`test-6-4b-red.log`).
- **ASK: "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses)."** — No clock, sleep, thread or retry. The phase slot builds a 3-frame 0.1/0.2/0.3 source at the engine's own
  output rate (so the resampler ratio is exactly 1 and a rendered frame is the source frame), stores
  `audioLoopStart = 0`, `audioLoopFrames = 3`, `audioLoopOffset = INT64_MAX` through `setClipEdits`, and drives three
  passes through the public seam `SamplePlayHandle(SampleClip*, const SampleWindow&)`
  (`include/SamplePlayHandle.h:72`) with windows starting 0, 1 and 2 frames in. The rotation slot uses the fixed
  `buildTrimmed` fixture (in-point 6300, asserted) and a fixed 8-tick rotation. `initTestCase` stops the dummy audio
  device (`Engine::audioEngine()->audioDev()->stopProcessing()`), so each pass runs on one thread. Both slots were run
  twice in each direction and produced identical numbers.
- **ASK: "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent."** — Every use of the loaded values goes through the two fixed predicates or the one exact fold:
  `insideWindow` (`:126-131`) for `engaged` (`:168-172`, read by `SampleTrack::play`'s window choice and by
  `snapshotAudioLoop`) and `withLoop` (`:205-231`, `clip.set_loop`); `fold` (`:184-191`) for a single position;
  `foldedFrom` (`:101-119`) for the three-term sums at both call sites — the render path (`:304`) and the rotation path
  (`:272`). `window` (`:197-203`) only adds frame positions that cannot leave the range. The narrowing in
  `snapshotAudioLoop` (`:306-309`) is bounded: `engaged` proves `0 <= start` and `start + frames <= sourceOut`, and
  `foldedFrom` returns a frame in `[0, sourceOut]`.
- **ASK: "No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** — The loader (`src/core/Clip.cpp:722-727`) and the writer
  are untouched, so a project loads and re-saves exactly its own bytes. `insideWindow`'s distance form is equivalent to
  the old test for every range that does not overflow, `fold`'s guard only fires where the old code overflowed, and
  `foldedFrom`'s Inside branch *is* `fold`, so every playable loop keeps its behaviour. Evidence: `test-4-family.log`
  EXIT=0 (5/5) and all 20 slots of `AudioClipLoopTest` passing (`test-3-green-verbose.log`,
  `test-13-4b2-green.log`), including the set/undo/clear and trimmed-window cases.
- **ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** — Not applicable: the verdict is FIXED.
- **The round-2 review's counter-example:** loop start 0, length 3, offset `INT64_MAX`, elapsed 1 and 2. With the
  exact arithmetic the residues are `(0 + 1 + 1) mod 3 = 2` and `(0 + 1 + 2) mod 3 = 0`, i.e. frames 2 and 0 — the
  0.3 and 0.1 the test asserts — where the saturated sum gave frame 1 for both. `test-3-green-verbose.log` shows the
  slot passing.
- **Realtime, undo, commands:** unsigned adds, compares and two signed `%` on the pass path;
  `theLoopedRenderAllocatesNothing` passes; no undo step, no control command, no serialisation change.
- **Registration and gates:** `src/core/ClipAudioLoop.cpp` was already a fork-NEW registered file; the test file already
  existed. `gate-2.log`: `RESULT: PASS`, EXIT=0.
