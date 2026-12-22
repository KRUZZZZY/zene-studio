FIXED

Cluster new-p14-193-port: double-clicking the channel name does not start renaming.

## Evidence

- The mixer channel's name is drawn by a read-only `QLineEdit` that is a child of the strip
  (`src/gui/MixerChannelView.cpp:131`, `setReadOnly(true)` at line 135, child of `this`).
  Before the fix the only double-click path was the strip's own handler
  `MixerChannelView::mouseDoubleClickEvent` (`src/gui/MixerChannelView.cpp:599`), which Qt
  never reaches for a click on the name itself because the child edit takes the event.
  The horizontal-name redesign (commit 90f343f5ec) replaced the mouse-transparent rotated
  graphics view with this opaque child edit, so the gesture broke there.
- Fix: `src/gui/MixerChannelView.cpp:271` - `eventFilter` forwards a
  `QEvent::MouseButtonDblClick` on the name edit (while not already renaming) to the existing
  `renameChannel()`, accepting the event. No new command, no audio-thread code, no change to
  `renameFinished`'s one-undo-step `mixer.rename_channel` call.
- Regression test: `tests/src/gui/MixerModesTest.cpp:1004`
  `doubleClickingTheChannelNameStartsRenaming` sends press, `MouseButtonDblClick`, release
  events to the name edit at its centre - no sleeps, wall clock or timing. It asserts the edit
  leaves read-only mode, then finishes and checks the name is unchanged.
- Screenshot proof (same test, driven widget): the test sends the double-click to the name
  field itself, then captures the main window with the product's `window.screenshot` command
  and crops the strip at 4x. Both PNGs are in the log folder (sha256 below) and were opened
  and checked: the "Lead" field shows an accent background, caret and selected text, i.e.
  rename mode opened by the double-click.
  - window: `logs/mixer-rename-proof/channel-name-rename-window.png`
    sha256 376767634d0dd9cb67ef1c56b15e0ad7cf77a44a48023f5cf1542ab4dec217ea
  - closeup: `logs/mixer-rename-proof/channel-name-rename-closeup.png`
    sha256 74c75a0f18ab1b96d6d0f4fb08572a6c2c591408c08ecf194291755ce11cb428
  The capture block only runs when `MIXER_TAGS_PROOF_DIR` is set (the suite's existing
  convention); without it the test writes nothing and still passes.

## Commands and exits (all output in the log folder)

- `cmake --build build -j4 --target MixerModesTest > logs/build-0.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED (test added, product code untouched):
  `cmake --build build -j4 --target MixerModesTest > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
  `./build/tests/MixerModesTest doubleClickingTheChannelNameStartsRenaming > logs/test-1-red.log 2>&1; echo EXIT=$?`
  -> EXIT=1, `FAIL! '!name->isReadOnly()' returned FALSE (tests/src/gui/MixerModesTest.cpp:1023)`
- GREEN:
  `cmake --build build -j4 --target MixerModesTest zene > logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
  `ctest -R MixerModesTest --output-on-failure > logs/test-1-green.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=0
- Procedure 4b (revert/reapply):
  `git diff -- src/gui/MixerChannelView.cpp > logs/fix.patch` -> EXIT=0
  `git apply -R logs/fix.patch` -> EXIT=0;
  `cmake --build build -j4 --target MixerModesTest > logs/build-3-reverted.log 2>&1; echo EXIT=$?` -> EXIT=0;
  `./build/tests/MixerModesTest doubleClickingTheChannelNameStartsRenaming > logs/test-4b-red.log 2>&1; echo EXIT=$?` -> EXIT=1 (same FAIL);
  `git apply logs/fix.patch` -> EXIT=0;
  `cmake --build build -j4 --target MixerModesTest zene > logs/build-4-restored.log 2>&1; echo EXIT=$?` -> EXIT=0;
  `./build/tests/MixerModesTest doubleClickingTheChannelNameStartsRenaming > logs/test-4b-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- Siblings: `cmake --build build -j4 --target MixerSendsOnFadersTest MixerMeteringTest MixerModesTest > logs/build-6-siblings.log 2>&1; echo EXIT=$?` -> EXIT=0;
  `ctest -R "MixerModesTest|MixerSendsOnFadersTest|MixerMeteringTest" --output-on-failure > logs/test-3-siblings.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=0 (3/3 passed)
- Proof run: `MIXER_TAGS_PROOF_DIR=logs/mixer-rename-proof ./build/tests/MixerModesTest doubleClickingTheChannelNameStartsRenaming > logs/test-5-proof.log 2>&1; echo EXIT=$?` -> EXIT=0
- Final: `ctest -R MixerModesTest --output-on-failure > logs/test-6-final.log 2>&1; echo EXIT=$?` (from build/tests) -> EXIT=0
- Gates: `python3 feature_check.py <worktree> > logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0, table PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length)
- Note: `ctest -R Mixer` (logs/test-2-family.log, EXIT=8) and a full build (logs/build-5-all.log, EXIT=97, build guard) were rejected as unbuilt targets in this lane, not failures of the fix; the built siblings above cover the family.

## Collateral checks

- Sibling paths into renaming are untouched and still pass: the strip's own double-click
  (`mouseDoubleClickEvent` -> `renameChannel()`), the context menu's "Rename channel" action,
  and the Enter key on the strip. The new branch only fires on the name edit itself, and only
  when not already renaming, so an active rename's double-click still selects text.
- Registration: no new product file; `src/gui/MixerChannelView.cpp` appended to
  `tests/upstream-modifications.txt` (same commit, trailing newline kept).
- No saved-data, undo or audio-thread change: the code runs on the GUI thread in an event
  filter and calls the existing `renameChannel()`/`mixer.rename_channel` path.

## Self-check

- Red/green proven by revert/reapply (test-4b-red EXIT=1, test-4b-green EXIT=0).
- Deterministic: events are sent directly; no sleeps or wall-clock timing.
- Screenshot: taken with the product's `window.screenshot` command after driving the name
  field's own double-click; the image was opened and shows the field in edit mode.
- Gates: feature_check PASS, exit 0 (logs/feature-check-1.log).
- submit_check: `python3 submit_check.py <worktree> new-p14-193-port > logs/submit-check-1.log 2>&1; echo EXIT=$?`
  -> EXIT=0, RESULT: PASS - submit (5 PASS, 5 ASK answered below). Answers to its ASK items:
  - Red/green: with the product change reverted (`git apply -R logs/fix.patch`, rebuild) the test
    exits 1 (logs/test-4b-red.log); with it reapplied it exits 0 (logs/test-4b-green.log).
  - Deterministic: no sleeps or wall clock; the test sends press, `MouseButtonDblClick` and
    release `QMouseEvent`s directly to the name edit (the seam is the event filter), the same
    pattern as PluginBrowserRowTest's `secondPress`.
  - At the cause, complete: the branch is in `MixerChannelView::eventFilter`
    (`src/gui/MixerChannelView.cpp:271`), the single point that already filters the name edit's
    events; it calls the existing `renameChannel()`. Siblings checked: the strip's own
    `mouseDoubleClickEvent`, the context-menu "Rename channel" action and the strip Enter key
    all reach the same `renameChannel()`/`renameFinished()`; the `!m_inRename` guard keeps the
    edit's own text selection while renaming.
  - No collateral damage: no limit or check was added; no saved-data, project-load or undo
    format change. The event is accepted only for a double-click on the name edit while not
    renaming; every other event takes the existing path unchanged.
  - ALREADY-FIXED/FALSE-POSITIVE item: not applicable - verdict is FIXED, and the RED runs
    above show the defect on this branch before the product change.

## Other findings

- None.
