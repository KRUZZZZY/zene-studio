FALSE-POSITIVE

# Cluster new-p22-71: `sample.crop`'s `discarded` count cannot underflow

## The finding

`src/core/ControlCommandsSampleTools.cpp:98` answers

```cpp
{"discarded", static_cast<double>(size - (window.sourceOut - window.sourceIn))}
```

with `size` the source's frame count (`:87`). The finding claims a "malformed/clamped window"
(the scenario: "a project with an out-of-range SampleWindow is cropped") can make that
subtraction wrap, and asks for the window to be clamped before the count.

## Why it is not reachable

`f_cnt_t` is an unsigned 64-bit count (`include/LmmsTypes.h:43`), so the wrap needs
`sourceOut - sourceIn > size`. The model cannot hold such a window: **`0 <= sourceIn < sourceOut
<= bufferFrames` is the clip's invariant, and every writer of the window clamps into it.**

| writer | code | what it guarantees |
| --- | --- | --- |
| `SampleClip::setSampleWindow` | `src/core/SampleClip.cpp:878-887` | `SampleWindow::clamped(in, out, bufferFrames)`, and an empty result is *rejected* (the window is left alone), so `sourceIn < sourceOut <= size` |
| `SampleClip::replaceSample` | `src/core/SampleClip.cpp:484-486` | clamps against the **new** buffer, falling back to `full(frames)` when the clamp is empty |
| `SampleClip::resetWindowToFullBuffer` | `src/core/SampleClip.cpp:911-914` | `full(size)`, i.e. `sourceOut - sourceIn == size` |
| `SampleClip::installWindow` | `src/core/SampleClip.cpp:919-921` | private; those three are its only callers, so no path assigns `m_window` unclamped |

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
which runs `SampleClip::loadSettings` (`include/SampleClip.h:80`), so a checkpoint cannot install a
window either. No product code assigns a `Sample` over `SampleClip::sample()` (`sample() =` finds
no caller in `src/`), and `Sample` has no buffer setter at all (`include/Sample.h:105-147`), so the
buffer cannot shrink under an installed window either.

So `sourceOut - sourceIn <= size`, and `size - (sourceOut - sourceIn)` is always in `[0, size]`.
The finding's premise — that an out-of-range `SampleWindow` can exist — is what fails, not the
arithmetic's intent: the clamp the finding asks for is already applied one layer down, at the
writer, where it also protects the copy at `src/core/ControlCommandsSampleTools.cpp:72`
(`std::vector<SampleFrame> frames(data + from, data + to)`), which would read outside the buffer
for the same malformed window.

## The siblings, checked (procedure step 3)

| sibling | code | verdict |
| --- | --- | --- |
| `sample.edit_range` (the other crop) | `src/core/ControlCommandsSampleRange.cpp:206-218`, `:231`, `:130` | clamps `from`/`to` into the source before use, copies `[data, data + size)`, and `windowAfter` clamps with `SampleWindow::clamped` |
| `clip.trim` / `clip.split` frame-exact | `src/core/SampleFrameEdits.cpp:181-183`, `:241` | `frameAtTimeline` clamps to `[0, size]`; `trimTailToFrame` clamps to `sampleSize()`; `applyHead`/`applyTail` write through `replaceSample`, which clamps |
| `clip.process`, the `sample.edit_range` bakes, AAF import | `ControlCommandsClipProcess.cpp:152`, `ControlCommandsSampleRange.cpp:85`, `AafImportBuild.cpp:100` | all hand their window to `replaceSample`, which clamps |
| `sample.make_unique` (same file) | `src/core/ControlCommandsSampleTools.cpp:104-112` | keeps the current window over the *same* buffer, so the size it was clamped to is unchanged |

## What was added instead of a fix

No product code changed. The regression test is a new file,
`tests/src/core/ControlSampleCropWindowTest.cpp` (registered in `LMMS_TESTS` by
`tests/CMakeLists.txt`, listed in `tests/fork-sources.txt` and `tests/all-sources.txt`, and the
registration is recorded in `tests/upstream-modifications.txt`). It drives the product's own
save/load path (`saveSettings()` → `loadSettings()`), which is the path a project file takes:

- `cropCannotReportMoreFramesThanTheSourceHolds` — a clip element written by `saveSettings()` with
  `srcin = size/2` and `srcout = size*4` loads as `{size/2, size}`; `sample.crop` then answers
  `frames = size/2`, `discarded = size - frames`, `discarded >= 0`, and the source really is that
  long. Without the writer clamp the window would be `{size/2, 4*size}` and the reply's count would
  be the wrapped ~1.8e19, which is the defect the finding describes.
- `aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed` — `srcin = size*3`, `srcout = size*4`
  clamps to an *empty* window, which `setSampleWindow` rejects (invariant I4), so the clip still
  plays its whole source and `sample.crop` refuses with the typed "nothing to crop".

Negative control (proves the slots have teeth): replacing the clamp at
`src/core/SampleClip.cpp:879` with `SampleWindow(window.sourceIn, window.sourceOut)` makes **both**
slots FAIL (`test-7-negative-control.log`, `Loc: [ControlSampleCropWindowTest.cpp(136)]` and
`(163)`, ctest exit 8); restoring the file and rebuilding makes them PASS (exit 0). The patch is
kept at `logs/negative-control-writer-clamp.patch`, and `git diff -- src/core/SampleClip.cpp` is
empty afterwards.

The slots first went into `tests/src/core/ControlSampleOperatorTest.cpp` (the area's existing
proof, 478 → 556 code lines); the file-length gate then rejected that file as over 500 lines
(`submit-check-1.log`: `FAIL gates - new file over 500 lines: ...ControlSampleOperatorTest.cpp
(556)`), so they moved to the dedicated file above and that file is back to its base content.
Those earlier runs are kept as `build-1..4`, `test-1..5` for the record.

## Commands and exit codes (from the worktree unless stated; logs in `logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-71.r1/logs/`)

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene -j4 && cmake --build build --target ControlSampleCropWindowTest -j4` (the first build was `--target ControlSampleCropWindowTest` alone, which failed because the new target needed a reconfigure: `No rule to make target`, exit 2, `build-5-newfile.log`) | 0 | `build-6-newfile.log` |
| 2 | `cd build/tests && ctest -R "^ControlSampleCropWindowTest$" --output-on-failure` | 0 (1/1 passed) | `test-6-cropwindow-green.log` |
| 3 | negative control: `git apply logs/negative-control-writer-clamp.patch` (`src/core/SampleClip.cpp:879` unclamped) | 0 | `negative-control-writer-clamp.patch` |
| 4 | `cmake --build build --target ControlSampleCropWindowTest -j4` | 0 | `build-7-negative-control.log` |
| 5 | `cd build/tests && ctest -R "^ControlSampleCropWindowTest$" --output-on-failure` | **8** — both slots FAIL, `Totals: 2 passed, 2 failed` | `test-7-negative-control.log` |
| 6 | `git apply -R logs/negative-control-writer-clamp.patch`; then `git diff -- src/core/SampleClip.cpp \| wc -l` | 0 / `0` | — |
| 7 | `cmake --build build --target ControlSampleCropWindowTest ControlSampleOperatorTest -j4` | 0 | `build-8-restored.log` |
| 8 | `cd build/tests && ctest -R "^ControlSampleCropWindowTest$" --output-on-failure` | 0 (1/1 passed) | `test-8-cropwindow-green-final.log` |
| 9 | `cd build/tests && ctest -R "ControlSample" --output-on-failure` | 0 (5/5 passed) | `test-9-family.log` |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (the new file still untracked) | 1 — `fork-sources` and `all-sources-reproduce` fail: `tests/all-sources.txt` must reproduce from its header recipe, and that recipe is `git ls-files`, so an untracked file cannot be derived | `gates-3.log` |
| 11 | `git add` the new test file and the manifests, then the same `feature_check.py` command | 0, `RESULT: PASS` (8/8) | `gates-4.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-71` | 0 | `submit-check-2.log` |

Earlier, superseded runs: `build-1/test-1..2` (slots in `ControlSampleOperatorTest`, green),
`build-2/test-3` (the same negative control against that file: exit 2), `build-3/test-4..5` (green
again, family 4/4 after building the three missing binaries — the first family run was red only
with `Not Run`/`Unable to find executable`), `build-5` (the missing reconfigure), `gates-1..2`,
`submit-check-0` (baseline: `FAIL`, 4 items) and `submit-check-1` (the file-length FAIL quoted
above).

## Self-check

- **?** *"The regression test FAILS with your product change reverted and PASSES with it (exit
  codes)."* — There is no product change (the verdict is FALSE-POSITIVE), so the control is the
  guarantee the arithmetic rests on: neutering the writer clamp at
  `src/core/SampleClip.cpp:879` makes both slots fail — command 5 exits **8** with `FAIL! ...
  cropCannotReportMoreFramesThanTheSourceHolds ... Loc: [ControlSampleCropWindowTest.cpp(136)]` and
  `FAIL! ... aWindowStartingPastTheSourceLeavesTheWholeSourcePlayed ... (163)` — and with the file
  restored and rebuilt the same command exits **0** (commands 7 and 8). `git diff --
  src/core/SampleClip.cpp | wc -l` is `0` after the revert (command 6), and `git status` lists only
  the test file, the two scope lists, `tests/CMakeLists.txt`, `tests/upstream-modifications.txt` and
  this report.
- **?** *"The test is deterministic: no wall-clock timing, sleeps or races."* — Both slots are
  single-threaded QtTest functions: one `sample.generate` call, a `saveSettings()`/`loadSettings()`
  round trip whose only injected values are the integer attributes `srcin`/`srcout` derived from the
  source's frame count, then `sample.crop`. No timers, no `QTest::qWait`, no threads, no files, no
  transport, no plugin directory set.
- **?** *"The fix is at the cause and complete."* — There is no fix. The cause the finding names (an
  out-of-range window reaching the arithmetic) is prevented at the one writer of the value,
  `src/core/SampleClip.cpp:878-887`; the table above names every writer, the load and restore paths,
  and every sibling command that authors a window, all of which clamp or route through
  `replaceSample`.
- **?** *"No collateral damage."* — No production file changed (`git diff 697aa92bb -- src/ include/`
  is empty; the only non-test product change ever made in this session was the negative-control
  clamp, reverted in command 6), so nothing loads, renders or undoes differently. No control command
  or snapshot row was added, nothing new runs on the audio thread, and no limit was introduced. The
  `ControlSample*` family passes 5/5 (command 9), including the untouched
  `ControlSampleOperatorTest`.
- **?** *"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."* — `include/SampleWindow.h:58-69` (the one place the well-formedness rule
  is expressed), `src/core/SampleClip.cpp:878-887` (`setSampleWindow` clamps and rejects an empty
  result), `:484-486` (`replaceSample` clamps against the new buffer), `:911-914`
  (`resetWindowToFullBuffer`), `:1147-1158` (a project's `srcin`/`srcout` go through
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
  `f_cnt_t` unsigned that is harmless today, and every caller passes a frame derived from a clamped
  or non-negative value, so no change was made.
- A `ctest -R` family run reports tests whose binaries were never built in this tree as `Not Run`
  (not as a failure), so a red family needs `build/tests` populated first (see `test-4-family.log`).
