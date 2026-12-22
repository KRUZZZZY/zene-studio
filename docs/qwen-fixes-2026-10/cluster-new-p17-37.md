FIXED

# cluster new-p17-37 — Visibility sets may retain deleted track ids

## Finding
`src/core/ControlCommandsTrackFolderSets.cpp` (finding's line 108, historical):
track ids are validated when a set is saved, but nothing removes them when a
member track is later deleted. `track.visibility_set_list` then reports (and
counts) a track that no longer exists: its membership and `track_count` still
include the deleted track. Suggested fix: prune deleted ids or filter/report
stale members when listing.

## Verdict
REAL. Confirmed on this branch: `setState` reported `set.trackIds` verbatim
(`src/core/ControlCommandsTrackFolderSets.cpp:85-93` before the fix) and the
list handler iterated the stored sets unchecked (was line 476); no deletion
path prunes `m_visibilitySets` (`TrackContainer::removeTrack`,
`src/core/TrackContainer.cpp:336-366`, never touches the sets). Dead ids arise
both from `track.remove` and from loading a project whose sets name tracks the
file no longer holds (`loadVisibilitySetState` only drops unparseable tokens,
`src/core/TrackContainerFolders.cpp:153-176`).

## Fix
Filter at report time; keep the stored definition intact.
- `src/core/ControlCommandsTrackFolderSets.cpp` — new `liveTrackIds(song, ids)`
  keeps only ids `song->findTrackById` resolves. `setState` (the list's only
  formatter) now reports the live subset and its count. `track.visibility_set_remove`
  reports the same live subset; its recorded undo step and `__transaction`
  before/inverse still carry the full stored definition, so undo restores it
  exactly. The registered descriptions of `track.visibility_set_list` and
  `track.visibility_set_remove` now state the live-members behaviour.
- `docs/CAPABILITIES-0.3.0.md` and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` — the two rows /
  descriptions carry the same corrected wording; the command id set is
  unchanged (no command added).

Why filtering instead of pruning/rewriting the stored sets: the stored
definition is load-bearing. Undoing `track.remove` recreates the track under
the same stable id (`journalTrackRemoval` in
`src/core/ControlStructuralSupport.cpp:268-310` restores the captured XML, id
included), and the existing slot `staleTrackIdsUseUndoForReplaceAndRemoveInverse`
relies on dead ids surviving in the definition so a replace/remove inverse
restores the exact prior state. Pruning would silently break that round trip;
the finding's "filter and report stale members when listing" arm is what is
implemented. `wipeTracks` also preserves the sets across a journal-restore
clear (`src/core/TrackContainer.cpp:151-171`) by design, which is consistent
with keeping dead ids in stored data.

Siblings checked and left consistent:
- Save path `saveSet` already refuses unresolvable ids (`resolveTrack` per
  entry, `ControlCommandsTrackFolderSets.cpp:142-154`); its reply uses the
  freshly validated ids, so no change needed there.
- `setState` was the list's only caller-side formatter; `visiblityState` in the
  GUI menu only reads set names (`src/gui/VisibilitySetMenu.cpp:92-123`), so
  the menu is unaffected.
- Unknown `track.visibility_set_save` remains refused for dead ids; nothing
  else reads stored `trackIds` for reporting (grep `visibilitySets()` /
  `setState` — only the list builds report objects).

## Regression test
New slot `deadTrackIdsAreNotReportedAsSetMembers` in
`tests/src/core/TrackFolderTest.cpp` (registered target `TrackFolderTest`,
`tests/CMakeLists.txt:1393`), plus helper `listedSet`:
- save a two-member set via `track.visibility_set_save`;
- delete one member via `track.remove`, assert `findTrackById` is null;
- `track.visibility_set_list` must then report `track_count == 1`, one member
  (the survivor), no dead id — while the stored definition still holds both ids;
- `track.visibility_set_remove` must report `track_count == 1` without the dead id.
Deterministic: no timing, sleeps, or randomness; commands driven through
`ControlRegistry::instance()->invoke` with `setReady(true)` set in `initTestCase`.

## Commands and EXIT codes (all logs in the run log folder)
- Baseline (pre-change): `cmake --build build --target TrackFolderTest -j4` EXIT=0;
  `ctest -R TrackFolderTest --output-on-failure` EXIT=0 (1/1 passed).
- RED (test added, no fix): build EXIT=0; `ctest -R TrackFolderTest
  --output-on-failure` EXIT=8 — new slot failed:
  `Compared values are not the same. Actual (track_count): 2 Expected (1)`.
- GREEN (with fix): build EXIT=0; `ctest -R TrackFolderTest
  --output-on-failure` EXIT=0; after re-applying the patch and rebuilding
  `TrackFolderTest zene`, EXIT=0 again.
- Revert proof (procedure 4b): `git diff -- src/core/ControlCommandsTrackFolderSets.cpp
  > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0;
  `ctest -R TrackFolderTest --output-on-failure` EXIT=8 (new slot fails without
  the fix); `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0; retest EXIT=0.
- Siblings: built `VisibilitySetMenuTest` and `ControlSuccessPathsTest` EXIT=0.
  `VisibilitySetMenuTest` passed. `ControlSuccessPathsTest` first failed 3
  unrelated slots (`controller.template_save` write under
  `~/Documents/Zene Studio/...` missing; two `QDir().mkpath` failures) sharing
  the real HOME with other lanes; re-run with an isolated HOME passed EXIT=0
  (`test-7-sibling-home-isolated.log`).
- Gates: `feature_check.py` EXIT=0 — all 8 gates PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length), final run after registration entries.
- TSan: not run (local TSan does not run on this box, per brief). No
  audio-thread code touched: the change is in control-command handlers
  (`findTrackById` takes the read lock it already takes elsewhere) and one
  control-thread helper; nothing allocates/locks on the audio thread, undo
  remains one recorded step, and no control command was added.

## Registration
- `tests/src/core/TrackFolderTest.cpp` — regression slot (appended entry).
- `src/core/ControlCommandsTrackFolderSets.cpp` — live-membership reporting
  (appended entry; file is fork-NEW source, listed for this change).
- `docs/CAPABILITIES-0.3.0.md`,
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` — wording
  mirrors (appended entries).

## Self-check
- REAL with evidence: yes — RED shows the dead id reported before the fix
  (track_count 2), and the diff is confined to the reporting layer.
- Regression test fails without / passes with: yes — proved by the 4b revert
  sequence above (EXIT=8 without, EXIT=0 with).
- Cause-level fix, siblings checked: list formatter, remove reply, save reply,
  GUI menu, undo definitions — all inspected; only reporting changed.
- No collateral: stored definitions, saved project bytes, undo steps, and
  command ids unchanged; old projects load as before (dead ids in files still
  load, now filtered from reports); no new limits.
- Realtime/undo/commands: control thread only; one undo step preserved; no new
  commands; snapshot id set unchanged.
- Gates: feature_check EXIT=0, all PASS. No test weakened; no skip added.
- `git status` clean after commit (report + product + registration in one commit).

## Other findings
- `ControlSuccessPathsTest` fails when HOME is shared/missing its
  `Documents/Zene Studio` tree (concurrent-lane HOME pollution in this run);
  it passes with an isolated HOME. Pre-existing, not touched by this change.
