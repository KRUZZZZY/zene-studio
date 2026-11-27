ALREADY-FIXED

# Cluster new-p14-40: slide edits do not mark the project modified

## Verdict

ALREADY-FIXED on this branch. Both slide verbs mark the song modified; no product change is needed.

## Evidence (read this session)

| what | where |
|---|---|
| `publishSlideEdit` calls `clip->dataChanged()`, mirrors link groups, then `markProjectEdited()` | `src/core/ControlCommandsNoteSlide.cpp:87-92` |
| `note.slide_set` calls it only when the flag actually changes | `src/core/ControlCommandsNoteSlide.cpp:118-122` |
| `note.slide_clear` calls it when `cleared > 0` | `src/core/ControlCommandsNoteSlide.cpp:196-197` |
| `markProjectEdited(bool changed = true)` calls `Song::setModified()` | `src/core/ControlNoteShared.cpp:80-87` (`setModified()` at `:86`) |
| the fix landed with commit `b663f21b0c` "every note edit that changes state marks the project modified (new-p17-14)"; found by `git log -S"markProjectEdited();" -- src/core/ControlCommandsNoteSlide.cpp` | `docs/qwen-fixes-2026-10/cluster-new-p17-14.md` |
| existing regression test: `note.slide_set` and `note.slide_clear` each leave the project dirty | `tests/src/core/ControlNoteNoOpUndoTest.cpp:518-521` in `directNoteEditsMarkProjectDirty()` (`:501`) |
| control test: a no-op `slide_set` leaves the project clean | `tests/src/core/ControlNoteNoOpUndoTest.cpp:550` `noOpSlideSetLeavesProjectClean()` |

The finding's "never mark the song modified" was true before commit `b663f21b0c` and is not true at HEAD `23cd3568d9`.

## Commands (run this session, unpiped; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-40.r1/logs)

- `cmake --build build --target ControlNoteNoOpUndoTest -j4 > build-1.log 2>&1` EXIT=0
- `cmake --build build --target zene -j4 > build-2.log 2>&1` EXIT=0
- `cd build/tests && ctest -R ControlNoteNoOpUndoTest --output-on-failure > test-1.log 2>&1` EXIT=0 (`1/1 Test #671 Passed`, `100% tests passed out of 1`)
- `build/tests/ControlNoteNoOpUndoTest -v1 > test-2.log 2>&1` EXIT=0 (`Totals: 21 passed, 0 failed`; includes `directNoteEditsMarkProjectDirty` and `noOpSlideSetLeavesProjectClean`)

No code was changed, so there is no red/green pair and no fix.patch. The red-without-fix proof for the existing test belongs to cluster new-p17-14. I did not re-run it here.

## Not verified

- I did not revert `markProjectEdited()` in `publishSlideEdit` to watch `directNoteEditsMarkProjectDirty` fail. The claim rests on the code reading plus the passing test.

## Self-check

- Regression test fails with the fix reverted and passes with it: not applicable. Nothing was changed, so no fix was reverted. The existing test passes at HEAD (test-1.log EXIT=0, test-2.log EXIT=0), and the fix and its red proof belong to cluster new-p17-14.
- Deterministic: `directNoteEditsMarkProjectDirty` calls the control registry in-process and reads `Song::isModified()` after `markProjectClean()`. It has no timing, sleeps or threads (`tests/src/core/ControlNoteNoOpUndoTest.cpp:501-545`).
- Complete at the cause: both slide verbs use the single `publishSlideEdit` (`src/core/ControlCommandsNoteSlide.cpp:87-92`). Sibling note verbs call `markProjectEdited` as well (`ControlCommandsNoteEdit.cpp:465`, `ControlCommandsNoteProbability.cpp:156`, `ControlCommandsNoteTransform.cpp:250,294`).
- Collateral damage: none, since there is no change.
- ALREADY-FIXED evidence: see the Evidence table above.

## Gate status

`feature_check.py` could not run: it exited 1 (`logs/gates-1.log`, `logs/submit-1.log`) because bunny-guard refused its own
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` (AGENTS.md rules 1, 2, 11, 12), which raised CalledProcessError at `feature_check.py:60`. That is a gate-tool problem, not a finding in my files (this commit adds only this report). I did not work around the guard. The gates item in submit_check stays FAIL for that reason.

## Other findings

None.

Delegation: Haiku built `ControlNoteNoOpUndoTest` and `zene` and ran ctest and the test binary, and reported exit codes. I read the logs and the code myself.
