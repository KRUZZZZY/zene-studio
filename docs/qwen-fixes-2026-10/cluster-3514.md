ALREADY-FIXED

# Cluster 3514 - the sample editor cannot address frames beyond `INT_MAX`

## What the finding says, and what the code does now

The finding reports that the source frame count is narrowed from `size_t` (`include/Sample.h:86`
returns `size_t`) to `int`, and that a source longer than `INT_MAX` frames would make the count
negative or truncated, disabling or misplacing the selection. Its stated remedy is "use a wide
frame type for the count and selection endpoints, **or reject unsupported source sizes**".

The second remedy is in place on this branch, at the single point where the waveform view takes a
frame count. It landed before this lane was cut, in `4788cbc634` "Fix long sample frame counts
(cluster new-p10-355)" (`git merge-base --is-ancestor 4788cbc634 HEAD` -> YES), and it survives in
the files I read at HEAD:

- `include/SampleEditorDialog.h:65-69` - `sampleeditor::detail::representableFrameCount(std::size_t)`
  is the checked conversion; line 67 returns `std::nullopt` when the size exceeds `INT_MAX`.
- `src/gui/SampleSelectionView.cpp:61-63` - `setClip` is the *only* product caller: the view's frame
  count comes from that helper, never from a bare `static_cast<int>(sampleSize())`.
- `src/gui/SampleSelectionView.cpp:73-74` - an unrepresentable size sets `m_unsupportedFrameCount`
  and suppresses the thumbnail, so nothing is drawn from a truncated count.
- `include/SampleEditorDialog.h:82` - `hasUnsupportedFrameCount()` exposes it to the dialog.
- `src/gui/SampleEditorDialog.cpp:137-140` - the dialog reports "This sample is too long for the
  sample editor; its range cannot be selected or edited."; line 314 says the same in the range text.
- `tests/src/gui/SampleEditorDialogTest.cpp:548-555` - the regression test asserts the boundary from
  both sides: `INT_MAX` frames convert, `INT_MAX + 1` does not.

The earlier SKIPPED-SCOPE attempt quoted `src/gui/SampleSelectionView.cpp:53` doing
`static_cast<int>(clip->sample().sampleSize())`; that line no longer exists (line 53 is inside the
constructor's mark lambda today), and the narrowing it named is the call at line 62 that the helper
now checks.

## Why no product change in this lane

The reported behaviour is closed: a source of more than `INT_MAX` frames can no longer truncate the
frame count, the selection is disabled *and explained* instead of misplaced, and the only remaining
`int` endpoints are reached only for counts that fit `int`. Nothing else in the reported surface is
still narrowing, so a second fix here would be a change to working code.

The two other `int` narrowings of a *sample* count I found in the GUI are different behaviours on
different entry points; they are listed under "Other findings" rather than fixed here.

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3514`;
logs in `/home/kruzzzzy/.config/kads/zene/state/runs/3514.r1/logs`. Build and gate commands ran at
the worktree root, `ctest` ran from `build/tests`.

| # | Command | Exit | Result / log |
|---|---|---:|---|
| 1 | `cmake --build build --target zene SampleEditorDialogTest -j4 > .../logs/build-1.log 2>&1` | 0 | baseline build, `build-1.log` |
| 2 | `ctest -R SampleEditorDialogTest --output-on-failure > .../logs/test-1.log 2>&1` | 0 | 1/1 CTest passed, `test-1.log` |
| 3 | edit the guard out, then `git diff -- include/SampleEditorDialog.h > .../logs/guard-removal.patch` | 0 | `guard-removal.patch` (removes line 67) |
| 4 | `git apply -R .../logs/guard-removal.patch` | 0 | tree clean again before the red run |
| 5 | `git apply .../logs/guard-removal.patch` | 0 | guard removed - the product change reverted |
| 6 | `cmake --build build --target zene SampleEditorDialogTest -j4 > .../logs/build-2.log 2>&1` | 0 | `build-2.log` |
| 7 | `ctest -R SampleEditorDialogTest --output-on-failure > .../logs/test-2.log 2>&1` | **8** | **RED**: `FAIL! : SampleEditorDialogTest::sampleFrameCountsBeyondIntAreRejected() '!sampleeditor::detail::representableFrameCount(maxFrames + 1).has_value()' returned FALSE.` at `SampleEditorDialogTest.cpp(554)`; `Totals: 30 passed, 1 failed, 0 skipped`; `0% tests passed, 1 tests failed out of 1`; `test-2.log` |
| 8 | `git apply -R .../logs/guard-removal.patch` | 0 | guard restored (`git status --porcelain` empty) |
| 9 | `cmake --build build --target zene SampleEditorDialogTest -j4 > .../logs/build-3.log 2>&1` | 0 | `build-3.log` |
| 10 | `ctest -R SampleEditorDialogTest --output-on-failure > .../logs/test-3.log 2>&1` | **0** | **GREEN**: `1/1 Test #493: SampleEditorDialogTest ... Passed`, `100% tests passed out of 1`; `test-3.log` |
| 11 | `FEATURE_CHECK_LOG_DIR=.../logs python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1` | 0 | all gates PASS before the commit (0 changed files), `feature-check-1.log` |
| 12 | same command, after the commit, `> .../logs/feature-check-2.log 2>&1` | 0 | all gates PASS with this report as the one changed file, `feature-check-2.log` - table below |

The only difference between runs 7 and 10 is line 67 of `include/SampleEditorDialog.h`: removed
in 5-6, restored in 8-9, same test binary target and same test file. That is the RED/GREEN proof
for the guard that closes this finding, run in the same shape procedure step 4b asks for (reverse
the product hunk, rebuild, run; restore, rebuild, run).

Gate table (`feature-check-2.log`, run on the commit that holds this report; `feature-check-1.log`
ran the same command before the commit with 0 changed files and the same result):

```
feature-check kads-3514 (base 8e48d6bd3, 1 changed files; logs in .../3514.r1/logs)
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

## Test matrix

| Path | What it must do | Where it is covered |
|---|---|---|
| normal | a 44,100-frame source gives `frames() == 44100` and a usable selection | `SampleEditorDialogTest::typedValuesSetTheRange`, `theWaveformZoomsAndItsEdgesDrag` - pass in run 10 |
| boundary | exactly `INT_MAX` frames still converts to a frame count | `SampleEditorDialogTest.cpp:551-553` - pass in run 10 |
| failure | `INT_MAX + 1` frames is refused, not truncated | `SampleEditorDialogTest.cpp:554` - fails in run 7 without the guard, passes in run 10 |
| exhaustion | an unrepresentable source has no editable range and no thumbnail | `SampleSelectionView.cpp:73-74`, `SampleEditorDialog.cpp:137-140`; the edit buttons are enabled only when `to > from` (`SampleEditorDialog.cpp` `syncFields`) |
| reconfiguration | a new clip or a new length resets the selection and zoom | `SampleSelectionView.cpp:66-70`, unchanged; `SampleEditorDialogTest` passes in run 10 |
| audio thread | nothing added that allocates, locks, waits or logs | no product line changed in this lane; the whole path is GUI code |
| platforms | builds where the header is used | `<cstddef>`, `<limits>`, `<optional>` only; no platform-specific code |

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
The product change for this finding is the pre-existing guard at `include/SampleEditorDialog.h:67`
(commit `4788cbc634`), not a line this lane wrote: the verdict is ALREADY-FIXED and
`git diff 8e48d6bd3..HEAD -- src/ include/ plugins/` is empty. Reverting exactly that hunk
(`guard-removal.patch`, commands 5-7) makes `SampleEditorDialogTest` exit 8 with
`sampleFrameCountsBeyondIntAreRejected` failing at line 554; restoring it (commands 8-10) makes the
same command exit 0 with 1/1 CTest passed.

**The test is deterministic: no wall-clock timing, sleeps or races.**
`sampleFrameCountsBeyondIntAreRejected` calls the pure conversion with two injected sizes,
`static_cast<std::size_t>(std::numeric_limits<int>::max())` and that value plus one. No sample is
allocated (a real source past `INT_MAX` frames is about 17 GB), no clock, thread, event loop or GUI
state is involved, so the result cannot vary between runs.

**The fix is at the cause and complete: every caller and sibling was checked.**
`representableFrameCount` has one product caller (`src/gui/SampleSelectionView.cpp:62`, the view's
only ingestion of `sampleSize()`); the header's own declaration is at line 65 and the remaining
matches are the test at `SampleEditorDialogTest.cpp:551,554` and an unrelated `TimePos` case in
`MidiLearnTest.cpp:214`. Inside the view, every frame value that reaches `int` - `m_frames`, the
selection, `viewFrom`/`viewSpan`, hit-testing and painting - is bounded by that count, so it is
representable by construction. The dialog's two readers of the count (`rangeText`, `describe`) and
the thumbnail construction are guarded (`SampleEditorDialog.cpp:314`, `SampleSelectionView.cpp:74`).
The core `static_cast<f_cnt_t>(sampleSize())` casts (`ControlCommandsSampleEdit.cpp:96`,
`ControlCommandsSampleTools.cpp:87`, `ControlCommandsSampleStereo.cpp:212`) are *not* narrowing:
`include/LmmsTypes.h:43` is `using f_cnt_t = std::uint64_t;`.

**No collateral damage.**
The guard accepts `INT_MAX` itself (asserted at `SampleEditorDialogTest.cpp:553`) and refuses only
`INT_MAX + 1`, so no caller that legitimately fits `int` loses anything. No project, clip or file
format changed, no command was added or reclassified, and no undo step was touched; the fix that
landed earlier was a refusal path that adds neither. Old projects load and render as before: with
the guard in place the view behaves exactly as it did for every representable source.

**ALREADY-FIXED: the code and contract that show it.**
`include/SampleEditorDialog.h:65-69` (checked conversion, refusal at line 67) used by
`src/gui/SampleSelectionView.cpp:61-63` and reported by `src/gui/SampleEditorDialog.cpp:137-140`
and `:314`, with the regression test at `tests/src/gui/SampleEditorDialogTest.cpp:548-555`;
introduced by `4788cbc634` on this branch and recorded in
`docs/qwen-fixes-2026-10/cluster-new-p10-355.md`. The finding's own remedy allows rejecting
unsupported source sizes, which is what this does instead of widening every endpoint.

## Prevention

The cause was an unguarded `size_t`-to-`int` conversion at a GUI boundary. The narrow prevention is
already the helper: any future GUI reader of `Sample::sampleSize()` can call
`sampleeditor::detail::representableFrameCount` instead of casting, and the boundary test keeps the
limit honest from both sides. No new static rule is proposed: the two remaining narrowings below are
in different behaviours and one of them is limited by a command's `int` arguments, so a blanket ban
would block legitimate code. Proposed follow-up, narrowly scoped and not done here: make
`src/gui/shell/ShellCommandMenus.cpp:214` and `src/gui/editors/AutomationEditor.cpp:1215` use a
64-bit-safe check (the first gates `sample.split_stereo`, whose command already counts in
`f_cnt_t`).

## Other findings

- `src/gui/shell/ShellCommandMenus.cpp:214` - `const auto frames = static_cast<int>(sample->sample().sampleSize());`
  truncates for a source past `INT_MAX`, so `stereo` is false and the clip menu disables both
  "Convert to Mono" (which sends `to: frames`) and "Split Stereo to Two Mono Files...".
  "Convert to Mono" cannot be expressed past `INT_MAX` because `sample.edit_range` takes `from`/`to`
  as `int`; `sample.split_stereo` counts in `f_cnt_t` (`ControlCommandsSampleStereo.cpp:212`) and
  could work. Different entry point and different behaviour from this finding - left alone.
- `src/gui/editors/AutomationEditor.cpp:1215` - `int sampleFrames = m_ghostSample->sample().sampleSize();`
  truncates the automation editor's ghost-sample preview for the same reason. Not the sample
  editor, not fixed here.
- Both are listed for a separate unit; neither affects the sample editor's selection, which is what
  cluster 3514 reports.
