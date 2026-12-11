FIXED

# Cluster gui-1211-session-opening-a-clip-in-the-piano-roll-3aa183147ae4 — "Deferred note fit is not retried after the canvas resizes"

## Verdict and evidence

REAL, fixed. Verified in this tree before editing:

- `src/gui/noteeditor/NoteEditor.cpp:229-230` — `setClip` arms the deferred fit (`m_pendingFit = clip != nullptr;`) and calls `fitIfPending()`.
- `src/gui/noteeditor/NoteEditor.cpp:473-479` — `fitIfPending()` bails out while the canvas is under 60 px in either dimension, leaving `m_pendingFit` set.
- `src/gui/noteeditor/NoteEditor.cpp:466-471` — the only resize-time retry was the parent `NoteEditor::resizeEvent`, which runs before layout has necessarily given `m_canvas` its final size.
- `src/gui/noteeditor/NoteCanvas.cpp:278-281` (before the fix) — `NoteCanvas::resizeEvent` only did `m_state.grid.setViewport(width(), height());`; it never retried the pending fit, so a canvas sized by layout afterwards kept the default scroll position (the sweep saw rows around C8–C10 with the notes off-screen).

Fix (smallest at the cause):

- `src/gui/noteeditor/NoteCanvas.cpp:278-287` — after `setViewport`, the canvas now calls `m_editor->fitIfPending()`. This is a no-op when no fit is pending or the canvas is still under the 60 px floor, and `fitIfPending` clears `m_pendingFit` before `zoomToFit()` (`NoteEditor.cpp:476`), so re-entrant resize events cannot refit twice.
- `include/NoteEditor.h:258-261` — `friend class NoteCanvas;` gives the canvas its access path to the private `fitIfPending()`; no new public API and no control command.

Siblings checked and kept consistent:

- `NoteEditor::setZoom` (`NoteEditor.cpp:376-381`) clears `m_pendingFit` — an explicit zoom still wins; pinned by the new `explicitZoomWinsOverTheDeferredFitOnACanvasResize` test.
- `NoteEditorToolbar.cpp:500` (`zoomToSelection` clears `m_pendingFit`) and `ControlCommandsNoteEditor.cpp` applyZoom precedence (setZoom / explicit zoomToFit / zoom_to_selection) are untouched: none of them sets `m_pendingFit`, so the canvas retry cannot resurrect a cancelled fit.
- The immediate-fit path in `setClip` (canvas already sized) is unchanged and still covered by `openingClipsFitsTheirPitchRangeAndZoom`.
- `m_editor` is dereferenced unconditionally in the `NoteCanvas` constructor (`NoteCanvas.cpp:105-109`), so the new call needs no null branch. GUI-thread view state only: no audio-thread, undo, or saved-project involvement; nothing allocated, locked or logged on the render path (this is a resize handler).

## Regression tests (`tests/src/gui/NoteEditorTest.cpp`)

- `deferredFitRunsWhenTheCanvasGetsAUsableSize` (line 765): shows the editor, shrinks the canvas under the 60 px floor, opens a narrow-range clip (keys 60 and 64), then resizes the canvas to 1000x500 with the editor's size unchanged and pumps the posted resize events; asserts `describe()` top/bottom keys bracket the used pitches with the fitted taller rows. Deterministic: no sleeps or clocks; `qWaitForWindowExposed` + `processEvents()` only deliver posted Qt events. (A hidden widget receives no resize event until shown — measured in `debug-run.log` this session — which is why the editor is shown first, as in `init()` at lines 184-187.)
- `explicitZoomWinsOverTheDeferredFitOnACanvasResize` (line 796): same setup, but `setZoom(2.5)` cancels the pending fit first; the canvas resize must leave zoom at 2.5.

## Commands run (logs in `~/.config/kads/zene/state/runs/gui-1211-session-opening-a-clip-in-the-piano-roll-3aa183147ae4.r1/logs/`)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target NoteEditorTest -j4 > build-1.log` | 0 |
| RED test | `ctest -R NoteEditorTest --output-on-failure > test-red-1.log` (in `build/tests`) | 8 — `deferredFit...` FAIL `'top >= 64 && bottom <= 60'` |
| GREEN build | `cmake --build build --target NoteEditorTest zene -j4 > build-2.log` | 0 |
| GREEN test | `ctest -R NoteEditorTest --output-on-failure > test-green-1.log` | 8 — first test version: resize events are posted, hidden widget not delivered (diagnosed, see below) |
| GREEN build (shown-editor test) | `cmake --build build --target NoteEditorTest -j4 > build-5.log` | 0 |
| GREEN test | `ctest -R NoteEditorTest --output-on-failure > test-green-3.log` | 0 (100 %) |
| 4b revert | `git diff -- include/NoteEditor.h src/gui/noteeditor/NoteCanvas.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target NoteEditorTest -j4 > build-red-proof.log` | 0 |
| 4b RED test | `ctest -R NoteEditorTest --output-on-failure > test-4b-red.log` | 8 — `deferredFit...` FAIL again without the product change |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target NoteEditorTest zene -j4 > build-7.log` | 0 |
| 4b GREEN test | `ctest -R NoteEditorTest --output-on-failure > test-4b-green.log` | 0 |
| Final build/test (committed content) | `cmake --build build --target NoteEditorTest zene -j4 > build-final.log`; `ctest -R NoteEditorTest --output-on-failure > test-final.log` | 0 / 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` | 0 — all 8 rows PASS |

One build attempt (`build-4.log`) was killed by my own 45-minute shell timeout while waiting in the shared build queue (empty log); the rerun (`build-5.log`) exited 0. Not a build failure.

## GUI harness screenshot

A live-app control-socket drive was attempted first (`gui-probe-1.log`, `gui-probe-2.log`, `app-probe1.log`): the control socket requires an absolute path of at most 107 bytes (`the control socket path is too long (133 bytes...)` / `must be absolute`), and every writable root in this sandbox (worktree, log folder, `$TMPDIR`) is longer than that, so no live instance could be driven. The screenshot was therefore taken with the repo's in-test capture pattern (`tests/src/gui/ChannelPickDialogTest.cpp:93-110`: `window.screenshot` when it can name the window, else the widget's `grab()`): a temporary driver function drove the exact deferred-fit scenario (canvas 10x10 at `setClip`, then canvas resize to 1000x500) and captured the editor. `window.screenshot` refused in the test process (`requires an interface: this instance has no main window`, `gui-harness-1.log`), so the `grab()` fallback produced the PNG; the driver was removed before commit (final diff contains only the two regression tests).

- Command: `./NoteEditorTest captureDeferredFitForReview > gui-harness-1.log` (in `build/tests`), EXIT=0.
- Artifact: `deferred-fit.png` (sha256 44b18987ef920d1384ecfb7776b2a3aa9a60094672e20b564e42e65575dd8b2a) — piano roll after the canvas resize: both notes visible in the fitted pitch range (rows labelled C5/E5 in the editor's convention), clip length filling the width.

## Self-check

- **RED/GREEN proven (procedure 4b):** with the product patch reverse-applied, `test-4b-red.log` EXIT=8 with `deferredFitRunsWhenTheCanvasGetsAUsableSize` failing on `'top >= 64 && bottom <= 60'`; with it restored, `test-4b-green.log` and `test-final.log` EXIT=0. Both `git apply` calls exited 0.
- **Deterministic:** the tests use a shown window, `qWaitForWindowExposed` and `processEvents()` to deliver posted resize events — no sleeps, wall-clock bounds or races. Preconditions (canvas under 60 px at open, at least 60 px after resize) are asserted inside the tests.
- **Fix at the cause, complete:** the retry now lives in `NoteCanvas::resizeEvent`, the event that actually learns the canvas got its usable size; the parent's retry in `NoteEditor::resizeEvent` is unchanged. No other caller sets `m_pendingFit` (`setClip` arms it; `setZoom`/`zoomToSelection` clear it), and `fitIfPending`'s clear-before-`zoomToFit` bounds re-entrancy.
- **No collateral damage:** no saved data, project format, limits, commands or audio-thread code touched. `NoteEditorTest` family passes in full; `zene` rebuilt (header changed) with EXIT=0.
- **Registration/gates:** no new product files; `include/NoteEditor.h`, `src/gui/noteeditor/NoteCanvas.cpp` and `tests/src/gui/NoteEditorTest.cpp` are already registered (fork-sources gate PASS). `feature_check.py` EXIT=0, all 8 rows PASS (`gates-1.log`); no new function exceeds CCN 10 and no new file-length item.
- **GUI harness:** see the screenshot section above — driven interaction (deferred fit on canvas resize), resulting fitted state captured, driver command and EXIT=0 recorded, PNG sha256 recorded.

## Other findings

- `NoteEditorTest::theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview` failed once in the 4b RED full-family run (`test-4b-red.log`) and passed standalone twice immediately after (`flaky-check-1.log`, `flaky-check-2.log`, EXIT=0 each) and in the GREEN family runs. It looks like a pre-existing paint-capture flake under machine load; not touched here.
