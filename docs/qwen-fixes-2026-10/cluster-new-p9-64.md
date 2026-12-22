FIXED

# cluster new-p9-64 - a cyclic folder-parent chain can hang folder traversal

## Verdict: REAL (the loader accepted a cycle on one path)

`insideFolder` (src/core/ControlCommandsTrackFolderShared.h:69-76) walks `parentFolder()` until null, so it terminates only on an acyclic relation. The finding's precondition ("the loader accepts a cycle") held on one path:

- The post-load pass `TrackContainer::resolveTrackFolders` (src/core/TrackContainerFolders.cpp:97) already gates the link through `TrackFolder::canHold` (src/tracks/TrackFolder.cpp:244-265), as does the control command (src/core/ControlCommandsTrackFolder.cpp:79).
- `Track::loadTrack` (src/core/Track.cpp, the `folder` attribute block near the end) finished the link itself WITHOUT `canHold` whenever the named folder already existed. That is the checkpoint-restore path, and a project file whose track names its own id. Result: `setParentFolder(self)` or a descendant became its own parent.
- Evidence it hangs: the regression test, run without the fix, never returned. The stack was `TrackFolder::routingOwner` <- `TrackFolder::childLinked` <- `Track::loadTrack` (test-red-1.log, test-red-2.log). `insideFolder`, `FolderSummary.cpp:43`, `TrackContainerView.cpp:319` and `TrackView.cpp:253` walk the same chain.

## Fix (at the cause)

src/core/Track.cpp: new file-local `loadableParentFolder(Track*, int)` returns the named folder only if it exists and `canHold(track)` accepts it, else nullptr (container root, like a dangling id). `loadTrack` calls it instead of the bare lookup. This is a helper so `loadTrack` gains no complexity (its gate baseline is CCN 23). No control command added, nothing on the audio thread, no saved-format change: acyclic files load exactly as before (canHold only refuses self / same-ancestor / other-container links).

`insideFolder` itself is unchanged: with the loader closed, the chain is acyclic by the same invariant `canHold`, `routingOwner` and the other walkers already rely on.

## Regression test

tests/src/core/TrackFolderTest.cpp `aFolderCycleIsNotBuiltByLoadingOneTrack` (deterministic, no timing): re-loads an outer folder as a child of its own child, and a folder as its own parent, then asserts every parent chain ends within 2 steps.

Logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-64.r2/logs/

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target TrackFolderTest -j4` (build-1.log) | 0 |
| RED run (no fix) | `cd build/tests && ctest -R TrackFolderTest --output-on-failure` (test-red-1.log) | 8 (hung 300 s, "Subprocess aborted") |
| GREEN build | same target (build-2.log) | 0 |
| GREEN run | `ctest -R TrackFolderTest` (test-green-1.log) | 0, 1/1 passed |
| 4b revert | `git diff -- src/core/Track.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build reverted | build-3.log | 0 |
| 4b run reverted | `ctest -R TrackFolderTest` (test-red-2.log) | 8 (test function timed out, `aFolderCycleIsNotBuiltByLoadingOneTrack`) |
| 4b reapply | `git apply fix.patch` | 0 |
| 4b build / run restored | build-4.log / test-green-2.log | 0 / 0 (100% passed) |

The other 12 functions of the family (including `aFolderCycleIsRefusedNotBuilt`, `refusesSelfAndCycles`) passed in the green run.

## Gates

`feature_check.py` could not run: its baseline step runs `git -C .../gate-baselines/tree checkout -q --detach <sha>`, and the lane guard refused it ("bunny-guard: ... is not allowed in a Bunny lane"), exit 1 (gates-1.log). I did not work around it. Manual checks: Track.cpp and TrackFolderTest.cpp are both inherited files; I added entries for both to tests/upstream-modifications.txt (file ends with a newline). No new files. `loadTrack` has one fewer branch (the ternary moved into a CCN-3 helper); the file grew by ~20 lines (baseline 664 for Track.cpp in file-length-baseline-all.tsv; the file was already over it per tests/QA-GATES.md, so the length gate may flag it - unverified).

## Self-check
- Reverted/restored: RED EXIT=8 without the fix (test-red-2.log, hang then QFATAL "Test function timed out"), GREEN EXIT=0 with it (test-green-1.log, test-green-2.log). Table above.
- Deterministic: no clocks, sleeps or threads. It drives `Track::loadSettings` on in-memory elements with fixed ids; the only time-related thing is QtTest's own watchdog, which only fires when the bug is present.
- Complete: callers of the parent link are `Track::setParentFolder` (Track.cpp:455, used by the control command after `canHold` at ControlCommandsTrackFolder.cpp:79, and by undo `reparent`, which targets a state that already held), `TrackContainer::resolveTrackFolders` (canHold at TrackContainerFolders.cpp:97), and `Track::loadTrack` (the one that skipped it; now gated). Other readers (insideFolder, FolderSummary.cpp:43, TrackContainerView.cpp:319, TrackView.cpp:253) only walk the chain and are safe once it is acyclic.
- No collateral damage: `canHold` refuses only self, a link that would close a cycle, and another container; a normal acyclic folder attribute links exactly as before (existing family tests `membershipAndModeSurviveASaveAndReopen`, `everyFolderFieldResetsOnAbsence`, `danglingFolderIsRepaired`, `aFolderCycleIsRefusedNotBuilt` pass). A refused link leaves the track at the root, the same outcome as a dangling id. Saved format unchanged.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.
- Gate row FAIL in submit_check: `feature_check.py` is refused by the lane's git guard (checkout of its baseline tree), exit 1, not a defect in this change; gates-1.log and submit-1.log.

Delegation: Haiku ran the RED build/test, and the GREEN build/test plus the 4b revert/reapply cycle; I checked the final diff and the green log myself.

## Other findings
- `insideFolder` is duplicated in src/core/FolderSummary.cpp:41 (a private copy of the same walk).
- The gate script (`feature_check.py`) is refused by the lane's own git guard (see Gates).
