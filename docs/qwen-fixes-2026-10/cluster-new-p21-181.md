FIXED

# Cluster new-p21-181 - GuidedTour::start leaves old tours alive until the event loop runs

## Verdict: REAL

Before the fix, `src/gui/HelpCenter.cpp` `GuidedTour::start` (was lines 355-359) hid each running tour and
scheduled it with `deleteLater()`. Until the event loop processed that deferred deletion the old tour stayed
alive with everything that makes it act:

- its event filter on the window (`window->installEventFilter(this)`, constructor, now `src/gui/HelpCenter.cpp:401`),
  so a `Resize` on the window still called its `eventFilter`/`place()` (`src/gui/HelpCenter.cpp:404-416`);
- its event filters on every ancestor of its target and its `QScrollBar::valueChanged -> place` connections
  (`src/gui/HelpCenter.cpp:453-457`), so target moves and scrolling still repositioned the stale overlay.

A second `start()` in that window therefore left two `GuidedTour` children on the window, both handling
reposition events, the hidden one invisibly. Reproduced deterministically by
`HelpAccessTest::aSecondTourReplacesTheFirstSynchronously` with no `processEvents()` between starts:
`logs/test-7-redproof2.log` EXIT=1, `'previous.isNull()' returned FALSE`.

## Fix

`src/gui/HelpCenter.cpp:355-363`: validate first (unchanged, lines 343-354 - a failed start still returns
nullptr and leaves the running tour untouched), then `delete old;` synchronously instead of
`hide()` + `deleteLater()`. `findChildren` returns a snapshot list, so deleting each entry while iterating
it is safe, and destroying the tour removes its event filters and disconnects its scrollbar connections at
once. The comment records why synchronous deletion is safe here (below).

Callers checked - every route into `start()`:

| Caller | Path |
|---|---|
| Manual `tour:<name>` link | `HelpCenter::followManualLink`, `src/gui/HelpCenter.cpp:219-230` |
| `app.tour` command | `ControlCommandsHelp.cpp:91-97` (`tour()`) |
| Help > Tours menu entries | `installHelpEntries`, `src/gui/HelpCenter.cpp:515-523` (dispatches `app.tour`) |

None of them runs inside the old tour: the link slot, the command handler and the menu action are all
outside `GuidedTour`, and no `GuidedTour` member calls `start()` (`showStep`'s only outward call is
`window.toggle`, `src/gui/HelpCenter.cpp:432`, which does not start a tour). `start()` is also the only
place that creates a `GuidedTour`, so replacing there covers every producer.

Siblings deliberately unchanged: the tour's own ending paths - Close button (`src/gui/HelpCenter.cpp:400`),
Escape (`keyPressEvent`) and Next on the last step - still use `deleteLater()`. Those run inside the tour's
own button/key slots, where synchronously deleting `this` would strand the emitting button and the event
being dispatched; and no new tour can be started between them and the next event-loop turn without an
event/command dispatch of its own. No control command, reversibility row or snapshot changed.

## Regression test

`tests/src/gui/HelpAccessTest.cpp:464-493` `aSecondTourReplacesTheFirstSynchronously` (the file that already
drives tours). It starts `first-beat` on a local window holding visible step-0 targets (so `showStep` does
not toggle the real shell's panels - an earlier draft without them made
`aPinnedPanelStaysOpenInEveryView` fail on the toggled mixer panel, `logs/test-1-red.log`; the targets
fixed that, `logs/test-2-red.log`), asserts a failed start (`no-such-tour`) leaves exactly that one tour,
then starts `mixing` and `recording` back to back with **no event-loop turn between starts**, asserting
after each that the previous tour's `QPointer` is null and the window has exactly one `GuidedTour` child.
`saveTourShot` (`tests/src/gui/HelpAccessTest.cpp`, private helper) grabs the window to
`$ZENE_TOUR_REPLACED_SHOT` only when a driver sets it - evidence, not an assertion beyond writing the file.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal - second tour replaces first | new slot: `first-beat -> mixing`, previous null, one child |
| Reconfiguration - repeated replacement | new slot loop: `mixing -> recording` (third tour), same assertions |
| Failure - unknown tour | new slot: `start("no-such-tour")` returns nullptr, running tour still the only child (validation precedes deletion, `src/gui/HelpCenter.cpp:348-354`) |
| Failure - unusable tour / no window | unchanged early return; existing `aMalformedTourIsNotListedOrStarted` still passes in the family run |
| Exhaustion | not applicable: no limit added; the loop replaces as many times as tours are started |
| Audio thread | untouched: `GuidedTour` is UI-thread widget code; no render/process/play path, no allocation profile change there |
| Platforms | plain `delete` of a `QWidget` in existing code; no Qt-6-only API; hosts build Qt 5.15/MSVC unaffected |

## Commands (EXIT codes copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-181.r1/logs/`

| Step | Command | EXIT |
|---|---|---|
| RED build (test first) | `cmake --build build --target HelpAccessTest -j4 > logs/build-1-red.log` | 0 |
| RED run, clean (targets added) | `ctest -R '^HelpAccessTest$' --output-on-failure > logs/test-2-red.log` (from `build/tests`) | **8** - only the new slot fails (`'previous.isNull()' returned FALSE`), 29 passed / 1 failed |
| GREEN build | `cmake --build build --target zene HelpAccessTest -j4 > logs/build-3-green.log` | 0 |
| GREEN family | `ctest -R '^HelpAccessTest$' --output-on-failure > logs/test-3-green.log` | **0** (1/1) |
| 4b: product patch | `git diff -- src/gui/HelpCenter.cpp > logs/fix.patch` | DIFF_EXIT=0 |
| 4b: revert | `git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| 4b: build without fix | `cmake --build build --target HelpAccessTest -j4 > logs/build-4-redproof.log` | 0 |
| 4b: run without fix | `QT_QPA_PLATFORM=offscreen ./HelpAccessTest aSecondTourReplacesTheFirstSynchronously > logs/test-4-redproof.log` | **1** |
| 4b: reapply | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| 4b: build with fix | `cmake --build build --target zene HelpAccessTest -j4 > logs/build-5-greenproof.log` | 0 |
| 4b: run with fix | same direct slot run `> logs/test-5-greenproof.log` | **0** (`PASS ... aSecondTourReplacesTheFirstSynchronously()`) |
| Capture-ready build (final test) | `cmake --build build --target zene HelpAccessTest -j4 > logs/build-6-green2.log` | 0 |
| Replacement screenshot | `QT_QPA_PLATFORM=offscreen ZENE_TOUR_REPLACED_SHOT=<logs>/shots/tour-replaced.png ./HelpAccessTest aSecondTourReplacesTheFirstSynchronously > logs/test-6-shot.log` | **0** |
| Final 4b revert | `git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| Final 4b build without fix | `cmake --build build --target HelpAccessTest -j4 > logs/build-7-redproof2.log` | 0 |
| Final 4b run without fix | direct slot run `> logs/test-7-redproof2.log` | **1** (`FAIL! ... 'previous.isNull()' returned FALSE`, 2 passed / 1 failed) |
| Final 4b reapply | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| Final 4b build with fix | `cmake --build build --target zene HelpAccessTest -j4 > logs/build-8-greenproof2.log` | 0 |
| Final 4b run with fix | direct slot run with `ZENE_TOUR_REPLACED_SHOT` `> logs/test-8-greenproof2.log` | **0** (`PASS`, 3 passed) |
| Final family | `ctest -R '^HelpAccessTest$' --output-on-failure > logs/test-8b-greenproof2.log` | **0** (1/1) |
| GUI capture harness (manual link) | `QT_QPA_PLATFORM=offscreen QWEN_CAPTURE_DIR=<logs>/shots ./HelpAccessTest theQuickStartToursAreLinksThatStartTheirTour > logs/test-6-capture.log` | **0** |
| Socket harness attempt | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 <logs>/gui-drive.py <worktree>/build/zene <logs>/shots > logs/gui-1.log` | **1** - `app.tour` is refused on the headless socket instance (`requires a display (headless instance)`, by design); screenshots came from the in-process capture runs above instead |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log` | **0**, `RESULT: PASS` (8 PASS, 0 FAIL) |

## GUI evidence

- `logs/shots/tour-replaced.png` - the window after `first-beat -> mixing -> recording` replacements with no
  event-loop turn between starts: exactly one tour standing, its bubble reading "Arm a track (1/4)" with
  Close/Next beside the outlined target hole. Driver: the `test-8-greenproof2.log` row above
  (`ZENE_TOUR_REPLACED_SHOT`, the regression slot itself calling `GuidedTour::start` three times), EXIT=0.
  sha256 `ea78b7e5a8a142f42e4d4af4ba09ed85dd4aab0860c3ffaff8f387f99a74f2fe`.
  I opened the PNG and checked the bubble is the recording tour's first step, not the first-beat or mixing one.
- `logs/shots/manual-tour-started.png` - the real main window with the first-beat tour ("The browser (1/6)")
  over it, started by clicking the manual's "Your first beat" `tour:` link widget (the existing
  `theQuickStartToursAreLinksThatStartTheirTour` slot, driven by `QTest::mouseClick` on the link, captured
  with the product's `window.screenshot`/`grab()` path to `$QWEN_CAPTURE_DIR`). Driver: `test-6-capture.log`
  row above, EXIT=0. sha256 `f8fa461b54418b0680d4e37c0582d4d3779fa0376abf6d28220034495f32f201`.

The socket driver (`logs/gui-drive.py`, `logs/gui-1.log` EXIT=1) is kept as evidence that `app.tour` cannot
be driven on a headless agent instance - it refuses `requires a display` - so the GUI evidence above comes
from the in-process GUI test harness driving the same `GuidedTour::start` entry points (manual link click
and direct `start()` calls) on the real main window and a titled local window.

## Self-check

- **? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  `logs/test-7-redproof2.log` EXIT=1 with the fix reverted (`git apply -R logs/fix.patch` REVERT_EXIT=0,
  rebuild `logs/build-7-redproof2.log` EXIT=0): `FAIL! ... 'previous.isNull()' returned FALSE`, 2 passed /
  1 failed. `logs/test-8-greenproof2.log` EXIT=0 with it reapplied (APPLY_EXIT=0, rebuild
  `logs/build-8-greenproof2.log` EXIT=0): `PASS ... aSecondTourReplacesTheFirstSynchronously()`, and the
  full family `logs/test-8b-greenproof2.log` EXIT=0.
- **? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).**
  No clock, sleep, timer or thread anywhere in the slot. The seam is the absence of an event-loop turn:
  starts are issued back to back in one call stack and the previous tour is checked through a `QPointer`
  immediately after `start()` returns, so only synchronous destruction can pass. The visible step-0 target
  widgets are the injected values that keep `showStep` from toggling real shell panels.
- **? The fix is at the cause and complete: every caller and sibling checked and stays consistent.**
  The cause was deferred deletion in the one place that creates tours. All three callers (manual link
  `src/gui/HelpCenter.cpp:219-230`, `app.tour` `src/gui/ControlCommandsHelp.cpp:91-97`, Tours menu
  `src/gui/HelpCenter.cpp:515-523`) funnel through `GuidedTour::start`, and none runs inside the old tour,
  so the synchronous `delete` is safe for each; the validation-before-deletion order keeps a failed start
  from killing the running tour (asserted in the slot). The tour's own Close/Escape/last-Next endings keep
  `deleteLater()` because they run inside the tour's own slots (see Fix above).
- **? No collateral damage: old projects and saved data load as before; no new limit hits legitimate callers.**
  Tours are transient interface state: no project/config data is read or written by this change, no loader
  or saver is touched, and no limit or check was added. The full `HelpAccessTest` family passes
  (`logs/test-8b-greenproof2.log` EXIT=0), including the malformed-tour, manual-link and command-driven
  tour slots. Realtime/undo/commands: the change is UI-thread widget lifetime only - nothing on the audio
  thread allocates, frees, locks or logs; no undo step is involved; no control command was added or changed,
  so the ControlCommandsSnapshot canary is unmoved (`logs/gates-1.log` EXIT=0, RESULT: PASS).
- **? If ALREADY-FIXED/FALSE-POSITIVE: the code or contract that shows it.** Not applicable - verdict FIXED;
  the pre-fix code is in `logs/fix.patch` (the removed `hide()`/`deleteLater()` pair at old
  `src/gui/HelpCenter.cpp:355-359`) and the reproduction is `logs/test-7-redproof2.log` EXIT=1.

Registration: `src/gui/HelpCenter.cpp` and `tests/src/gui/HelpAccessTest.cpp` are both already registered
(fork sources / test sources); no new file was added, so neither list file changes. `logs/gates-1.log`
EXIT=0 covers fork-sources, all-sources-reproduce, complexity (no new item) and file-length.

## Other findings

- None noticed in the code this change touches. (The headless-socket refusal of `app.tour` in
  `logs/gui-1.log` is the intended `requires: display` behaviour, not a defect.)
