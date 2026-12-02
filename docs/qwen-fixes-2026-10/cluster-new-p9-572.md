FIXED

# Cluster new-p9-572 - an empty sample divided by zero while drawing

## Finding, and what the code says

An AudioFileProcessor with no sample holds a `Sample` whose buffer is `SampleBuffer::emptyBuffer()`
(`include/Sample.h:148`, `src/core/SampleBuffer.cpp:101-109`): zero frames, start and end frame
zero. `AudioFileProcessor` keeps that sample as a plain member (`plugins/AudioFileProcessor/AudioFileProcessor.h:153`),
and `AudioFileProcessorView` builds the waveform view over it unconditionally
(`plugins/AudioFileProcessor/AudioFileProcessorView.cpp:164-166` -> `213-222`). So a freshly created
sampler - or one whose file is missing - always opens the wave view on a zero-frame sample.

That made **REAL** the reported division at
`plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:213`:

- `paintEvent()` divides the three marker columns by `range()` (`m_to - m_from`), which is `0` for a
  zero-frame sample, and converts the resulting NaN back to `int` (`m_startFrameX`, `m_endFrameX`,
  `m_loopFrameX`). Converting NaN to an integer is undefined behaviour; the pre-fix run below aborts
  in it at exactly the line the finding names.
- `updateGraph()` divides by `sampleSize()` for `sampleStart`/`sampleEnd`; `0.0f / 0` is NaN, and
  `SampleThumbnail::visualize` (`src/gui/SampleThumbnail.cpp:119`) turns that ratio into an `int`
  column - the same undefined conversion one layer down.
- `slideSamplePointByFrames()` scales the drag offset by `frameOffset / sampleSize()`; with zero
  frames that is NaN, and `knob::slideTo()` hands it to the marker's model. `fittedValue()` does not
  clamp NaN (`tests/src/core/TapTempoTest.cpp:94`), so the model keeps it.
- `slide()` clamps with a lower bound of `startFrame() + 1` above an upper bound of `sampleSize()`,
  which is `0` - `std::clamp` requires `lo <= hi`.
- The constructor built `SampleThumbnail{*buf}` for the empty buffer, whose constructor reads
  `m_buffer->data()->data()` (`src/gui/SampleThumbnail.cpp:97`) - a member call on the null pointer
  an empty vector's `data()` returns.

`Sample` is the instrument's live sample, so no caller can be fixed elsewhere: the view itself has to
treat "no frames" as an empty state.

## The fix

Product code, `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp` and its header:

- `hasSampleFrames()` (`AudioFileProcessorWaveView.cpp:70`, declared at `AudioFileProcessorWaveView.h:183`)
  is the one predicate every frame ratio asks before dividing.
- `paintEvent()` (`AudioFileProcessorWaveView.cpp:223-231`): when the visible range is empty it puts
  the three marker columns on the graph's left edge - where `pointerCloseToStartEndOrLoop()` cannot
  reach them - draws the caption and returns. No division, no NaN, no markers.
- `paintSampleCaption()` (`AudioFileProcessorWaveView.cpp:306`, declared at
  `AudioFileProcessorWaveView.h:185`) is the caption block lifted unchanged out of `paintEvent()` and
  drawn by both paths (calls at `:228` and `:303`), so the panel keeps its shape in the empty state.
- `updateGraph()` (`AudioFileProcessorWaveView.cpp:377-381`): clears the graph and returns before the
  `sampleStart`/`sampleEnd` ratios when the sample has no frames.
- `slideSamplePointByFrames()` (`AudioFileProcessorWaveView.cpp:466`), `slide()`
  (`AudioFileProcessorWaveView.cpp:436`) and `knob::getValue()` (`AudioFileProcessorWaveView.cpp:593`)
  return without computing a ratio, so a drag or a knob click on an empty view cannot write NaN into
  a marker model.
- The constructor's thumbnail (`AudioFileProcessorWaveView.cpp:92`) is only built from a sample that
  has frames.

Nothing else changes: with frames to draw, every expression is the one that was there before
(`paintEvent`'s guard is the only new branch on the normal path, and the caption is the same code
moved), no serialization is touched, no control command is added, and the whole change is GUI-thread
paint/interaction code - the render path is not touched, so nothing new allocates, locks, waits or
logs on the audio thread.

## Regression test

`tests/src/core/AudioFileProcessorWaveViewTest.cpp` (the existing test file for this area, whose target
compiles the real `AudioFileProcessorWaveView.cpp`):

| line | test | covers |
|---|---|---|
| 78 | `emptySamplePaintsWithoutAFrameRatio` | construct + paint a zero-frame sample; the marker columns stay integers, the marker models keep their values |
| 108 | `draggingAMarkerOnAnEmptySampleKeepsTheModelFinite` | the drag path: the loop marker's model stays finite and unchanged |
| 139 | `loadingASampleAfterAnEmptyOnePaintsAgain` | reconfiguration: loading a sample after the empty one re-runs graph generation and paints |

Test matrix:

| path | how it is covered | result |
|---|---|---|
| normal | `draggingStartMarkerLeftPreservesTheSignedFrameOffset` (8,000,000-frame sample, marker drag) | PASS |
| failure (the bug) | `emptySamplePaintsWithoutAFrameRatio`, `draggingAMarkerOnAnEmptySampleKeepsTheModelFinite` | RED without the fix, PASS with it |
| reconfiguration | `loadingASampleAfterAnEmptyOnePaintsAgain` | PASS |
| exhaustion / bounds | no counter, pool or size limit is involved; the guard is `sampled frames > 0` | n/a |
| audio thread | no render-path file is touched; `updateGraph()`/`paintEvent()` run on the GUI thread only | n/a |
| platform | no Qt 6-only API (`QPainter` forward-declared like `include/AccessibleCanvas.h:37`); `SampleThumbnail{}` default ctor is Qt-free | n/a |

The detector for the paint path is the target's own UBSan instrumentation
(`tests/CMakeLists.txt:3646-3655`: `-fsanitize=float-cast-overflow -fno-sanitize-recover`,
`UBSAN_OPTIONS=halt_on_error=1`), the same seam cluster new-p9-571 used in this file. It is not a
timing seam: the NaN is a pure function of a zero-frame sample and the frame ratio, there is no
clock, sleep, thread or ordering involved. The drag test's failure is a plain assertion
(`std::isfinite`), independent of the sanitizer.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-572.r1/logs`.
CTest ran from `build/tests`; every command is unpiped, the exit code was appended to its log.

| # | exact command | exit | log | what it showed |
|---|---|---|---:|---|
| 1 | `cmake --build build --target AudioFileProcessorWaveViewTest -j4` | 0 | `build-1.log` | test with the new cases builds over the unfixed product code |
| 2 | `ctest -R AudioFileProcessorWaveViewTest --output-on-failure` | 8 | `test-1-red.log` | RED: `../../plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:213:33: runtime error: -nan is outside the range of representable values of type 'int'` |
| 3 | `cmake --build build --target AudioFileProcessorWaveViewTest -j4` | 0 | `build-2-green.log` | fix builds |
| 4 | `ctest -R AudioFileProcessorWaveViewTest --output-on-failure` | 0 | `test-2-green.log` | GREEN: 1/1 passed |
| 5 | `cmake --build build --target AudioFileProcessorWaveViewTest -j4` (drag guard temporarily disabled, all other guards kept) | 0 | `build-3-dragprobe.log` | probe |
| 6 | `ctest -R AudioFileProcessorWaveViewTest --output-on-failure` (same probe) | 8 | `test-3-dragprobe.log` | `emptySamplePaintsWithoutAFrameRatio` PASSes, `draggingAMarkerOnAnEmptySampleKeepsTheModelFinite` FAILs on `std::isfinite(loopModel.value())` at test line 133 - the drag guard is load-bearing and separately covered |
| 7 | `git diff -- plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp plugins/AudioFileProcessor/AudioFileProcessorWaveView.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | (`fix.patch`, `git status` showed only the test file modified) | product change reverted, test kept |
| 8 | `cmake --build build --target AudioFileProcessorWaveViewTest -j4` | 0 | `build-4-red-proof.log` | rebuild against the reverted product code |
| 9 | `ctest -R AudioFileProcessorWaveViewTest --output-on-failure` | 8 | `test-4-red-proof.log` | RED again at `AudioFileProcessorWaveView.cpp:213:33`, same NaN message |
| 10 | `git apply .../logs/fix.patch` | 0 | | fix re-applied |
| 11 | `cmake --build build --target AudioFileProcessorWaveViewTest -j4` | 0 | `build-5-green-proof.log` | rebuild |
| 12 | `ctest -R AudioFileProcessorWaveViewTest --output-on-failure` | 0 | `test-5-green-proof.log` | GREEN again, 1/1 passed |
| 13 | `cmake --build build --target zene -j4` | 0 | `build-6-zene.log` | the header change rebuilds the app |
| 14 | `ctest -R AudioFileProcessor --output-on-failure` | 8 | `test-6-family.log` | family run: wave-view test passed; `AudioFileProcessorPlayheadTest` reported **Not Run** - its binary had never been built in this tree |
| 15 | `cmake --build build --target AudioFileProcessorPlayheadTest -j4` | 0 | `build-7-playhead.log` | sibling built |
| 16 | `ctest -R AudioFileProcessor --output-on-failure` | 8 | `test-7-family.log` | sibling then failed on `Plugin not found` (`plugin-scan: 0 file(s)`): `build/plugins/AudioFileProcessor` held no module, because only the app had been built |
| 17 | `cmake --build build --target audiofileprocessor -j4` | 0 | `build-8-module.log` | the module the sibling test loads builds with the fix |
| 18 | `ctest -R AudioFileProcessor --output-on-failure` | 0 | `test-8-family.log` | family green: `AudioFileProcessorWaveViewTest` and `AudioFileProcessorPlayheadTest`, 2/2 passed |

`git diff --check` exited 0 on the four changed files.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped; `gates-1.log`
on the product change, `gates-2-final.log` on the committed tree, 5 changed files - same table, `EXIT=0`):

```
feature-check kads-new-p9-572 (base 3436a808b, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Registration: `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp` and `.h` are inherited files,
so both got a row with a reason in `tests/upstream-modifications.txt` (`:6157`, `:6158`); no new
product file was added, and the test file was already registered in `tests/fork-sources.txt:2740`
and compiled by the existing target.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes:
  `ctest -R AudioFileProcessorWaveViewTest` exited 8 at `test-4-red-proof.log` (NaN to int at
  `AudioFileProcessorWaveView.cpp:213:33`) with the product patch reversed (`git apply -R`, exit 0),
  and exited 0 at `test-5-green-proof.log` after `git apply` (exit 0) and a rebuild. Step 5/6 above
  also shows the drag assertion failing on its own when only its guard is removed.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The test builds a zero-frame
  `Sample` from `SampleBuffer::emptyBuffer()` - a fixed value, no file, no clock - constructs the view,
  and paints it with `view.grab()`. The paint-path failure is UBSan's `float-cast-overflow` check on
  the NaN the frame ratio produces (compile-time instrumentation, `-fno-sanitize-recover`, set by
  `tests/CMakeLists.txt:3646-3655`); the drag-path failure is `std::isfinite` on a model that
  `fittedValue()` never clamps. Both are functions of the sample's frame count only. No sleeps, no
  timers, no threads, no port or socket.
- **The fix is at the cause and complete.** The cause is "a frame ratio with zero frames in the
  denominator", and every such ratio in the class was checked: `paintEvent` (divide by `range()`),
  `updateGraph` (divide by `sampleSize()`), `slideSamplePointByFrames` (divide by `sampleSize()`),
  `knob::getValue` (divide by `sampleSize()`), `slide` (clamped on `sampleSize()`) and the
  constructor's thumbnail (null frame pointer). The count is five guards and one conditional member
  init, all asking the single predicate `hasSampleFrames()`. Non-ratio siblings were checked and left
  alone: `zoom()` divides by `sampleRate()`, which `emptyBuffer()` always gives a real engine rate
  (`src/core/SampleBuffer.cpp:95-99`), and `updateSampleRange()`/`slideSampleByFrames()` already guard
  their own `sampleSize()` use. Callers: `paintEvent` is reached from `AudioFileProcessorView::newWaveView()`
  and `sampleUpdated()`, both unchanged; `updateGraph` from the `update()` slot and the constructor.
  The header declaration and definition of `hasSampleFrames()`/`paintSampleCaption()` landed together
  and every target that includes the header was rebuilt (`zene`, `AudioFileProcessorWaveViewTest`,
  the `audiofileprocessor` module).
- **No collateral damage.** No file format, project loader, undo, command or control surface is
  touched - `git diff --stat` shows four files: the view's `.cpp`/`.h`, its test, and the
  registration list. Old projects with samples take exactly the old path: every new branch is
  `frames <= 0` or `!hasSampleFrames()`, both false for any sample with frames, and the only changed
  normal-path code is the caption block, moved with no edit. The one added condition on a non-empty
  sample is a zero-width visible window (`startFrame == endFrame`), which previously computed the same
  NaN-to-int conversion - undefined behaviour, no visible marker - so the guard cannot reject a
  caller that legitimately has a range: it only stops the undefined conversion. Nothing was added to
  the ControlCommandsSnapshot.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED runs
  above show the division at `AudioFileProcessorWaveView.cpp:213` on this branch before the change.

## Other findings

- `src/gui/SampleThumbnail.cpp:116-119`: `visualize()` guards `sampleRange <= 0.0f || sampleRange > 1.0f`,
  but `NaN` fails both comparisons, so any caller that passes a NaN ratio (not just this view) still
  reaches `static_cast<int>(sampleRect.width() / sampleRange)`. Not fixed here - it is a shared
  component with three other callers and its own tests - but the guard does not do what it reads as.
- `src/gui/SampleThumbnail.cpp:97`: `m_buffer->data()->data()` calls a member function on the null
  frame pointer an empty buffer returns. The wave view no longer reaches it (`:92`); the constructor
  itself still does for any other caller that builds a thumbnail from an empty sample.
- `AudioFileProcessorWaveView::slide()` still clamps with `startFrame() + 1` against `sampleSize()`,
  which inverts for a one-frame sample whose start point is its own end (`std::clamp` requires
  `lo <= hi`). Unreachable with zero frames now, but reachable with one frame; left as found.
