FIXED

Cluster `gui-1129-session-mute-and-unmute-a-clip-in-the-so-34b5e30a245f` — "Clip mute changes do not repaint the arrangement clip".

## Verdict: FIXED (REAL, two causes at the same site)

The finding is real and its root cause is exactly what it says, plus the second sentence it
adds. Both causes are in the code below, both were driven RED first.

1. **The mute write never reached the clip's own change signal.** Since Q050-040 the song
   editor's clip mute is the registered `clip.set_mute` command, dispatched by
   `ClipView::toggleMute` (`src/gui/clips/ClipView.cpp:1342`) through
   `ControlRegistry::invoke`. The handler stores the value with `Clip::setMuted`
   (`src/core/ControlCommandsClipMute.cpp:119`), which is the generated
   `mapPropertyFromModel(bool,isMuted,setMuted,m_mutedModel)` accessor (`include/Clip.h:68`)
   and therefore only writes the BoolModel. `ClipView` repaints on the CLIP's `dataChanged`
   - `ModelView::doConnections` connects `dataChanged()` to `widget()->update()`
   (`src/gui/ModelView.cpp:93`), and `ClipView::update()` sets the paint cache dirty
   (`src/gui/clips/ClipView.cpp:233`), which `MidiClipView::paintEvent` gates on
   (`src/gui/clips/MidiClipView.cpp:681`). The previous `Clip::toggleMute()` emitted that
   signal by hand; the command did not, so nothing marked the view dirty and the cached
   pixmap kept the clip turquoise. The `Ctrl+Z` half was broken the same way: the journal
   restores the BoolModel directly, so no writer announced at all.
2. **A selected clip with no colour of its own had no muted tone.**
   `ClipView::getColorForDisplay` answered `selectedColor()` for `isSelected() &&
   !hasCustomColor()` whatever the mute said (`src/gui/clips/ClipView.cpp:1567`, the branch
   at `:1585`), and a right-clicked clip IS the selected one - the turquoise the sweep saw is
   the theme's selected colour. So even a repaint could not have greyed it out.

Both are at the cause, and both changes are on the model/paint seam the finding names. No
control command was added, no undo step changed (the journal checkpoint is still the one
BoolModel write, verified by `ReversibilityUndoTest` and the new test's
`undoDepth == depthBefore + 1`).

## The fix

| File:line | Change |
|---|---|
| `src/core/Clip.cpp:87` | The constructor connects `m_mutedModel`'s `dataChanged` to the clip's own `dataChanged`, so EVERY writer of the clip's mute announces: the song editor's gesture, `clip.set_mute`, an undo restoring the BoolModel, a loader. |
| `src/core/Clip.cpp:135` | The same connection in the copy constructor, because `clone()` (split, paste, duplicate) builds through it and a copy whose mute never announced would paint stale. |
| `src/core/Clip.cpp:388` | `Clip::toggleMute()` now writes `setMuted(!isMuted())`; the hand-made `emit dataChanged()` is gone because the constructor owns the announcement (one emit per change, never two). |
| `src/gui/clips/ClipView.cpp:130` | `mutedTone(color, darker)`: the muted treatment the custom-colour path already applies (hue kept, saturation quartered, value darkened), with an achromatic guard so a grey theme colour cannot hand `setHsv(-1, …)` an invalid hue. |
| `src/gui/clips/ClipView.cpp:1585` | A selected clip with no colour of its own is painted `mutedTone(selectedColor(), 350)` while it is muted and `selectedColor()` when it is not - the same 350 the selected custom-colour case uses. Nothing else in that function changed. |

No header changed (`include/Clip.h` is untouched), so no rebuild of other translation units
was needed beyond the object library; `zene` and the test target were rebuilt anyway
(`build-10-restored.log`).

`tests/upstream-modifications.txt` gained one entry per inherited file (both were already
ledgered; this change is declared), and the new test file is registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`.

## Regression test

`tests/src/gui/ClipMuteRepaintTest.cpp` (new, 333 lines). It builds the REAL application
(`guitest::startGui`), an instrument track and the arrangement's melody clip (a new MIDI clip
is a step clip; `addNote` re-derives the type, so the clip is the one the arranger paints with
its own colour), and drives the person's own path: the clip's context menu opened with a
`QContextMenuEvent`, its "Mute/unmute" item triggered from inside `QMenu::exec`'s own loop.

| Slot | Path it drives | What it asserts |
|---|---|---|
| `theMenuMuteGreysTheClipAndUnmutePaintsItBack` (`:220`) | right-click → Mute/unmute, twice | the clip is muted within the action, the view is marked for repaint **before any paint runs**, the painted body colour is different and both darker and less saturated, and the unmute paints the clip byte-identical to the pre-mute image |
| `undoingTheMutePaintsTheClipBack` (`:248`) | mute, then `control.undo` | one undo step; the muted state is painted first (so a stale pixmap cannot make the case pass vacuously); the undo makes the model unmuted AND repaints the clip byte-identical to before |
| `aSelectedClipWithNoColourOfItsOwnTakesAMutedTone` (`:271`) | `clip.set_mute` on a selected clip with no colour, tokens pinned | the selected colour while unmuted; a different, darker, less saturated tone while muted; the selected colour again after the unmute |
| `aRefusedMuteAndAnIdempotentWriteChangeNothing` (`:292`) | locked clip's menu item; two identical `clip.set_mute` writes | a locked clip is not muted and nothing is scheduled for repaint; the first write marks the view, the second (no value change) does not |

Determinism: no sleeps, no wall-clock and no timers-as-waits. The menu is driven by
`QTimer::singleShot(0, …)` inside `QMenu::exec`'s event loop (the established idiom in
`tests/src/gui/DevicePanelTest.cpp`), the repaint state is read inside that same callback
before any paint, and the paint comparison is `QWidget::grab()` images of one state after
another - the seam is the model signal and the widget's cached paint, both synchronous.

## Red -> green, with exit codes

All commands were run from the worktree; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-mute-and-unmute-a-clip-in-the-so-34b5e30a245f.r1/logs/`.

RED, first run - the test's first shape against untouched product code:

```
cmake --build build --target ClipMuteRepaintTest -j4            # build-3.log, BUILD_EXIT=0
cd build/tests && ctest -R ClipMuteRepaintTest --output-on-failure
                                                               # test-1-red.log, EXIT=8
FAIL!  theMenuMuteGreysTheClipAndUnmutePaintsItBack: 'mute->repaintPending' returned FALSE
FAIL!  aSelectedClipWithNoColourOfItsOwnTakesAMutedTone: 'muted != selected' returned FALSE
FAIL!  aRefusedMuteAndAnIdempotentWriteChangeNothing: 'm_view->needsUpdate()' returned FALSE
```

Two things that run told me, both fixed in the test before the fix was written: the
`undoingTheMutePaintsTheClipBack` slot passed vacuously (a clip that is never repainted
paints the same stale image before and after the undo, so the case now asserts the muted
paint first), and the clip it built was a *step* clip, which the arranger paints with the
pattern background - the test now adds the piano-roll note that makes it the melody clip the
finding is about. The authoritative RED is therefore the reverse-patch run below (EXIT=8),
and the green runs after it are the same test file.

Step 4b, the reverse test on the FINAL test file (which is also the GREEN run at its end):

```
git diff -- src/core/Clip.cpp src/gui/clips/ClipView.cpp > .../logs/fix.patch   # EXIT=0
git apply -R .../logs/fix.patch                                                # EXIT=0
cmake --build build --target ClipMuteRepaintTest -j4            # build-9-reversed.log, BUILD_EXIT=0
cd build/tests && ctest -R ClipMuteRepaintTest --output-on-failure
                                                               # test-6-red-reversed.log, EXIT=8
FAIL!  theMenuMuteGreysTheClipAndUnmutePaintsItBack: 'mute->repaintPending' returned FALSE (the muted clip was not marked for repaint)
FAIL!  undoingTheMutePaintsTheClipBack: 'm_view->grab().toImage() != playing' returned FALSE (the muted clip was not painted muted before the undo)
FAIL!  aSelectedClipWithNoColourOfItsOwnTakesAMutedTone: 'muted != selected' returned FALSE (a selected muted clip is painted the selected colour)
FAIL!  aRefusedMuteAndAnIdempotentWriteChangeNothing: 'm_view->needsUpdate()' returned FALSE (the muted clip was not marked for repaint)
Totals: 2 passed, 4 failed
git apply .../logs/fix.patch                                                    # EXIT=0
cmake --build build --target ClipMuteRepaintTest zene -j4       # build-10-restored.log, BUILD_EXIT=0
cd build/tests && ctest -R ClipMuteRepaintTest --output-on-failure
                                                               # test-7-green-restored.log, EXIT=0
```

Family run, the tests that cover the changed files (`Clip.cpp` mute/save/revision,
`ClipView.cpp` paint and gestures, `clip.set_mute`'s journal contract):

```
cmake --build build --target ArrangerTimelineTest ReversibilityUndoTest UnmuteChaseTest \
    ProjectRevIdsTest ClipLinkTest ClipEditsMenuTest -j4         # build-11-family.log, BUILD_EXIT=0
cd build/tests && ctest -R "ArrangerTimelineTest|ReversibilityUndoTest|UnmuteChaseTest|ProjectRevIdsTest|ClipLinkTest|ClipEditsMenuTest" --output-on-failure
                                                               # test-8-family.log, TEST_EXIT=0
1/6 ClipLinkTest  Passed | 2/6 ReversibilityUndoTest Passed | 3/6 UnmuteChaseTest Passed
4/6 ProjectRevIdsTest Passed | 5/6 ArrangerTimelineTest Passed | 6/6 ClipEditsMenuTest Passed
100% tests passed out of 6
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                               # gates-2.log, GATES_EXIT=0
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

(The first gate run, `gates-1.log`, FAILed `fork-sources` and `all-sources-reproduce`
because the new test file was still untracked and both manifests' recipes read
`git ls-files`; staging the file made both reproduce - `gates-2.log`.)

## GUI harness, real binary, over its control socket

The changed GUI entry point is the paint decision (`ClipView::getColorForDisplay`) reached by
the menu's Mute item. Driven end to end against the built binary:

```
python3 gui-harness.py             # logs/gui-harness.py, gui-harness.out, HARNESS_EXIT=0
clip.set_mute -> [true, false]
```

It starts `build/zene --control-socket …` (the shared `tests/control_socket_harness.py`,
offscreen, its own throwaway home), builds an instrument track, a MIDI clip with one
piano-roll note, selects the clip (what a right-click leaves), and takes
`window.screenshot`s of the three states, muting and unmuting through `clip.set_mute` - the
command the menu item dispatches:

| Screenshot | sha256 |
|---|---|
| `logs/clip-arrangement.png` | `6289a2b32b1dbe4386abf9241dc44cb3c32b94e8c47eee63d0f1dd91d9d724df` |
| `logs/clip-muted.png` | `1d90b961757b072918bd817bb96bdd54ec8b226c5178be240e81820971b806e1` |
| `logs/clip-unmuted.png` | `e69297fb7c15197228d8a9f27e7688d7e493db79f803f5befcfcc7aac22c6898` |
| `logs/clip-arrangement-crop.png` (the clip) | `7065a9a4f398e87e3026c0e6bb140b9a4595270a92bfcbc156bb89f08486ca06` |
| `logs/clip-muted-crop.png` (the clip) | `a4ae5f0745acc52a6d5f46dcbe48f96acccd3ded1ebc9324e0b4beedf0950fcf` |

Measured on the images: the clip's body is `rgb(30,34,38)` before and after, and
`rgb(41,45,51)` (the theme's muted background) while muted - the difference is confined to the
clip's rectangle (a-vs-muted differs over x 580..1092, y 56..402; a-vs-unmuted differs only
in a 30x16 px status corner at x 794..824, y 56..72). 5380 pixels change.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted (`git apply -R` of `logs/fix.patch`, `build-9-reversed.log` BUILD_EXIT=0):
  `ctest -R ClipMuteRepaintTest` **EXIT=8**, 4 failed / 2 passed, with the four assertions
  quoted above (`test-6-red-reversed.log`). Restored (`git apply`,
  `build-10-restored.log` BUILD_EXIT=0): `ctest -R ClipMuteRepaintTest` **EXIT=0**
  (`test-7-green-restored.log`). The pre-fix RED with the same test file is `test-1-red.log`,
  EXIT=8.
* **The test is deterministic.** No wall clock, no `QTest::qWait`, no sleep, no thread. The
  seams are synchronous: the model's `dataChanged` (read as `ClipView::needsUpdate()` inside
  the menu action's own callback, before any paint can clear it) and `QWidget::grab()` of the
  same widget in three states (byte-identical images for "back to normal"). The menu is
  driven by a zero-delay `singleShot` inside the menu's own event loop, the idiom
  `tests/src/gui/DevicePanelTest.cpp` already uses; every wait is an event-loop turn, not a
  duration.
* **The fix is at the cause and complete; every caller and sibling checked.**
  Callers of the clip's mute write: `Clip::toggleMute` (now delegates to `setMuted`),
  `clip.set_mute` (`ControlCommandsClipMute.cpp:119`), the GUI's
  `ClipView::toggleMute` (`ClipView.cpp:1342`, which dispatches the command),
  `AafImportBuild.cpp:127` (`made->setMuted`) and the loaders
  (`MidiClip.cpp:524`/`PatternClip.cpp:86` call `toggleMute`, `AutomationClip.cpp:1289` calls
  `setMuted`). All of them write the same BoolModel, so all of them now announce - one
  connection covers them all, which is why it belongs in the constructors and not at each
  call site. The copy constructor is the sibling that would otherwise be missed (`clone()` is
  what `clip.split`, `clip.duplicate` and paste use). The other path into the same state is
  the journal undo, which restores the BoolModel and is covered by
  `undoingTheMutePaintsTheClipBack`. The wider type the value flows into is the render
  thread's view of the mute: `AutomatableModel::setValueInternal` already defers the signal
  to the control thread when the render thread sets it (`m_changePending`), so the new
  connection adds nothing to a render pass - and `isMuted()` is unchanged.
  Nothing else reads `selectedColor()` (only `getColorForDisplay`), and the other three
  clip views (`PatternClipView`, `AutomationClipView`, `MidiClipView`) all paint through
  `getColorForDisplay`, so the selected-muted fix reaches every clip family: a pattern
  clip's own background branch (`MidiClipView.cpp:701`, beat clips) deliberately keeps the
  pattern background, which is the existing design for step clips and outside this finding.
* **No collateral damage.** No saved bytes change: no attribute, no schema, no loader touched
  (`Clip::saveState`/`restoreState` and `saveClipEdits`/`loadClipEdits` are untouched), so old
  projects load exactly as before; `ProjectRevIdsTest` (which calls `toggleMute` and compares
  revision fingerprints) and `ClipLinkTest` still pass. No limit or check was added anywhere,
  so no other caller can be newly refused. Undo is still ONE step: the new test asserts
  `journal->undoDepth() == depthBefore + 1` for the menu mute, and `ReversibilityUndoTest`
  still passes. No control command was added, so the `ControlCommandsSnapshot` canary does not
  move. Audio thread: nothing added - the connection is a control-thread signal, and
  `AutomatableModel::setValue` is the control-thread entry (the render thread uses
  `setAutomatedValue`, which does not emit).
* **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, on the code and
  measurements above.

## Completion check

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                               # gates-3.log (on the commit), GATES_EXIT=0, RESULT: PASS
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> \
    gui-1129-session-mute-and-unmute-a-clip-in-the-so-34b5e30a245f
                                                               # submit-1.log, SUBMIT_EXIT=0
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1129-…md
  PASS  tests added or changed - tests/src/gui/ClipMuteRepaintTest.cpp
  PASS  new test files registered in tests/CMakeLists.txt
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The five ASK items above are the five the check prints, answered in this section.

## Other findings

* `MidiClipView::paintEvent` paints a *step* clip (`MidiClip::Type::BeatClip`) with
  `patternClipBackground()` whatever its mute says (`src/gui/clips/MidiClipView.cpp:701`), so
  muting a step clip in the arrangement changes only its small mute badge. That is the
  existing design, not this finding (the sweep's clip was the melody clip whose colour is the
  selected colour), and changing it would be a second, unrequested behaviour change.
* Muting a *track* greys its clips only after a repaint of those clips; `ClipView` connects to
  `Track::colorChanged`, not to the track's mute model. Not touched here (different finding,
  different state), and worth its own job.
