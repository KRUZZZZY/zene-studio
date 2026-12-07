FIXED

new-p9-61: the Sample Editor dialog may outlive the clip it was opened with. Verdict: REAL (in the form that remained after the existing `QPointer` guards).

## Evidence

- `src/gui/ControlCommandsSampleEditor.cpp:70` - `window.sample_editor` opens the editor with a raw `SampleClip*` from `resolveClip`, parented to the main window via `SampleEditorDialog::openFor(clip, window)`. The same entry is used by the clip menus (`SampleEditorDialog::addOpenAction`, `src/gui/SampleEditorDialog.cpp`).
- `include/SampleEditorDialog.h:125,187` and `src/gui/SampleSelectionView.cpp:59-77` - the dialog and its view already hold the clip as `QPointer<SampleClip>`, and the view snapshots a `SampleThumbnail`. So a deleted clip did **not** dangle-crash in most paths: `apply`/`applyMono`/`applySplit` check `m_clip.isNull()` (`src/gui/SampleEditorDialog.cpp:358-410`).
- What was missing, and is the reported bug: nothing observed the clip's destruction (`QObject::destroyed` had no connection at all). The dialog stayed visible over the dead clip's stale frame count and thumbnail (`SampleSelectionView::m_frames`/`m_thumbnail` are only refreshed by `setClip`), `syncFields` kept the range-edit buttons enabled because that enablement depends only on `to > from` (`src/gui/SampleEditorDialog.cpp:310`), and `describe()` reported the stale frames with an empty clip id. The RED test below failed exactly on this: "the sample editor stayed open after its clip was deleted".
- Sibling path with a real dangling dereference: `splitStereoToFiles` (`src/gui/SampleEditorDialog.cpp:405-423` before the fix) passed the raw `clip` into `control::clipIdOf(clip)` after a modal `dialog.exec()`. A clip deleted/project replaced during that nested event loop left `clipIdOf` (`src/core/ControlVocabulary.cpp:153-156`, `clip->id()`) dereferencing freed memory.

## Fix (`src/gui/SampleEditorDialog.cpp`)

- `:139-140` - the constructor now connects the clip's `destroyed` signal (queued, so the `QPointer` members are already cleared when the slot runs, and a modal child is rejected by its own queued handler before this dialog's deferred deletion lands) to `m_view->setClip(nullptr); close();`. Clearing the view first makes the dialog inert even where `WA_DeleteOnClose` is off; closing removes the window. Precedent for closing a view from a model's destruction signal: `TrackView` connects `destroyedTrack()` to `close()` (`src/gui/tracks/TrackView.cpp:161`).
- `:425-431` - `splitStereoToFiles` captures a `QPointer<SampleClip> guarded`, rejects the destination dialog (queued) if the clip dies during `exec()`, returns `false` (nothing ran) if the guard is null afterwards, and uses `guarded.data()` for `clipIdOf`.
- No header change, no new control command, no saved-data or schema change.

## Regression test

- `tests/src/gui/SampleEditorDialogTest.cpp::editorClosesAndClearsWhenItsClipIsDeleted` - opens an editor through `openFor` on a fresh tone clip, sets a range, deletes the clip, pumps already-posted events (`QCoreApplication::processEvents()`, no sleep/timer), then asserts the dialog is closed, `clip()` is null, the view reports 0 frames and the Silence button is disabled. `WA_DeleteOnClose` is switched off in the test only so the cleared object can be inspected; production dialogs keep the attribute set in the constructor (`src/gui/SampleEditorDialog.cpp:113`).
- Registered in `tests/upstream-modifications.txt` (product and test lines, file ends with a newline).

## Commands and exit codes (logs in the run's `logs/` folder)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `cmake --build build --target SampleEditorDialogTest -j4` (RED build, test only) | 0 | `build-1.log` |
| 2 | `./SampleEditorDialogTest editorClosesAndClearsWhenItsClipIsDeleted` (from `build/tests`, before the fix) | 1 | `test-1-red-direct.log` - FAIL `!guarded->isVisible()` "the sample editor stayed open after its clip was deleted" at `SampleEditorDialogTest.cpp(244)` |
| 3 | `cmake --build build --target zene SampleEditorDialogTest -j4` (with fix) | 0 | `build-2.log` |
| 4 | `ctest -R SampleEditorDialogTest --output-on-failure` (from `build/tests`, with fix) | 0 | `test-2-green-ctest.log` - 1/1 passed |
| 5 | `./SampleEditorDialogTest editorClosesAndClearsWhenItsClipIsDeleted` (with fix) | 0 | `test-3-green-direct.log` |
| 6 | `git diff -- src/gui/SampleEditorDialog.cpp > .../logs/fix.patch` then `git apply -R .../fix.patch` (step 4b reversal) | 0, 0 | `fix.patch` |
| 7 | `cmake --build build --target SampleEditorDialogTest -j4` (reverted) | 0 | `build-3-reverted.log` |
| 8 | `./SampleEditorDialogTest editorClosesAndClearsWhenItsClipIsDeleted` (reverted) | 1 | `test-4-reverted-red.log` - same assertion FAIL at `:244` |
| 9 | `git apply .../fix.patch` then `cmake --build build --target zene SampleEditorDialogTest -j4` (restored) | 0, 0 | `build-4-restored.log` |
| 10 | `ctest -R SampleEditorDialogTest --output-on-failure` (restored) | 0 | `test-5-restored-green.log` - 1/1 passed |
| 11 | `cmake --build build --target SampleEditorDocsTest CrossfadeEditorTest -j4`, then `ctest -R "SampleEditor\|CrossfadeEditor" --output-on-failure` | 0, 0 | `build-5-siblings.log`, `test-6-siblings.log` - 3/3 passed |
| 12 | GUI harness: `QT_QPA_PLATFORM=offscreen python3 .../logs/drive-p9-61.py build/zene .../logs` (real `zene` over the control socket: `window.sample_editor` opens the editor, screenshot, `clip.delete`, screenshot again) | 0 | `gui-harness-1.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` - all 8 rows PASS, RESULT: PASS |

## GUI proof

The harness (row 12) drives the changed entry point itself (`window.sample_editor`, then `clip.delete`):

- `logs/1-editor-open.png` (sha256 `58b2885af7d7d71eedaf828319bfdd6c79d525fed2e8182587a451dc3590771c`) - the open Sample Editor: waveform, Start/End/Length `75600 smp`, Zoom and edit buttons (Silence etc.) enabled. I opened this image and checked it shows the editor in that state.
- `logs/2-editor-after-clip-deleted.png` (sha256 `7886fb0d0bd9a13327be786db57fb2826437fa61dc4c9fa364926fe4e0b6415e`) - after `clip.delete`: the main window, the Tone track empty, and no Sample Editor. I opened this image and checked the editor is absent. The driver additionally checks the two captures differ and that reopening the deleted clip is refused; every check held (EXIT=0).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes: reverted `./SampleEditorDialogTest editorClosesAndClearsWhenItsClipIsDeleted` EXIT=1 (`test-4-reverted-red.log`, assertion at `SampleEditorDialogTest.cpp(244)`); restored, the same direct run EXIT=0 (`test-3-green-direct.log`) and the `ctest -R SampleEditorDialogTest` family EXIT=0 1/1 (`test-5-restored-green.log`). The RED run reached the behavioural assertion, not a build failure (row 7 build EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Yes. No timers, sleeps or `qWait`. Clip deletion is synchronous on the GUI thread; the queued `destroyed` slot is delivered by `QCoreApplication::processEvents()` (already-posted events only). The only event-loop pumping is that explicit flush.
- **The fix is at the cause and complete.** The cause was that nothing reacted to clip destruction while the dialog (parented to the main window) outlived it. The constructor now observes `destroyed` and clears+closes (`src/gui/SampleEditorDialog.cpp:139-140`). Every sibling was checked: both `openFor` callers (the `window.sample_editor` command at `ControlCommandsSampleEditor.cpp:70` and the clip-menu action) construct through the same constructor; `apply`/`applyMono`/`applySplit` already guard on `m_clip.isNull()` and now also benefit from the cleared view; the one remaining raw-pointer-after-a-modal-loop path, `splitStereoToFiles`, is guarded and rejects its dialog on clip death (`:425-431`). `addOpenAction`/`addSplitStereoAction` already capture a `QPointer` target. The `CrossfadeEditorDialog` has the same zombie shape but is a different dialog outside this finding; it is noted under Other findings, not changed here.
- **No collateral damage.** No project/save format, schema, limit or journal behaviour changed; a live clip's editor behaves exactly as before (all pre-existing `SampleEditorDialogTest` cases pass, including undo-redraw and the stereo split writing both files). Deleting an unrelated clip does not touch an editor open on another clip (the connection is per-clip). No new control command was added, so the ControlCommandsSnapshot canary does not move.
- **Realtime, undo and commands.** GUI-thread only: no audio-thread code touched, nothing allocated/locked/logged per audio period. No undo step added or altered - deleting a clip remains the user's/clip.delete's single existing undo step; the editor closing is interface state, like opening it. Nothing in `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` changed. (Local TSan does not run on this box; the race reasoning is that the queued slot runs on the GUI thread after the clip's destruction completes, with both `QPointer`s already cleared, and `close()`'s deferred deletion cannot run while the modal destination dialog's stack frame is live because that dialog is rejected by an earlier-queued handler and `applySplit` returns without touching members on the `false` path.)
- **Registration and gates pass.** `tests/upstream-modifications.txt` gained the product and test lines and ends with a newline; `feature_check.py` EXIT=0 with every row PASS (`feature-check-1.log`, complexity and file-length "no new item in your files").
- **GUI harness and screenshot.** Row 12 EXIT=0; both screenshots are named above with sha256 and were opened and inspected this session. The driver triggers `window.sample_editor` (the changed entry point) and then `clip.delete`, and the after-capture shows the resulting state (editor gone).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, backed by the RED/GREEN pair above and the Evidence section.

## Other findings

- `CrossfadeEditorDialog` (`src/gui/CrossfadeEditorDialog.cpp`) has the same pattern: it connects to its clips' change signals but nothing closes it when a clip dies; it stays open but inert via its `QPointer` guards (`reload()` early-returns). Same fix shape would apply; left untouched as outside this finding.
- `SampleEditorDialog`'s constructor dereferences `clip->name()` unguarded (`src/gui/SampleEditorDialog.cpp:112`); both in-tree callers pass a live clip synchronously, so it is not reachable as a bug today, but a null clip would crash there while the rest of the dialog tolerates null.
