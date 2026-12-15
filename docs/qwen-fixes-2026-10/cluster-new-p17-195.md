FIXED

# Cluster new-p17-195: the folder menu lists folders from the song, not the track's container

**Verdict: FIXED (REAL).** Luna's cause is correct. `addMoveTo()` enumerated
`Engine::getSong()->tracks()` for every track, although folder membership is restricted to the
track's own container.

## Evidence

- `src/gui/TrackFolderMenu.cpp:86` (before the fix): `for (Track* candidate : Engine::getSong()->tracks())`
  — the song's folders are listed for a pattern-store track, and the pattern store's folders are
  never listed.
- The membership rule the menu contradicted: `src/tracks/TrackFolder.cpp:317-321` —
  `TrackFolder::canHold` refuses a child whose `trackContainer()` differs from the folder's
  ("the track is in another track container"). The control command enforces the same gate
  (`src/core/ControlCommandsTrackFolder.cpp:79`), as does the load-time link
  (`src/core/Track.cpp:870-871`, `src/core/TrackContainerFolders.cpp:97`).
- Every caller reaches the same helper: the track operations menu
  (`src/gui/tracks/TrackOperationsWidget.cpp:538`) and the test harnesses both call
  `addTrackFolderMenu(&menu, track)` (`src/gui/TrackFolderMenu.cpp:96`), which builds the
  "Move to folder" submenu in `addMoveTo()` — no other path constructs that submenu.

## The fix (at the cause)

`src/gui/TrackFolderMenu.cpp:86-95`: enumerate `track->trackContainer()->tracks()` instead of
the song's tracks, falling back to the song's list only if the track has no container
(defensive; a live track always has one). One include added (`TrackContainer.h`). No command,
schema, save format or project data changed; no control command added, so no
ControlCommandsSnapshot change. GUI-thread menu construction only — nothing on the audio
thread.

Sibling check: `src/gui/tracks/TrackView.cpp:667,733` already gates drag-and-drop through
`canHold`, so the menu was the only enumeration that ignored the container. `TrackFolderMenu.cpp`
is a fork-NEW file (`tests/fork-sources.txt:2562`), so no `tests/upstream-modifications.txt`
entry is owed; the feature gates confirm this (below).

## Regression test

`tests/src/gui/TrackFolderMenuTest.cpp`, `moveToFolderListsOnlyTheTracksOwnContainerFolders`:
a song folder, a pattern-store folder, a pattern-store instrument track and a song sample track
are made with distinct names. The pattern track's menu must list the pattern folder and not the
song folder; the song track's menu the reverse. The song track's real menu item is triggered and
asserted to join its folder. The pattern track's "Move to folder" submenu is then popped up and
captured (the GUI evidence below). Deterministic: no sleeps, timers or wall clock — synchronous
model assertions after `processEvents()`.

Test matrix:

| Path | Case | Coverage |
| --- | --- | --- |
| normal | song track's menu lists the song folder; triggering it joins it | new test |
| reconfiguration / cross-container | pattern track lists only the pattern folder; song track does not list the pattern folder | new test (both directions) |
| failure | none new: the join still goes through `track.set_folder`/`canHold`, refusal handling unchanged | existing `TrackFolderTest` |
| audio thread | none: GUI-thread menu build only | n/a |
| platforms | `TrackContainer::tracks()` and `Track::trackContainer()` are Qt-version-neutral | n/a |

Note on the pattern folder's construction in the test: it is made by direct construction
(`new TrackFolder(store)`), not `Track::create`, because the factory's post-step creates clips
for existing patterns and a folder's clip is null (`src/tracks/TrackFolder.cpp:275-278` returns
nullptr, dereferenced at `src/core/Track.cpp:1344-1345`). That factory crash is a separate
pre-existing defect, not this finding — recorded under Other findings.

## Commands and EXIT codes (copied from the logs)

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-195.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test only) | `cmake --build build --target TrackFolderMenuTest -j4 > LOG/build-3-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG/test-3-red.log 2>&1` | 8 — `FAIL! ... 'actionIn(&patternMenu, "PatternFolderHere") != nullptr' returned FALSE` (test line 352 in that build; 365 in the final build) |
| GREEN build | `cmake --build build --target TrackFolderMenuTest zene -j4 > LOG/build-4-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG/test-5-green2.log 2>&1` | 0 (13 passed) |
| GUI harness + screenshot | `cd build/tests && ZENE_MOVE_TO_FOLDER_SHOT=LOG/move-to-folder-pattern-track.png ./TrackFolderMenuTest moveToFolderListsOnlyTheTracksOwnContainerFolders > LOG/test-7-gui-shot.log 2>&1` | 0 |
| 4b: save product patch | `git diff -- src/gui/TrackFolderMenu.cpp > LOG/fix.patch` | 0 |
| 4b: reverse | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target TrackFolderMenuTest -j4 > LOG/build-7-proof-red.log 2>&1` | 0 |
| **4b: RED again** | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG/test-8-proof-red.log 2>&1` | **8** — same FAIL at `TrackFolderMenuTest.cpp(365)` |
| 4b: restore | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild restored (incl. family) | `cmake --build build --target TrackFolderMenuTest zene TrackFolderTest DrumRackPanelTest FolderSummaryLaneTest -j4 > LOG/build-8-proof-green.log 2>&1` | 0 |
| **4b: GREEN again** | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG/test-9-proof-green.log 2>&1` | **0** |
| Family run | `cd build/tests && ctest -R '^(TrackFolderMenuTest\|TrackFolderTest\|DrumRackPanelTest\|FolderSummaryLaneTest)$' --output-on-failure > LOG/test-10-family.log 2>&1` | 0 (4/4 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` (unpiped) | 0 — 8/8 PASS, `RESULT: PASS` |

### GUI harness and screenshot

Driven through the changed entry point itself: the test builds the track's real Folder menu with
`addTrackFolderMenu`, finds the "Move to folder" submenu, pops it up with `popup()` and captures
it — first via the control socket's `window.screenshot` with `window=active` when the popup is
the active window, falling back to the popup's own `grab()` on the offscreen platform (which
keeps no active-window bookkeeping; the first attempt captured the main window instead, which I
rejected and re-captured — `LOG/test-6-gui-shot.log` vs `LOG/test-7-gui-shot.log`).

`LOG/move-to-folder-pattern-track.png`, sha256
`ef4b938c877bd7b3b7590806eff90b7d90abcc710228aaed5bf7d2db51b59dca` — I opened the image: it shows
the pattern track's "Move to folder" popup with exactly two entries, "No folder" (checked) and
"PatternFolderHere" — the pattern-store folder, and no "SongFolderHere". Driver command:
`ZENE_MOVE_TO_FOLDER_SHOT=<path> ./TrackFolderMenuTest moveToFolderListsOnlyTheTracksOwnContainerFolders`
from `build/tests`, EXIT=0 (`LOG/test-7-gui-shot.log`).

## Self-check

1. **Fails without the fix, passes with it.** Step 4b above: product patch reversed, rebuild
   EXIT=0, ctest EXIT=8 (`PatternFolderHere` missing from the pattern track's menu); restored,
   rebuild EXIT=0, ctest EXIT=0. The pre-fix RED against untouched product code fails the same
   way (`LOG/test-3-red.log`, EXIT=8).
2. **Deterministic.** No wall-clock timing, sleeps or races: tracks are created synchronously,
   menus inspected in-process, `QCoreApplication::processEvents()` only delivers queued layout.
3. **Complete, at the cause.** The cause was the enumeration source in `addMoveTo()`; both
   directions are fixed by enumerating the track's own container. The only caller chain
   (`addTrackFolderMenu` ← `TrackOperationsWidget`) and the sibling drag path
   (`TrackView::aimAtFolder`/`dropIntoFolder`, already `canHold`-gated) were checked. The
   null-container fallback preserves the old behaviour for a containerless track.
4. **No collateral damage.** No command, schema, save format or project data changed
   (`git diff --stat`: `src/gui/TrackFolderMenu.cpp` +9/-1, test +88). Song tracks see exactly
   the same folder list as before (their container IS the song). Undo stays one honest
   `track.set_folder` step; no control command added. The four-test family passes
   (`LOG/test-10-family.log`).
5. **Not claimed:** ALREADY-FIXED / FALSE-POSITIVE. The pre-existing menu test only ever built
   menus for song tracks, which is why the defect survived it.
6. **Unverified:** no TSan on this box (per brief). The change is GUI-thread only and holds no
   new shared state.

## Other findings

- **Pattern-store folder creation crashes.** `Track::create(Track::Type::Folder, patternStore)`
  segfaults: `finishCreatedTrack` (`src/core/Track.cpp:552-554`) calls
  `createClipsForPattern(numOfPatterns()-1)`, `Track::createClipsForPattern`
  (`src/core/Track.cpp:1341-1346`) dereferences the clip returned by
  `TrackFolder::createClip`, which is `nullptr` (`src/tracks/TrackFolder.cpp:275-278`). The
  same crash hits any track added to the pattern store while a folder is in it
  (`PatternStore::createClipsForPattern`, `src/core/PatternStore.cpp:225-232` walks every
  track). Measured twice this session (`LOG/test-1-red.log`, `LOG/test-2-red.log`, both
  SIGSEGV in `Track::createClipsForPattern`). Not fixed here — outside this finding; the
  regression test avoids the factory path for the pattern folder for this reason.

## Round 2 (reviewer send-back): the listed pattern folder was not joinable

The reviewer was right. Round 1 corrected the LIST, but the menu item invokes
`track.set_folder` (`src/gui/TrackFolderMenu.cpp:81-82`), whose child resolution
(`src/core/ControlCommandsTrackFolder.cpp:107` → `control::resolveTrack`) and destination
resolution (`:69`, and `:97` in the undo `reparent`) both searched only `song->tracks()`
(`src/core/ControlEditSupport.cpp:158`). Reproduction before any round-2 product change:
`track folder menu: track.set_folder refused: no track trk-15 (the song has 15)`, and the
pattern track stayed at the root (LOG2/test-1-red.log:30-34).

### The fix (at the cause)

`src/core/ControlEditSupport.cpp` `resolveTrack()`: search the song first, then the pattern
store, by stable id. Track ids are globally unique across both containers (one counter,
`ProjectIds`), so an id names at most one live track; a song-first search preserves every
existing resolution bit-for-bit, and a pattern-store id now resolves instead of being
refused NotFound. This one change completes all three resolution points of the reported
workflow: the child (`setFolder:107`), the destination (`destinationFolder:69`), and the
undo steps (`reparent:94,97` via `resolveTrack`/`resolveFolder`). One include added
(`PatternStore.h` — `PatternStore` is only forward-declared in `include/Engine.h:42`, so
`findTrackById` on it needed the complete type). No new command, no schema change, no
save-format change. GUI/control-thread only; nothing on the audio thread.

Callers/siblings checked: `resolveTrack` is the shared resolver for the whole track command
family (flags, routing, pin, collapse, state reads in `ControlCommandsTrackFolder.cpp`,
plus `control::trackWithId` in `src/core/ControlTrackCreation.cpp:154-158` and the drag
path in `src/gui/tracks/TrackView.cpp:709-711`). Widening it makes pattern-store folders
reachable by those verbs too, consistently — the same-container gate (`canHold`) still
refuses any cross-container join, so no new mis-resolution is possible. The local
song-only `trackWithId(int)` in `src/core/ControlCommandsTrackLooks.cpp:70-73` is a
file-local helper for the looks commands and is unchanged (outside this finding).

### Test (extended, same function)

`moveToFolderListsOnlyTheTracksOwnContainerFolders` now also triggers the pattern track's
real "PatternFolderHere" menu item and asserts membership, then `control.undo` (back to
root) and `control.redo` (into the folder again) — one honest journal step each way — and
finally takes it back out through a freshly built menu's "No folder" item. The original
list assertions and the song-track trigger are retained.

| Path | Case | Test |
| --- | --- | --- |
| normal | song track joins song folder via its menu item | existing test, retained |
| cross-container / resolution | pattern track joins pattern folder via its menu item; undo/redo move membership both ways; "No folder" exits | extended test (new) |
| failure | unknown id still NotFound; cross-container destination still refused by `canHold` | unchanged code; `TrackFolderTest` family |
| audio thread | none: control-thread resolver only | n/a |

### Commands and EXIT codes (LOG2 = `.../new-p17-195.r2/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (extended test) | `cmake --build build --target TrackFolderMenuTest -j4 > LOG2/build-1-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG2/test-1-red.log 2>&1` | 8 — `refused: no track trk-15`, `parentFolder(): <null>` vs expected folder (line 387) |
| GREEN build | `cmake --build build --target TrackFolderMenuTest zene -j4 > LOG2/build-3-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG2/test-2-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target TrackFolderTest DrumRackPanelTest FolderSummaryLaneTest ControlEditCommandsTest -j4 > LOG2/build-6-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R '^(TrackFolderMenuTest\|TrackFolderTest\|DrumRackPanelTest\|FolderSummaryLaneTest\|ControlEditCommandsTest)$' --output-on-failure > LOG2/test-3-family.log 2>&1` | 0 (5/5) |
| GUI harness + screenshot | `cd build/tests && ZENE_MOVE_TO_FOLDER_SHOT=LOG2/move-to-folder-pattern-track.png ./TrackFolderMenuTest moveToFolderListsOnlyTheTracksOwnContainerFolders > LOG2/test-4-gui-shot.log 2>&1` | 0 |
| 4b: save round-2 product patch | `git diff -- src/gui/TrackFolderMenu.cpp src/core/ControlEditSupport.cpp > LOG2/fix.patch` | 0 |
| 4b: reverse | `git apply -R LOG2/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target TrackFolderMenuTest -j4 > LOG2/build-7-proof-red.log 2>&1` | 0 |
| **4b: RED again** | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG2/test-5-proof-red.log 2>&1` | **8** — same refusal at line 387 |
| 4b: restore | `git apply LOG2/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target TrackFolderMenuTest zene TrackFolderTest ControlEditCommandsTest -j4 > LOG2/build-8-proof-green.log 2>&1` | 0 |
| **4b: GREEN again** | `cd build/tests && ctest -R '^TrackFolderMenuTest$' --output-on-failure > LOG2/test-6-proof-green.log 2>&1` | **0** |
| Family (final binary) | `ctest -R '^(...)$' > LOG2/test-7-family-final.log 2>&1` | 0 (5/5) |
| Gates | `python3 .../qwen/feature_check.py <worktree> > LOG2/gates-1.log 2>&1` (unpiped) | 0 — 8/8 PASS, `RESULT: PASS` |

Screenshot (round 2): `LOG2/move-to-folder-pattern-track.png`, sha256
`12f9b9a5e4abc865868a2761328dd06dcff02ad987c9ebd415dc900930dd7052` — I opened it: the pattern
track's "Move to folder" popup lists "No folder" and "PatternFolderHere" (both shown checked
at capture: the popup was built after the test's join/undo/redo/"No folder" sequence, and the
captured actions carry their checked state). No "SongFolderHere". The membership itself is
asserted in-process by the test (join, undo to root, redo into folder, exit via "No folder").

### Round-2 self-check

1. **Fails without the fix, passes with it.** RED EXIT=8 with the refusal quoted above, both
   before the round-2 fix and again with the product patch reversed (4b); GREEN EXIT=0
   restored. The list assertions alone would pass with only the round-1 fix — the new
   trigger assertions are what pin the resolution.
2. **Deterministic.** No sleeps/timers/wall clock; synchronous menu triggers and journal
   `control.undo`/`control.redo` calls, model state asserted after `processEvents()`.
3. **Complete.** Child, destination and undo re-resolution all go through the one widened
   resolver; the sibling folder verbs share it; `canHold` still gates cross-container
   joins. Song-first order keeps every previous resolution identical.
4. **No collateral damage.** No command/schema/save change; the NotFound message text is
   unchanged for unknown ids. Five-test family passes (`LOG2/test-7-family-final.log`).
   `src/core/ControlEditSupport.cpp` is fork-NEW (`tests/fork-sources.txt:2071`), so no
   upstream-modifications entry is owed — gates PASS (8/8).
5. **Not claimed:** ALREADY-FIXED / FALSE-POSITIVE.
6. **Unverified:** no TSan on this box; the change is control-thread only, holding no new
   shared state. The pattern-store folder factory crash from round 1 remains (Other
   findings, unchanged).
