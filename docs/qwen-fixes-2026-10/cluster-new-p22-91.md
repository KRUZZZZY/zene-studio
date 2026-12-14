FIXED

Cluster new-p22-91: saved selection does not validate implicitly selected clips
(`src/gui/ControlCommandsViewMemory.cpp`, `selection.save`).

## Verdict and cause

REAL, reproduced end to end before the fix, now FIXED.

- `saveSelection` took the implicit clips from `selectedClips()` (`src/gui/ControlCommandsViewMemory.cpp:350`
  after the fix; `:332` before) and only validated them on the explicit path:
  `if (given && firstUnknownClip(...))` refused an unknown id only when the caller passed
  `'clips'` (before-fix `:343-346`). With `'clips'` omitted, whatever `selectedClips()`
  returned was stored verbatim.
- `selectedClips()` (`:92-104`) returns the arranger's selected `ClipView`s, or - when the
  arranger has none / there is no arranger - the control surface's selected clip id
  (`selectedClipId()`, a plain stored string in `src/core/ControlEditSupport.cpp:260-268`).
  `clip.select` validates the id when it is set (`src/core/ControlCommandsClip.cpp:541`),
  but `clip.delete` never clears the surface selection (`registerClipDelete`,
  `src/core/ControlCommandsClip.cpp:380-461` - search its handler: no `selectClip` call),
  so after selecting a clip and deleting it, the surface id names nothing and the implicit
  save persisted that dead id into the project's `<view-memory>` selections.
- The GUI test below asserts that precondition directly on the real interface:
  `control::selectedClipId()` still equals the deleted clip's id after `clip.delete`
  (`tests/src/gui/ArrangerKeysNavigatorTestParts1.h:184` ff.), which held in both the RED
  and GREEN runs (the failure came later, at the persistence assertion).

## Fix (smallest, at the cause)

`src/gui/ControlCommandsViewMemory.cpp`:

- New `liveClipIds()` (`:331-341`): the ids that still `resolveClip()`, in order - the same
  filter `applySelection` already applies when a saved selection comes back (`:397-403`).
- New `clipsForSave()` (`:346-370`) holds the per-path policy (extracted so `saveSelection`
  stays within the CCN ratchet - see the submit-check note below): the non-string item refusal
  applies to both paths, given ids are refused `NotFound` naming the first unknown
  (`firstUnknownClip`, `:363-367`), and implicit ids are filtered through `liveClipIds`
  (`:357-361`).
- `saveSelection` (`:372-389`) takes its clips from `clipsForSave(...)` (`:381`) before the
  existing "nothing is selected" refusal (`:382-385`) and before the entry is built (`:386`).
  Drop (not reject) on the implicit path, by design:
  - an implicit id was never named by the caller, who cannot fix a typo they did not make;
  - a stale surface id must behave exactly like an empty surface selection, which already
    saves a range-only selection (the established behavior `aSavedSelectionComesBack` relies
    on) and refuses with `Refused` when there is no range either;
  - rejecting would let invisible stale state veto an otherwise valid range-only save.
- The explicit path's outcome is untouched: a given id naming no clip is still refused
  `NotFound` naming it (now inside `clipsForSave`, `:363-367`), covered by the pre-existing
  `CustomAccessTest::aClipIdThatNamesNoClipIsRefusedByTheValidator`, which still passes.
- No new/changed control command, no description/schema change (the snapshot canary does not
  move), no audio-thread, undo or persistence-format change: a saved entry is byte-identical
  to before when every implicit id is live (the filter is then the identity), and
  old projects load exactly as before. `liveClipIds` is pure `resolveClip` lookups on the
  control thread, like the existing `firstUnknownClip`/`applySelection` filters.

## Siblings checked

- `selectedClips()` has exactly one caller (`saveSelection` via `clipsForSave`, `:381`). Its
  arranger branch ids come from live `ClipView`s, so the filter is a no-op there; the fallback
  surface id is the only stale source, and it is now filtered.
- `applySelection` (`:391` ff.) already drops clips that no longer resolve (`:397-403`) and
  reports `missing`; save and apply now agree (neither persists/resurrects a dead id silently
  as if live - save drops before persisting, apply drops before selecting).
- Sibling commands the completion check names (the `arrangement.*` family in the arranger
  command files): none of them reads or writes `ViewMemory` selections, so none is affected
  by this change - `arrangement.scroll`, `arrangement.zoom` (+`zoom_back`/`zoom_forward`/
  `zoom_toggle`), `arrangement.navigator`, `arrangement.fit_tracks` and
  `arrangement.ruler_lanes` move or draw the view; `arrangement.set_tool`,
  `arrangement.modes` and `arrangement.modifier_tools` set tool state;
  `arrangement.nudge` moves the selected clip through `clip.move` (resolving it first);
  `arrangement.next_transient` moves the play position. The two that touch selection:
  `arrangement.select_clip` (`src/gui/ControlCommandsArrangerView.cpp:407-428`) chooses the
  next/previous clip on the current clip's track and applies it through `window.select`
  resolved by id (`:427`) - it never writes the control surface's `selectedClipId` and never
  persists anything, so a stale id cannot enter through it; `arrangement.get_state` only
  *reports* selection flags / `selected_clip` (`src/core/ControlCommandsArrangementState.cpp:98-108`,
  read-only snapshot), so it may display a stale id but cannot store one - and the save path
  no longer trusts it. All are consistent with the fix as-is; the full
  ArrangerKeysNavigator family (which drives these) passes.
- Other `selectedClipId()` consumers resolve before use and refuse typed, e.g. the notes
  fallback resolves via `resolveMidiClip` (`src/core/ControlCommandsNotes.cpp:501-510`);
  `clip.select` validates on set (`src/core/ControlCommandsClip.cpp:541`). Leaving
  `clip.delete` not clearing the surface selection is deliberate scope: clearing there would
  not cover staleness from undoing a clip creation or a project reload, whereas filtering at
  the persistence point covers every source. (Noted under Other findings.)

## Regression tests

Core (headless, public commands only), `tests/src/core/CustomAccessTestParts2.h:96`
`CustomAccessTest::anImplicitlySelectedClipThatNoLongerExistsIsNotSaved`
(declared `tests/src/core/CustomAccessTest.cpp:177`; placed in Parts2 because Parts1 is at the
500-code-line ratchet - its first placement there tripped the file-length gate, see below):

- normal path: `clip.add` + implicit-path `clip.select`, then `selection.save` with no
  `'clips'` and no range saves the live clip id;
- failure path: `clip.delete` the selected clip, implicit `selection.save` with no range is
  `Refused` ("nothing is selected"), the selection count is unchanged and no entry named for
  the probe exists in `selection.list`;
- reconfiguration path: with a range set, the same stale implicit save succeeds range-only
  (`clips` empty, `captures` contains `range` and not `clips`), then is removed;
- cleanup restores an empty range and an empty surface selection for later slots.
  No sleeps, clocks or threads: the staleness is created synchronously by the delete command.

GUI (real interface), `tests/src/gui/ArrangerKeysNavigatorTestParts1.h:184`
`ArrangerKeysNavigatorTest::savingAStaleSelectionThroughTheWindowMenuSaysSo`
(declared `tests/src/gui/ArrangerKeysNavigatorTest.cpp:301`):

- selects a clip in the real arranger (`arrangerkeys::selectClip`) and on the surface
  (`clip.select`), deletes it (`clip.delete`), asserts the surface still names it, then
  triggers the Window menu's own **Save the Selection...** entry
  (`installWorkspaceMenus`, `src/gui/WorkspaceMenus.cpp:158`), fills the form's Name field,
  and runs it (`CommandForm::accept`);
- asserts nothing named `stale-probe` was stored, the run was refused `Refused`, and the form
  stayed open showing "nothing is selected: select clips or a range first" - the visible
  state captured in the screenshot below.

## GUI proof

Screenshot: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-91.r1/logs/shots/stale-selection-refused.png`
(sha256 `4236a7973269c259238ee5fb198738abc2b4112c3226593a9096abc64bc62237`, opened and checked
this session). It shows the Save-the-selection form the Window menu entry opened, Name filled
with `stale-probe`, the refusal line "nothing is selected: select clips or a range first" and
Run/Cancel - i.e. the state the fix changes (before the fix the form accepted and closed,
persisting the dead id; the RED run's failure is exactly the stored-entry assertion).
Produced by the GUI test's `captureForm` helper: `window.screenshot` with `window=active`
first, `QWidget::grab()` fallback if the offscreen platform reports no active window; only
when `ZENE_SHOT_DIR` names the directory, so a plain train run writes nothing.
Driver command (exit 0, log `test-14-4b-fixed.log` on the final code; the identical picture, same sha256, was first produced in `test-11-final-family-shots.log`):
`cd build/tests && ZENE_SHOT_DIR=<logs>/shots ctest -R '^(CustomAccessTest|ArrangerKeysNavigatorTest|ControlViewMemoryNoSongTest|ControlEditCommandsTest|CommandFormTest)$' --output-on-failure`

## Commands and EXIT codes (all output in the run log folder)

Builds `-j4`; ctest run from `build/tests` only. Log names under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-91.r1/logs/`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (core test, unfixed) | `cmake --build build --target CustomAccessTest -j4` | 0 | `build-01-red-core.log` |
| RED run (core) | `ctest -R '^CustomAccessTest$' --output-on-failure` | 8 | `test-02-red-core.log` - only the new test fails: `FAIL! ... anImplicitlySelectedClipThatNoLongerExistsIsNotSaved() '!stale.ok' returned FALSE. (a stale implicitly selected clip was saved as a selection)`; Totals 26 passed, 1 failed |
| RED build (GUI test, unfixed) | `cmake --build build --target ArrangerKeysNavigatorTest -j4` | 0 | `build-03-red-gui.log` (after `build-02-red-gui.log` EXIT=2, a `QPixmap::save` overload error in the new test helper, fixed to the `"PNG"` literal form) |
| RED run (GUI) | `ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure` | 8 | `test-03-red-gui.log` - only the new test fails: `FAIL! ... savingAStaleSelectionThroughTheWindowMenuSaysSo() '!stored' returned FALSE. (saving through the Window menu persisted the deleted clip)`; Totals 22 passed, 1 failed |
| GREEN build | `cmake --build build --target zene CustomAccessTest ArrangerKeysNavigatorTest -j4` | 0 | `build-04-green.log` |
| GREEN run | `ctest -R '^(CustomAccessTest\|ArrangerKeysNavigatorTest)$' --output-on-failure` | 0 | `test-04-green.log` |
| GREEN + screenshot | `ZENE_SHOT_DIR=<logs>/shots ctest -R '^ArrangerKeysNavigatorTest$' --output-on-failure` | 0 | `test-05-green-shots.log`; writes `shots/stale-selection-refused.png` |
| 4b revert | `git diff -- src/gui/ControlCommandsViewMemory.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 | - |
| 4b unfixed build/run | build both tests; `ctest -R '^(CustomAccessTest\|ArrangerKeysNavigatorTest)$'` | build 0 (`build-09-4b-unfixed.log`), run **8** (`test-10-4b-unfixed.log`): both new tests FAIL as above, every other slot passes (26+22 passed) | |
| 4b reapply | `git apply <logs>/fix.patch` | 0 | - |
| 4b fixed build/run | build `zene` + both tests; same ctest | build 0 (`build-10-4b-fixed.log`), run **0** (`test-11-final-family-shots.log`, 100% of 5) | |
| Family run | `ctest -R '^(ControlViewMemoryNoSongTest\|ControlEditCommandsTest\|CommandFormTest)$' --output-on-failure` | 0 | `test-08-family.log` - 100% of 3 (selection/location no-song, other selection.save callers, the command form) |
| Gates (1st) | `python3 .../feature_check.py <worktree>` | 1 | `gates-01.log` - only FAIL: file-length NEW over 500 for `CustomAccessTestParts1.h` (512) and `ArrangerKeysNavigatorTest.cpp` (510), caused by my additions |
| Fix the length | core test moved Parts1->Parts2; GUI-test includes moved from `ArrangerKeysNavigatorTest.cpp` into its Parts1 header; declaration comment trimmed to one line | - | rebuild `build-08-moved.log` EXIT=0, rerun `test-09-moved.log` EXIT=0 |
| Gates (final) | `python3 .../feature_check.py <worktree>` | 0 | `gates-02.log`, re-run after the 4b cycle as `gates-03-final.log`: PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item); RESULT: PASS |
| Submit check (1st) | `python3 .../submit_check.py <worktree> new-p22-91` | 1 | `submit-01.log` - PASS commits/report/tests/clean tree; FAIL gates: `complexity NEW: new function over target: lmms::saveSelection@343-373 (CCN 11)` - the first fix's extra branch pushed `saveSelection` from the limit to 11 |
| CCN refactor | policy extracted from `saveSelection` into `clipsForSave()` (`ControlCommandsViewMemory.cpp:346-370`), outcomes unchanged; rebuild + family ctest | build 0 (`build-11-refactor.log`), run 0 (`test-12-refactor-green.log`, screenshot refreshed, same sha256) | |
| 4b redo (final code) | `git diff HEAD^ -- src/gui/ControlCommandsViewMemory.cpp > fix.patch && git apply -R fix.patch`, rebuild, ctest; then `git apply fix.patch`, rebuild | unfixed run **8** (`test-13-4b-unfixed.log`, both new tests FAIL only), fixed run **0** (`test-14-4b-fixed.log`, 100% of 5) | |

Notes: an early `ctest --test-dir build/tests` attempt was refused by the bunny-guard
("run ctest from <lane>/build/tests", EXIT=97, `test-01-red-core.log`); all reported ctest
runs are from `build/tests` with the workdir set there. `QT_QPA_PLATFORM=offscreen` was
already in the environment; `LMMS_PLUGIN_DIR` was never set.

Registration: no new files. Every changed file was already listed
(`src/gui/ControlCommandsViewMemory.cpp`, `tests/src/core/CustomAccessTest.cpp` + `Parts2.h`,
`tests/src/gui/ArrangerKeysNavigatorTest.cpp` + `Parts1.h` are all in
`tests/fork-sources.txt` / `tests/all-sources.txt`; the fork-sources and all-sources-reproduce
gates pass), so no list-file change was needed.

Test matrix vs. the brief: normal path (live implicit save) covered; failure (stale implicit
save refused, nothing persisted) covered; exhaustion/reconfiguration (range-only save with the
stale id dropped; explicit dead id still `NotFound` by the pre-existing test; 99-entry and
replace-false paths untouched and exercised by the existing CustomAccess slots, all passing);
audio-thread constraints (none added - no realtime code touched); supported platforms (the
change is platform-neutral C++/Qt; the GUI test is in the existing GUI test binary that
already runs offscreen on this host).

## Other findings

- `clip.delete` (and clip creation undo) leaving `selectedClipId()` stale is now harmless for
  persistence, but other readers still see a dead id in `arrangement.get_state`
  (`selected_clip`, `src/core/ControlCommandsArrangementState.cpp:108`) until something else
  is selected. Not changed here: it is interface state, the finding is scoped to the saved
  selection, and every mutating consumer resolves it first. Worth a separate look if a
  consumer that trusts it without resolving appears.

## Self-check

- Verdict REAL with evidence: cause at `src/gui/ControlCommandsViewMemory.cpp` (before-fix
  `:332`/`:343`, after-fix `:350`/`:365`) plus `ControlEditSupport.cpp:260-268` (unvalidated
  stored string) and `ControlCommandsClip.cpp:380-461` (delete does not clear it). RED runs
  above show the dead id persisted through both the command and the Window menu.
- Regression test fails without the fix, passes with it (submit-check ?1): final 4b cycle on
  the committed code - `test-13-4b-unfixed.log` EXIT=8 (revert via `git apply -R fix.patch`:
  both new tests FAIL, every other slot passes) vs `test-14-4b-fixed.log` EXIT=0 (reapplied:
  100% of the 5-test family). The same cycle was run on the pre-refactor fix first
  (`test-06-4b-unfixed.log` EXIT=8 / `test-07-4b-fixed.log` EXIT=0).
- Deterministic, no wall-clock/sleeps/races (?2): staleness is produced synchronously by the
  product's own `clip.delete` command after a validated `clip.select` - the seam is the
  delete not clearing the surface selection, asserted as a precondition
  (`control::selectedClipId() == id` after the delete). No timestamps are injected because
  none are read; the GUI test uses `processEvents()` only to flush view creation, as the
  neighboring tests in the same file do.
- Fix at the cause and complete (?3): the filter sits in `saveSelection`'s clip policy
  (`clipsForSave`, `ControlCommandsViewMemory.cpp:346-381`), the only caller of
  `selectedClips()`; `applySelection` already dropped dead ids at `:397-403` and now agrees
  with save. Sibling `arrangement.*` commands named by the completion check are dealt with
  one by one under "Siblings checked" above - none touches `ViewMemory` (there is no
  `ViewMemory` reference in those two files), `arrangement.select_clip` resolves through
  `window.select` and persists nothing, and `arrangement.get_state` only reports. No control
  command added or reworded; no realtime/undo behavior changed (the filter is control-thread
  `resolveClip` lookups, like `firstUnknownClip`).
- No collateral damage (?4): live implicit saves are byte-identical (the filter is the
  identity when every id resolves, asserted by the live-clip case in the core test); the
  explicit path's outcomes are unchanged (non-string `InvalidArgs`, unknown `NotFound`, both
  pre-existing tests pass); old projects/saved selections load exactly as before - no format
  change, and a previously persisted dead id in an old project is still handled by
  `applySelection`'s existing drop. The only behavioral tightening is on the implicit path,
  which now drops ids that legitimately name no clip - no legitimate caller depends on
  persisting a dead id. CustomAccess, ArrangerKeysNavigator, ControlViewMemoryNoSong,
  ControlEditCommands and CommandForm families: 100% of 5 in the final run.
- ALREADY-FIXED / FALSE-POSITIVE evidence (?5): not applicable - verdict is FIXED (REAL bug,
  reproduced RED on this branch before the change, see the RED rows above).
- Gates: `feature_check.py` EXIT=0 all PASS (`gates-03-final.log`); its first file-length
  FAILs were fixed by moving test code into the existing Parts files, and the submit check's
  CCN-11 FAIL on `saveSelection` was fixed by extracting `clipsForSave` - no limit or
  baseline was touched in either case.
- GUI proof: real Window-menu entry driven, refusal state screenshotted and opened
  (`shots/stale-selection-refused.png`, sha256 above - unchanged by the CCN refactor, which
  is outcome-identical), driver command EXIT=0 in `test-14-4b-fixed.log`.
- `git status` clean after the commit (report committed with the fix).
