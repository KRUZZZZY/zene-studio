FIXED

# cluster new-p17-184-port: "Consolidate the comp" was offered when there was no comp

Port of commit `316d0e8e70` (cluster new-p17-184, branch `bugs/qwen-new-p17-184`) onto
`bugs/qwen-new-p17-184-port-port` at base `f014192e8` (050/m0-train-74), where the fix was absent:
`git merge-base --is-ancestor 316d0e8e70 HEAD` is false on this branch (verified in round 2; the
tree was clean at `f014192e80` at the start of this round and `showComposite(..., hasLanes)`
was still present, below). The only drift from the original was the gui-1204 close-button
additions in `TakeLanesPanel.h/.cpp` and `TakeLanesPanelTest.cpp` and the EOF line in
`tests/upstream-modifications.txt`; all fix hunks were re-applied by hand and committed as
`bc6f1302e` before the verification runs below. The citation follow-up `3c69b2ce63` touches only
the original report's line numbers and is not needed here.

`LOGS` below is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-184-port.r3/logs`. Every
build and test command wrote its output there as a new numbered file.

## Verdict evidence (REAL, at base `f014192e8`, before the fix)

- `src/gui/TakeLanesPanel.cpp:438`: `m_consolidate->setEnabled(!segments.isEmpty() || hasLanes);`
- `src/gui/TakeLanesPanel.cpp:330`: the one caller passed `hasLanes = !lanes.isEmpty()`, so one
  lane and no comp enabled the button.
- `src/gui/TakeLanesPanel.cpp:208-216`: the click built `{{"track", m_trackId}}` and added
  `start`/`end` only when `m_spanEnd > m_spanBegin` - with no comp, it sent neither.
- `src/core/ControlCommandsConsolidate.cpp:120-138`: with neither `start` nor `end`,
  `collectRegion` calls `unmutedExtent(clips, region)` - the extent of every unmuted clip on
  the track. So a click under the panel's own "No comp yet: pick a range and a lane, then Comp."
  line consolidated the whole track, not a comp.
- Contract: "there is a comp" is exactly "the composite has segments" (the panel's own segment
  list in `showComposite`, `TakeLanesPanel.cpp:429-435`).

## The fix (at the cause: the enable rule, and the click's default range)

- `src/gui/TakeLanesPanel.cpp:437`: `m_consolidate->setEnabled(!segments.isEmpty());` - offered
  exactly when the segments listed above it exist.
- `showComposite()` no longer takes `hasLanes` (header `include/TakeLanesPanel.h:98`,
  definition, and its single caller in `refresh()` at `TakeLanesPanel.cpp:330`). Declaration
  and definition changed together; every target that includes the header was rebuilt (`zene`,
  `TakeLanesPanelTest`, `MidiCompLaneGuiTest`, `ItemListButtonsTest`, `ArrangerTakePunchTest`,
  `ClipConsolidateTest`, `TakeLaneCompTest`, `ItemListPanelTest`).
- The click path always sends the comp's `start`/`end`; no range-less branch remains, so
  `clip.consolidate`'s "no range = every unmuted clip" default is unreachable from this button.

Siblings checked and left consistent/untouched:

- the clip context menu's "Consolidate" (`src/gui/shell/ShellCommandMenus.cpp:317-318`) always
  sends the clip's own `start`/`end`; unaffected;
- `range.consolidate` (`src/gui/MenuBarExtras.cpp`) is a different command;
- `clip.consolidate` itself is untouched (`ControlCommandsConsolidate.cpp` unmodified), so its
  documented no-range default keeps working for agents and the existing tests
  (`ClipConsolidateTest` passes);
- the MIDI case (`m_consolidate->setVisible(...)` on `SampleTrack`, `TakeLanesPanel.cpp:207`)
  is unchanged; `MidiCompLaneGuiTest` passes.

## Regression test

`tests/src/gui/TakeLanesPanelTest.cpp::consolidateIsOfferedOnlyWhenTheCompHasSegments`, with
helper `compSegmentsOf` reading the same `comp.get_state` the panel draws from. It drives the
panel's own widgets and waits for nothing:

| # | driven through the widget | expectation |
| --- | --- | --- |
| 1 | fresh panel, no lane | Consolidate off |
| 2 | **Add lane** (the finding's trigger: a lane, no comp) | Consolidate off; a click on it leaves the status line unchanged and both takes in place |
| 3 | **Comp** (0..length/2 on lane 0) | Consolidate on |
| 4 | `control.undo` of that comp | Consolidate off again |

Deterministic: no wall clock, no sleep, no thread, no event-loop wait; the only seam is the
pre-existing `ZENE_GUI_SHOT_DIR` screenshot hook (unset in an ordinary run).

## Test matrix

| path | coverage |
| --- | --- |
| normal: a comp exists, the button works | existing `thePanelCompsAuditionsAndConsolidatesThroughTheRegistry`, `theConsolidateStatusShowsNoClipIdOrCommandKey` - pass |
| failure: no lane; a lane with no comp | new test rows 1-2 |
| reconfiguration: comp undone, lane kept | new test row 4 |
| exhaustion: a lane at its span budget | unchanged, not an enablement rule: `clip.consolidate` refuses first (`ControlCommandsConsolidate.cpp:140-145`) and never renders or checkpoints |
| MIDI track (no audio to render) | unchanged: button hidden, `MidiCompLaneGuiTest` passes |
| audio thread | no render/process code touched; `refresh()` stays GUI-thread work driven by the existing QTimer |
| supported platforms | no new API (`setEnabled`, `QJsonObject`); nothing Qt-6-only or POSIX-only |

## Commands and exit codes

Family command (run from `build/tests`):
`ctest -R '^(TakeLanesPanelTest|MidiCompLaneGuiTest|ItemListButtonsTest|ArrangerTakePunchTest|ClipConsolidateTest|TakeLaneCompTest|ItemListPanelTest)$' --output-on-failure`

| step | command | EXIT |
| --- | --- | --- |
| RED build (test added, product untouched) | `cmake --build build --target TakeLanesPanelTest -j4 > LOGS/build-1-red.log 2>&1` | 0 |
| RED run | `ctest -R '^TakeLanesPanelTest$' --output-on-failure > LOGS/test-1-red.log 2>&1` | 8 - `FAIL! consolidateIsOfferedOnlyWhenTheCompHasSegments '!panel.consolidateButton()->isEnabled()' returned FALSE. (a lane but no comp, yet Consolidate is offered)`, Totals 12 passed, 1 failed |
| GREEN build (product + family targets) | `cmake --build build --target zene TakeLanesPanelTest MidiCompLaneGuiTest ItemListButtonsTest ArrangerTakePunchTest ClipConsolidateTest TakeLaneCompTest ItemListPanelTest -j4 > LOGS/build-2-green.log 2>&1` | 0 |
| port commit | `git add <4 paths> && git commit` (LOGS/commit-1.log) | 0 - `bc6f1302e8fe44a59c2aaaaab4eeb4c92f0fb6eb` |
| family run | family command, `LOGS/test-2-green.log` | 0 - 100% tests passed out of 7 |
| 4b: patch out | `git diff HEAD~1 -- src/gui/TakeLanesPanel.cpp include/TakeLanesPanel.h > LOGS/fix.patch` then `git apply -R LOGS/fix.patch` | `DIFF_EXIT=0`, `REVERSE_EXIT=0` |
| 4b: RED build | `cmake --build build --target zene TakeLanesPanelTest -j4 > LOGS/build-3-red-proof.log 2>&1` | 0 |
| 4b: RED run | `./TakeLanesPanelTest consolidateIsOfferedOnlyWhenTheCompHasSegments > LOGS/test-3-red-proof.log 2>&1` (from `build/tests`) | 1 |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| 4b: GREEN build | `cmake --build build --target zene TakeLanesPanelTest MidiCompLaneGuiTest ItemListButtonsTest ArrangerTakePunchTest ClipConsolidateTest TakeLaneCompTest ItemListPanelTest -j4 > LOGS/build-4-green-proof.log 2>&1` | 0 |
| 4b: GREEN run | `./TakeLanesPanelTest consolidateIsOfferedOnlyWhenTheCompHasSegments > LOGS/test-4-green-proof.log 2>&1` | 0 |
| screenshots from the driven test | `ZENE_GUI_SHOT_DIR=LOGS/ui-shots ./TakeLanesPanelTest consolidateIsOfferedOnlyWhenTheCompHasSegments > LOGS/test-5-shots.log 2>&1` | 0 |
| family run (final) | family command, `LOGS/test-6-family-final.log` | 0 - 7/7 passed |
| GUI harness (socket) | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py <worktree>/build/zene LOGS/shell-shots > LOGS/gui-2-control-shell.log 2>&1` (run from the worktree root; the first attempt from `build/tests` failed to find the script, `GUI_EXIT=2`, log `gui-1-control-shell.log`, and was rerun corrected) | 0 - `PASS: shell control-surface driver (every check held)` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gate-1-feature-check.log 2>&1` | 0 - 8 rows PASS, `RESULT: PASS` |

## Screenshots (the changed entry point, driven through its own widgets)

`TakeLanesPanel::grab()` taken by the test immediately after the real clicks; both images were
opened and inspected this session.

| file | sha256 | shows |
| --- | --- | --- |
| `LOGS/ui-shots/take-lanes-consolidate-off.png` | `c9af85fae11a9a825fb131037cbd0c369f460259e9f181359ab0169df426a549` | a lane added, composite empty: "No comp yet: pick a range and a lane, then Comp." and **Consolidate the comp greyed out**; status "Add lane: done" |
| `LOGS/ui-shots/take-lanes-consolidate-on.png` | `fd86575e34a7f072eeb5a0125856ec95836f69498afa8e19fd40624c534817e1` | the same panel after **Comp** on 0..length/2: "Comp: 1.1.1 to 1.3.4: lane 0" and **Consolidate the comp enabled** |

The socket harness also rendered the running `zene` through `window.screenshot`
(`LOGS/gui-2-control-shell.log`, EXIT=0). The panel is a `QWidget` opened from the track menu,
which the socket has no verb for; that is why the panel state above is captured by the test's
own `grab()`.

## Gates

`LOGS/gate-1-feature-check.log`, EXIT=0: fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS (no new item in these files), file-length PASS, `RESULT: PASS`.

## Files changed

- `src/gui/TakeLanesPanel.cpp`, `include/TakeLanesPanel.h` - fork-NEW (unchanged registration)
- `tests/src/gui/TakeLanesPanelTest.cpp` - registered in `tests/upstream-modifications.txt`
  (new EOF line with the reason for this regression; the file ends with a newline)
- `tests/upstream-modifications.txt` - the one line above
- this report

No command added or changed (`commands_snapshot.json` untouched; the ControlCommandsSnapshot
canary does not move). Undo untouched: the test's comp is one `comp.select` step and one
`control.undo` removes it, which the test asserts. Nothing new runs on the audio thread.

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).** Without the product
  change: `LOGS/test-3-red-proof.log` EXIT=1 (and the first RED run `LOGS/test-1-red.log`
  EXIT=8, `FAIL! ... '!panel.consolidateButton()->isEnabled()' returned FALSE` at the
  lane-but-no-comp row). With it: `LOGS/test-4-green-proof.log` EXIT=0; the full
  `TakeLanesPanelTest` is 12 passed / 1 failed pre-fix and all-green post-fix, and the 7-test
  family passes (`LOGS/test-6-family-final.log` EXIT=0).
- **Deterministic: no wall-clock timing, sleeps or races.** No clock, sleep, thread or
  event-loop wait; it drives `QTest::mouseClick` on the panel's buttons and reads state back
  through `comp.get_state` and `control.undo`. Only injection point is the pre-existing
  `ZENE_GUI_SHOT_DIR` screenshot seam, which asserts nothing.
- **Fix at the cause and complete; every caller and sibling checked.** The rule changed where
  it is computed (`showComposite`), its single caller and the header declaration follow, and
  the click path has no range-less branch. Siblings: clip-menu "Consolidate" always sends a
  range (`ShellCommandMenus.cpp:317-318`), `range.consolidate` is another command, the MIDI
  visibility rule is untouched, and `clip.consolidate` itself is untouched so its documented
  no-range default keeps working (`ClipConsolidateTest` EXIT=0 in the family run).
- **No collateral damage; no new limit.** No serialisation, save format or command schema
  changed; `clip.consolidate` still accepts a missing range for every other caller. The six
  sibling tests in the family all pass.
- **Not an ALREADY-FIXED or FALSE-POSITIVE verdict, so no code citation is owed for one.** The
  REAL evidence is at the top (`TakeLanesPanel.cpp:438`, `:330`, `:208-216` at the base;
  `ControlCommandsConsolidate.cpp:120-138`).

## Other findings

- `TakeLanesPanel::refresh()` returns early when `comp.get_state` fails (the track is gone) and
  leaves the Consolidate button in its last state. Harmless - the panel's other controls are
  stale in the same state and the strip is disabled - and outside this finding, so not changed
  here (same note as the original new-p17-184 report).
- `clip.consolidate`'s no-range form consolidates every unmuted clip of a track. That is its
  documented contract and is used by tests, so it stays; only the button that mislabelled it
  as "the comp" was gated.
