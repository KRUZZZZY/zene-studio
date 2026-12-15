IMPLEMENTED

Q050-476 - Crosshair guides across editing canvases (L13, WF-109 / B-WF-109).

## What changed

The cross-hair cursor (`view.crosshair`, Window > Cross-Hair Cursor) was the
arranger's alone. Its overlay (`CrosshairOverlay` in `src/gui/ArrangerAids.cpp`)
now lives in `include/CrosshairGuides.h` / `src/gui/CrosshairGuides.cpp` as
`CrosshairGuides`, with one shared state for every canvas:

- the arranger installs `arrangerCrosshair` (the name it already had), through
  the unchanged `installArrangerAids`; `showCrosshair`/`crosshairShown` remain
  as aliases;
- the classic piano roll installs `noteCrosshair` in its constructor
  (`src/gui/editors/PianoRoll.cpp`);
- the automation editor installs `automationCrosshair` in its constructor
  (`src/gui/editors/AutomationEditor.cpp`); its own focus-only value cross now
  draws only while the shared guides are off, so the two never paint over each
  other (the value tooltip stays).

The same `view.crosshair` command and Window menu entry turn all three on and
off together - one undo step, its existing `true_inverse` class. Only the
command's description grew; the snapshot's copy was updated by hand (the live
helper named in the brief is not present in this checkout - the same note as
Q050-224.4), 941 ids / 78 groups unchanged. `docs/050-features/Q050-476.md`
records the criterion, the commands and the limits; `data/manual/index.html`
now says the cursor shows across the arranger, the note editor and the
automation editor.

## Acceptance

| Criterion | Test | Exit |
|---|---|---|
| Enable the crosshair and verify pointer guides render in note and automation canvases, follow the pointer, and can be toggled off | `CrosshairGuidesTest::guidesFollowThePointerInNoteAndAutomation` (tests/src/gui/CrosshairGuidesTest.cpp): real application, real notes and a real automation curve; Window > Cross-Hair Cursor > On triggered as a person clicks it; both canvases carry a covering guide, the dashed line is ink through the pointer and follows it in each canvas, and the same command toggles both off again (one undo step each way) | RED 8 / GREEN 0, below |

## Evidence (logs in the run directory's `logs/`)

- Build (product + test): `cmake --build build --target CrosshairGuidesTest WorkspaceAccessTest AutomationEditorEditingTest zene -- -j4` -> `build-14-green.log`, EXIT=0.
- Green: `cd build/tests && ctest -R "CrosshairGuidesTest|WorkspaceAccessTest|AutomationEditorEditingTest" --output-on-failure` -> `test-10-green.log`, EXIT=0 (3/3 passed; the two older suites guard the arranger guide and the automation editor's own editing).
- RED/GREEN proof: the product hunks alone were saved to `product.patch`, reverse-applied, rebuilt (`build-13-red.log`, EXIT=0) and rerun -> `test-9-red.log`, EXIT=8, `FAIL! ... 'guideOn(roll, "noteCrosshair") != nullptr' returned FALSE. (the note editor has no crosshair guide)`; restored (`git apply product.patch`, RESTORE_EXIT=0) -> GREEN EXIT=0 above.
- Screenshots (`shots/`, driven by the test when `ZENE_CROSSHAIR_SHOT_DIR` is set): `crosshair-on-roll.png` - the dashed vertical and horizontal guide through the pointer in the classic piano roll; `crosshair-on-automation.png` - the same in the automation editor; `crosshair-on-note.png` - `window.screenshot` of the shell with the automation panel showing.
- Gates: `tests/doc-figures-gate.py` EXIT=0 (941 ids / 78 groups); `bash tests/fork-sources-gate.sh` EXIT=0 (`fork-sources-2.log`, 3087 fork-NEW); `bash tests/all-sources-reproduce.sh` EXIT=0; `feature_check.py` RESULT: PASS (`feature-check-2.log`, after registering the two new files in `tests/fork-sources.txt`).

## Self-check

- Each new test FAILS with the product reverted and PASSES restored: RED exit 8 (`test-9-red.log`, "the note editor has no crosshair guide") with only the product hunks reverse-applied; restored and rebuilt, GREEN exit 0 (`test-10-green.log`, `build-14-green.log`).
- Every acceptance criterion is proven by a test I ran: the single criterion by `CrosshairGuidesTest::guidesFollowThePointerInNoteAndAutomation` (renders in both canvases, follows the pointer, toggles off), exit 0; the older arranger guide stays proven by `WorkspaceAccessTest::theCrosshairIsAPreference` and `::theCrosshairLeavesTheArrangerShowingThrough`, exit 0 in the same run.
- One undo step per edit, honest reversibility: no command was added or reclassed. `view.crosshair` keeps its id, `enabled` argument, `mutating: true` and `true_inverse` row (writes the `crosshair` preference and applies it); the test undoes and redoes it (`control.undo`), one step each way, and the guides follow the preference both ways.
- Nothing on the audio thread: the guides are GUI-thread paint only (a transparent child widget polling `QCursor::pos()` every 33 ms while shown, exactly as the arranger's overlay did). No audio-path function is touched; `feature_check.py` reports no realtime item. TSan does not run on this box; the overlay shares no state with the audio thread (its only inputs are the widget's own geometry and the global cursor position, read on the GUI thread).
- Old projects load and render exactly as before; nothing new round-trips: no project or config format changed. The preference is the existing `crosshair` ui-store entry; with it off (the default), nothing paints and the editors are byte-for-byte as before - `WorkspaceAccessTest` and `AutomationEditorEditingTest` pass unchanged.
- Completeness, real user path and agent path: the test triggers the Window menu's Cross-Hair Cursor > On entry (the GUI path) and toggles through the same `view.crosshair` command an agent sends (the agent path), checking the rendered pixels in both canvases and the follow on a pointer move. Edge cases tried: the pointer outside a canvas (no guide painted - the inherited `rect().contains` guard, and `WorkspaceAccessTest::theCrosshairLeavesTheArrangerShowingThrough` still passes over the extracted overlay), a canvas destroyed while shown (the registry prunes null entries), and a second install on one canvas (ignored).
- The GUI test drives the visible control: it triggers the Window menu action `Cross-Hair Cursor > On` built by the product's own `installWorkspaceMenus`, then reads the same `view.crosshair` state back and renders both canvases. It does not call the handler directly for the on-step; the off-step goes through the registered command, whose undo depth the test walks.
- Portability: only pre-Qt6 APIs are used (`QTimer`, `QCursor::pos()`, `QPainter` dashed pen, `QPointer`), no Qt-6-only call, no `small`/`near`/`far`/`interface`/`min`/`max` identifiers (the one candidate, `PollMs`, is untouched), no `std::filesystem`, no POSIX-only call. The automation editor's extra condition reads `guidesShown()` from the shared header.
