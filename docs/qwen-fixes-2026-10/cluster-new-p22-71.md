FALSE-POSITIVE

# Cluster new-p22-71: `sample.crop`'s `discarded` count cannot underflow

## The finding

`src/core/ControlCommandsSampleTools.cpp:98` answers

```cpp
{"discarded", static_cast<double>(size - (window.sourceOut - window.sourceIn))}
```

with `size` the source's frame count (`:87`). The finding claims a "malformed/clamped window"
(the scenario: "a project with an out-of-range SampleWindow is cropped") can make that
subtraction wrap.

## Why it is not reachable

`f_cnt_t` is an unsigned 64-bit count (`include/LmmsTypes.h:43`), so the wrap needs
`sourceOut - sourceIn > size`. The model cannot hold such a window: **`0 <= sourceIn < sourceOut
<= bufferFrames` is the clip's invariant, and every writer of the window clamps into it.**

| writer | code | what it guarantees |
| --- | --- | --- |
| `SampleClip::setSampleWindow` | `src/core/SampleClip.cpp:878-887` | `SampleWindow::clamped(in, out, bufferFrames)`, and an empty result is *rejected* (the window is left alone), so `sourceIn < sourceOut <= size` |
| `SampleClip::replaceSample` | `src/core/SampleClip.cpp:484-486` | clamps against the **new** buffer, falling back to `full(frames)` when the clamp is empty |
| `SampleClip::resetWindowToFullBuffer` | `src/core/SampleClip.cpp:911-914` | `full(size)`, i.e. `sourceOut - sourceIn == size` |
| `SampleClip::installWindow` | `src/core/SampleClip.cpp:919-921` | private; those three are its only callers (grep `installWindow`, `m_window` over `src/`), so no path assigns `m_window` unclamped |

`SampleWindow::clamped` is the one place the rule lives (`include/SampleWindow.h:58-69`: "this is
the one place the well-formedness rule is expressed"), `empty()` is `sourceOut <= sourceIn`
(`:76`), and the type's own `length()` documents the same reasoning (`:71-73`).

The only path a *project file* has into the window is the deserialiser, and it goes through the
clamping writer:

```cpp
// src/core/SampleClip.cpp:1147-1158
if (_this.hasAttribute("srcin") || _this.hasAttribute("srcout"))
{
    ...
    setSampleWindow({ _this.attribute("srcin", "0").toULongLong(), srcOut.isEmpty() ? ... : srcOut.toULongLong() });
```

Undo/restore is the same path: `Clip::restoreState` calls `JournallingObject::restoreState`,
which runs `SampleClip::loadSettings` (declared at `include/SampleClip.h:80`), so a checkpoint
cannot install a window either. No product code assigns a `Sample` over `SampleClip::sample()`
(grep `sample() =` finds none in `src/`), so the buffer cannot shrink under an installed window
either — `Sample` has no buffer setter at all (`include/Sample.h:105-147`).

So `sourceOut - sourceIn <= size`, and `size - (sourceOut - sourceIn)` is always in `[0, size]`.
The finding's premise — that an out-of-range `SampleWindow` can exist — is what fails, not the
arithmetic's intent: the clamp the finding asks for is already applied one layer down, at the
writer, where it also protects the copy at `src/core/ControlCommandsSampleTools.cpp:72`
(`std::vector<SampleFrame> frames(data + from, data + to)`), which would read outside the buffer
for the same malformed window.

## The siblings, checked (procedure step 3)

| sibling | code | verdict |
| --- | --- | --- |
| `sample.edit_range` (the other crop) | `src/core/ControlCommandsSampleRange.cpp:206-218` | clamps `from`/`to` into the source before use, copies `[data, data + size)` at `:231`, and `windowAfter` clamps with `SampleWindow::clamped` (`:130`) |
| `clip.trim` / `clip.split` frame-exact | `src/core/SampleFrameEdits.cpp:181-183`, `:241` | `frameAtTimeline` clamps to `[0, size]`; `trimTailToFrame` clamps to `sampleSize()`; `applyHead`/`applyTail` write through `replaceSample`, which clamps |
| `clip.process`, `sample.edit_range` bakes, AAF import | `ControlCommandsClipProcess.cpp:152`, `ControlCommandsSampleRange.cpp:85`, `AafImportBuild.cpp:100` | all hand their window to `replaceSample`, which clamps |
| `sample.make_unique` (same file) | `src/core/ControlCommandsSampleTools.cpp:104-112` | keeps the current window over the *same* buffer, so the size it was clamped to is unchanged |

## What was added instead of a fix

No product code changed (the tree holds only the test file). Two slots in the area's existing
proof, `tests/src/core/ControlSampleOperatorTest.cpp`, pin the invariant the arithmetic rests on,
through the product's own save/load path (`saveSettings` → `loadSettings`):

- `cropCannotReportMoreFramesThanTheSourceHolds` — a clip element written by `saveSettings()` with
  `srcin = size/2` and `srcout = size*4` loads as `{size/2, size}`; `sample.crop` then answers
  `frames = size/2`, `discarded = size - frames`, `discarded >= 0`, and the source really is that
  long. Without the writer clamp the window would be `{size/2, 4*size}` and the reply's count
  would be the wrapped value ~1.8e19, which is the defect the finding describes.
- `aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed` — `srcin = size*3`, `srcout = size*4`
  clamps to an *empty* window, which `setSampleWindow` rejects (invariant I4), so the clip still
  plays its whole source and `sample.crop` refuses with the typed "nothing to crop".

Negative control (proves the slots have teeth): replacing the clamp at
`src/core/SampleClip.cpp:879` with `SampleWindow(window.sourceIn, window.sourceOut)` makes **both**
slots FAIL (exit 2, `test-3-negative-control.log`, lines 689 and 724); restoring the file and
rebuilding makes them PASS (exit 0). The patch is kept at
`logs/negative-control-writer-clamp.patch`, and `git diff -- src/core/SampleClip.cpp` is empty
afterwards (see the command table).

## Commands and exit codes (all run from the worktree unless stated)

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ControlSampleOperatorTest -j4` | 0 | `build-1-test-red.log` |
| 2 | `cd build/tests && ctest -R "^ControlSampleOperatorTest$" --output-on-failure` | 0 (1/1 passed) | `test-1-operator.log` |
| 3 | `./build/tests/ControlSampleOperatorTest cropCannotReportMoreFramesThanTheSourceHolds aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed` | 0 (both PASS) | `test-2-new-slots.log` |
| 4 | negative control: `src/core/SampleClip.cpp:879` neutered, then `git diff -- src/core/SampleClip.cpp > <logs>/negative-control-writer-clamp.patch` | 0 | `negative-control-writer-clamp.patch` |
| 5 | `cmake --build build --target ControlSampleOperatorTest -j4` | 0 | `build-2-negative-control.log` |
| 6 | the step-3 command, repeated | **2** (both slots FAIL) | `test-3-negative-control.log` |
| 7 | `git apply -R <logs>/negative-control-writer-clamp.patch` — then `git diff -- src/core/SampleClip.cpp \| wc -l` | 0 / `0` | — |
| 8 | `cmake --build build --target ControlSampleOperatorTest -j4` | 0 | `build-3-restored.log` |
| 9 | `cmake --build build --target ControlSampleArrayTest ControlSampleBakeGuardTest ControlSampleStereoTest -j4` | 0 | `build-4-family.log` |
| 10 | `cd build/tests && ctest -R "ControlSample" --output-on-failure` (before step 9, three binaries absent) | 8 — `Not Run` for three, `ControlSampleOperatorTest` Passed | `test-4-family.log` |
| 11 | `cd build/tests && ctest -R "ControlSample" --output-on-failure` (after step 9) | 0 (4/4 passed) | `test-5-family.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` | `gates-1.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the report was added) | 0, `RESULT: PASS` | `gates-2.log` |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-71` (baseline, before the work) | 1 | `submit-check-0.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-71` (final) | 0 | `submit-check-1.log` |

Logs live in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-71.r1/logs/`. Step 10 is
recorded because it happened: the first family run was red only because those three test binaries
had never been built in this tree, not because of this change (`Not Run`, "Unable to find
executable"); after building them the same command is green (step 11).

## Self-check

- **?** *"The regression test FAILS with your product change reverted and PASSES with it (exit
  codes)."* — There is no product change: the verdict is FALSE-POSITIVE, so there was nothing to
  revert. The equivalent control is the guarantee the code relies on, and neutering it makes both
  new slots fail: command 6 exits **2** (`test-3-negative-control.log`: `FAIL! ...
  cropCannotReportMoreFramesThanTheSourceHolds ... Loc: [ControlSampleOperatorTest.cpp(689)]`,
  `FAIL! ... aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed ... (724)`), and with the file
  restored and rebuilt the same command exits **0** (`test-2-new-slots.log`, re-confirmed by
  `test-5-family.log`). `git status` after the revert: only
  `M tests/src/core/ControlSampleOperatorTest.cpp`.
- **?** *"The test is deterministic: no wall-clock timing, sleeps or races."* — Both slots are
  single-threaded QtTest functions: they build a `QDomElement` with fixed integer attributes and
  run two registry calls (`ControlRegistry::invoke`). The only inputs are the generated tone's
  frame count `size` (read from the model, and the assertions are written in terms of `size`) and
  the integer attributes derived from it. No timers, no `QTest::qWait`, no threads, no files, no
  engine transport.
- **?** *"The fix is at the cause and complete."* — There is no fix; the cause the finding names
  (an out-of-range window reaching the arithmetic) is prevented at the one writer of the value,
  `src/core/SampleClip.cpp:878-887`, and the table above names every writer, the load path and
  every sibling command that authors a window, all of which clamp or route through
  `replaceSample`.
- **?** *"No collateral damage."* — No production file changed, so nothing loads, renders or
  undoes differently: `git status` before the commit lists only the test file and the report, and
  the four `ControlSample*` ctests pass (command 11). Nothing new was added on the audio thread
  (`sample.crop` is a control command; the tests are not product code), no control command or
  snapshot entry was added, and no limit was introduced.
- **?** *"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."* — `include/SampleWindow.h:58-69` (the one place the well-formedness
  rule is expressed), `src/core/SampleClip.cpp:878-887` (`setSampleWindow` clamps and rejects an
  empty result), `:484-486` (`replaceSample` clamps against the new buffer), `:911-914`
  (`resetWindowToFullBuffer`), `:1147-1158` (the project's `srcin`/`srcout` go through
  `setSampleWindow`), and `include/LmmsTypes.h:43` (`f_cnt_t` is unsigned, so the wrap needs
  `sourceOut - sourceIn > size`, which the clamp rules out).

## Other findings

- `sample.crop` on a **reversed** source keeps the *unmirrored* window: it copies
  `[sourceIn, sourceOut)` (`src/core/ControlCommandsSampleTools.cpp:72`, `:96`) while the audio the
  clip sounds is the mirror of that range (`Sample::render` reverses the whole buffer —
  `include/SampleClip.h:110-121`, `audibleWindow()`), so a crop changes what a reversed clip sounds,
  against the command's own "the clip sounds the same" (`:31-33`). Not touched here: outside this
  finding, and the existing proof asserts the current frames
  (`tests/src/core/ControlSampleOperatorTest.cpp:344-380`).
- `SampleWindow::clamped` clamps `sourceIn` down to `bufferFrames` but has no lower bound; with
  `f_cnt_t` unsigned that is harmless today, and every caller passes a frame derived from a
  clamped or non-negative value, so no change was made.
- The first `ctest -R "ControlSample"` run reported three tests `Not Run` because their binaries had
  never been built in this build tree (step 10); worth knowing when a family run looks red.
