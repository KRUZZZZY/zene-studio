FIXED

Cluster new-p14-194: Color changes bypass the undo command path (`src/gui/MixerChannelView.cpp`).

## Evidence (bug is REAL)

Before the fix, the three Color-menu actions mutated the saved channel colour directly and only marked the
song modified, with no journal step (`src/gui/MixerChannelView.cpp` pre-fix lines 669-698):

- `resetColor()` — `mixerChannel()->setColor(std::nullopt); Engine::getSong()->setModified();`
- `selectColor()` — `channel->setColor(newColor);` then `setModified()`
- `randomizeColor()` — `channel->setColor(palette[fastRand(48)]);` then `setModified()`

`MixerChannel::setColor` is a bare field write (`include/Mixer.h:305`: `void setColor(...) { m_color = color; }`),
and `MixerChannel` is not a `JournallingObject` (only `Mixer` is, at `include/Mixer.h:631`), so there was
nothing to checkpoint per channel. Changing a colour and undoing took back an older edit instead.

Siblings checked: the same three actions for tracks (`src/gui/tracks/TrackOperationsWidget.cpp:426,434,443`)
and clips (`src/gui/clips/ClipView.cpp:406-409`) already take a journal checkpoint before mutating, and
`mixer.rename_channel` in the same file routes through `runCommand` (`src/gui/MixerChannelView.cpp:659-660`).
`InstrumentTrackView::createMixerLine` / `SampleTrackView` (`src/gui/tracks/InstrumentTrackView.cpp:248`)
assign a fresh channel's colour at creation — not a user edit, correctly left alone. The control surface's
`vca.color_members` (`src/core/ControlCommandsMixerTools.cpp:466`) already records an undo step per group;
no single-channel `mixer.*color*` command exists, and the brief forbids adding a control command for a bug
fix, so the GUI writer records the step directly (precedent: `control::addUndoStep` from GUI code in
`src/gui/tracks/TrackView.cpp:738` and `src/gui/UiConfigStore.cpp:56`).

## Fix

One writer, `MixerChannelView::paintColour` (`src/gui/MixerChannelView.cpp`), declared in
`include/MixerChannelView.h` (+ `<optional>`). It records one undo step on the shared journal stack via
`control::addUndoStep` (pushes onto `ProjectJournal`, `src/core/ControlReversibility.cpp:147-152`), resolving
the channel by its persistent `ch-<n>` id (`control::channelIdOf` / `control::resolveMixerChannel`) so an undo
after a renumbering still names the same channel, applies through that id (faithful redo), emits
`Mixer::dataChanged()` so every view repaints, and marks the song modified. A no-change records no step and
marks nothing (cf. `ClipView::setColor`, `src/gui/clips/ClipView.cpp:388-409`). All three actions
(`resetColor`, `selectColor`, `randomizeColor`) now call it. No new control command; no audio-thread code
touched (GUI/control thread only); saved format unchanged (colour was already saved, `src/core/Mixer.cpp:2825`).

## Regression test

`tests/src/gui/MixerChannelColorUndoTest.cpp` (registered in `tests/CMakeLists.txt` LMMS_TESTS + offscreen
property, `tests/fork-sources.txt`, and `tests/upstream-modifications.txt`). Two cases drive the slots
directly (Pick random / Reset undoable, no-change records nothing, per-channel isolation); a third,
`theColourMenuDrivesUndoAndRedo`, drives the strip's real Color submenu: a `QContextMenuEvent` on the strip,
the popup's `Color > Pick random` action triggered, then undo and redo — asserting the model colour and the
painted top bar at each state. Undo coalescing is set to 0 in `initTestCase` for exact depth arithmetic.

RED (round 2, `git apply -R` of the product patch): `ctest -R MixerChannelColorUndoTest` EXIT=8 — all three
cases fail with `Actual (undoDepth()): 0 / Expected (depth0 + 1): 1` (test-4.log), including the menu-driven one.

GREEN (with fix): same command EXIT=0 (test-5.log).

Patch-reversal proof (procedure 4b), patch at
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-194.r2/logs/fix.patch`
(`git diff c0482f9ec4 HEAD -- src/gui/MixerChannelView.cpp include/MixerChannelView.h`, EXIT=0):
- `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0; `ctest -R MixerChannelColorUndoTest` EXIT=8 (test-4.log)
- `git apply .../logs/fix.patch` EXIT=0; rebuild `zene MixerChannelColorUndoTest` EXIT=0; `ctest` EXIT=0 (test-5.log)

Family run (test-6.log EXIT=0): MixerModesTest, MixerMeteringTest, MixerStripFeaturesTest,
MixerSelectionIdentityTest, MixerBusFreezeMenuTest, MixerChannelColorUndoTest — 6/6 passed.

GUI captures (`ZENE_GUI_CAPTURE_DIR=.../logs/capture ctest -R MixerChannelColorUndoTest` EXIT=0, test-3.log;
each opened and checked): `mixer-channel-colour-before.png` (uncoloured strip, no bar),
`mixer-channel-colour-menu.png` (the open Color submenu: Change / Reset / Pick random),
`mixer-channel-colour-coloured.png` (bar painted after the menu pick), `mixer-channel-colour-undone.png`
(bar gone after undo), `mixer-channel-colour-redone.png` (bar back after redo). Uncoloured/coloured pairs
differ only in the top bar (sha256 e43d2081… vs aaab5c58…).

Gates (round 2): `feature_check.py` EXIT=0 — fork-sources, all-sources-reproduce, no-upstream-regression,
check-namespace, no-tautology, doc-figures, complexity, file-length all PASS
(new-p14-194.r2/logs/feature-check.log). Prior gate notes stand (all-sources derived entry added in round 1).

## Self-check

- RED/GREEN: with the product patch reverted (`git apply -R fix.patch`, rebuild EXIT=0) the test FAILS
  (ctest EXIT=8, depth 0 vs expected 1, r2 test-4.log); re-applied it PASSES (ctest EXIT=0, r2 test-5.log).
- Deterministic: no wall-clock, sleeps or races. Undo coalescing is set to 0
  (`control.set_undo_coalescing window_ms 0`) so depth arithmetic is exact; colours are read back from the
  model and the painted pixel, never from the random draw.
- Cause and completeness: root cause was the three strip actions writing `m_color` directly while the
  track/clip siblings checkpoint. All three now share `paintColour`; `selectColor`'s dialog verdict goes
  through the same writer. Creation-time colour assignment (`InstrumentTrackView`) and load paths untouched.
- Collateral: saved format unchanged (colour attribute already saved/loaded); no new limit or check; a
  no-change colour action no longer marks the song modified (clip-writer rule). No audio-thread code.
- Registration: new test in `tests/fork-sources.txt`, `tests/all-sources.txt` (derived) and
  `tests/CMakeLists.txt`; changed inherited
  `src/gui/MixerChannelView.cpp` + `include/MixerChannelView.h` recorded in
  `tests/upstream-modifications.txt`. Both list files end with a newline. Gate `fork-sources` PASS.
- Header changed: declaration + definition together (`paintColour`), every includer rebuilt via `zene` +
  all six family tests (build-7/8/10.log EXIT=0).
- No collateral: saved colour attribute/format untouched; no-change colour actions no longer mark the song
  modified (previously they did even when nothing changed — the clip writer's stated rule). No load-path or
  allocation change; no audio-thread code; one honest undo step per action; no control command added.
- Tests: no skips added (`QSKIP`/`QEXPECT_FAIL` absent); new functions CCN ≤ 10 (feature-check complexity PASS).
- Round-2 GUI proof: `theColourMenuDrivesUndoAndRedo` sends a real `QContextMenuEvent` to the strip, opens
  the Color submenu and triggers its `Pick random` / `Reset` actions (the changed entry points), then drives
  undo/redo; captures show before / open submenu / coloured / undone / redone (see Regression test above).
  `selectColor`'s modal dialog is not driven headlessly (it needs a human dialog); its verdict goes through
  the same one-line `paintColour(newColor)` call the driven actions use.
- TSan: not run on this box (per brief). The undo closures run on the control thread and resolve channels
  afresh by persistent id; no channel pointer is retained across an undo, so a deleted/renumbered channel
  makes the apply a no-op rather than a dangling write.

## Other findings

- None.
