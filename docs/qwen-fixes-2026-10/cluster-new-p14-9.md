ALREADY-FIXED

# Cluster new-p14-9 — unlinking a two-member group and replaying its inverse

## Decision: ALREADY-FIXED on this branch

The finding describes the code as it was before cluster 2761. On this branch the
recorded inverse of a dissolved two-member unlink is no longer a fresh
`clip.link_create` that allocates a new group id; it is the ProjectJournal undo,
which restores both clips' checkpointed `link` attributes — including the
original group id — exactly.

Evidence in the current tree (all read this session):

- `src/core/ControlCommandsClipLink.cpp:165-175` — `linkJournalTransaction()`
  records inverse op `control.undo` with empty args (the grooveClipInverse
  convention), with a comment stating it is deliberately NOT `clip.link_create`:
  re-issuing `clip.link_create` for a removed member makes it adopt the remaining
  member's notes (cluster 2761). The old `detachTransaction()` that built a
  `clip.link_create` inverse with only `{clip, clips}` no longer exists.
- `src/core/ControlCommandsClipLink.cpp:288` — `detachClip()` inserts
  `linkJournalTransaction(before)` as `__transaction`, so both `clip.link_remove`
  and `clip.link_make_unique` (which share `detachClip`, lines 314 and 334)
  record the journal inverse. `before` is `cliplink::membershipState(ref.clip)`
  at line 269, taken before either clip is zeroed (lines 277-278).
- `src/core/ControlCommandsClipLink.cpp:241` — `clip.link_create` itself also
  records `linkJournalTransaction(before)`, keeping the family consistent (the
  sibling the brief flags at the former line 241).
- `src/core/ControlCommandsClipLinkState.cpp:214-219` — `clip.link_sync` likewise
  records `control.undo` instead of itself.
- `src/core/ControlReversibilityTableVerbs.cpp:128-137` — the `clip.link_remove`
  A16 row now states "the recorded inverse op is control.undo", replacing the old
  text the brief quotes ("the recorded inverse op is clip.link_create with the
  remaining member as the anchor").
- `src/core/ControlCommandsClipLink.cpp:268,271-278` — the dissolve path is
  unchanged and correct: when one member remains, both clips are checkpointed
  before being zeroed, so the journal step carries the original group id for both.

The fix that introduced this landed as commit `eed2f07cb0`
("fix(cluster 2761): record control.undo as the clip.link_* inverse so a replay
restores the checkpoint", 2026-11-29), which is an ancestor of HEAD
(`git merge-base --is-ancestor eed2f07cb0 HEAD` EXIT=0). Its report is
`docs/qwen-fixes-2026-10/cluster-2761.md`.

Regression coverage:

- `tests/src/core/ClipLinkPersistenceTest.cpp:332-350`
  (`aReplayedUnlinkInverseKeepsTheRemovedClipsOwnNotes`) builds a two-member
  scene (`linkedScene(..., false)`), makes member b divergent, calls
  `clip.link_remove` (dissolving the pair), then replays the recorded inverse via
  `replayInverse()` (lines 144-156: copies `lastTransaction()->inverse` and
  invokes `inverse.op` with `inverse.args`), and asserts
  `clipLinkId(scene.a) == scene.group` and `clipLinkId(scene.b) == scene.group`
  at lines 348-349. On the pre-fix tree this slot fails earlier, on the note
  count (the replayed `clip.link_create` overwrites b's own notes), so two new
  slots were added by this job to judge the group id directly:
- `aReplayedDissolvedPairUnlinkInverseRestoresTheOriginalGroupId` (line 356):
  two-member scene, no notes; `clip.link_remove` dissolves the pair (asserted),
  the recorded inverse op is asserted to be `control.undo`, the inverse is
  replayed, and both clips must be back under the ORIGINAL `scene.group`.
- `aReplayedDissolvedPairMakeUniqueInverseRestoresTheOriginalGroupId`
  (line 381): the same through `clip.link_make_unique`, the sibling sharing
  `detachClip()`.
- `tests/src/core/ClipLinkTest.cpp:750-767` (`makeUniqueIsOneUndoStep`) proves
  the `control.undo` path restores the original id after a two-member dissolve.

No product change was needed. This job adds the two slots above (test file
only) plus this report registration; the product fix is already in HEAD.

## Proof the existing regression is not vacuous (reverse-apply RED/GREEN)

The product half of `eed2f07cb0` was saved to
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-9.r1/logs/fix.patch`
(`git show eed2f07cb0 -- src/core/ControlCommandsClipLink.cpp
src/core/ControlCommandsClipLinkState.cpp
src/core/ControlReversibilityTableVerbs.cpp`), reverse-applied, rebuilt, and
the suite rerun; then re-applied and rerun. Logs are in the same folder.

| step | exact command | EXIT | log |
|---|---|---:|---|
| baseline build | `cmake --build build --target ClipLinkPersistenceTest ClipLinkTest -j4 > .../logs/build-1.log 2>&1` | 0 | build-1.log |
| baseline GREEN (fixed code) | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../logs/test-1.log 2>&1` | 0 | test-1.log (1/1 passed) |
| baseline GREEN sibling | `cd build/tests && ctest -R '^ClipLinkTest$' --output-on-failure > .../logs/test-2.log 2>&1` | 0 | test-2.log (1/1 passed) |
| save product patch | `git show eed2f07cb0 -- src/core/ControlCommandsClipLink.cpp src/core/ControlCommandsClipLinkState.cpp src/core/ControlReversibilityTableVerbs.cpp > .../logs/fix.patch` | 0 | fix.patch (103 lines) |
| reverse-apply (1st) | `git apply -R .../logs/fix.patch` | 0 | 3 product files modified |
| RED build (1st) | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../logs/build-2-red.log 2>&1` | 0 | build-2-red.log |
| RED test (1st, no fix) | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../logs/test-2-red.log 2>&1` | 8 | test-2-red.log: 4 replay slots FAIL at `noteCount(b)` 1 vs 2; Totals 4 passed, 4 failed |
| restore (1st) | `git apply .../logs/fix.patch` | 0 | tree clean again |
| GREEN build/test (1st) | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../logs/build-3-green.log 2>&1`; `ctest -R '^ClipLinkPersistenceTest$' > .../logs/test-3-green.log 2>&1` | 0; 0 | build-3-green.log; test-3-green.log (1/1 passed) |
| new-slot GREEN build/test | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../logs/build-4.log 2>&1`; `ctest -R '^ClipLinkPersistenceTest$' > .../logs/test-4.log 2>&1` | 0; 0 | build-4.log; test-4.log |
| reverse-apply (2nd, with new slots) | `git apply -R .../logs/fix.patch` | 0 | 3 product files + test file modified |
| RED build (2nd) | `cmake --build build --target ClipLinkPersistenceTest -j4 > .../logs/build-5-red.log 2>&1` | 0 | build-5-red.log |
| **RED test (2nd, no fix)** | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../logs/test-5-red.log 2>&1` | **8** | test-5-red.log: 6 failed — the 2 new slots fail at the group-id assertion itself: Actual inverse op `"clip.link_create"` vs expected `"control.undo"` (`ClipLinkPersistenceTest.cpp:373` and `:398`); Totals 4 passed, 6 failed |
| restore (2nd) | `git apply .../logs/fix.patch` | 0 | only the test file modified |
| GREEN build (2nd) | `cmake --build build --target ClipLinkPersistenceTest ClipLinkTest -j4 > .../logs/build-6-green.log 2>&1` | 0 | build-6-green.log |
| **GREEN test (2nd, fix)** | `cd build/tests && ctest -R '^ClipLinkPersistenceTest$' --output-on-failure > .../logs/test-6-green.log 2>&1` | 0 | test-6-green.log (1/1 passed); sibling `ClipLinkTest` also passed (test-7.log, EXIT=0) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-2.log 2>&1` | 0 | feature-check-2.log: all PASS (re-run after the new slots; see session) |

Note on the RED steps: with the 2761 fix reverted, the recorded inverse of a
dissolved-pair unlink is `clip.link_create`. Replaying it on an unlinked anchor
allocates a fresh group id (`ControlCommandsClipLink.cpp:222-224` on the
reverted tree: `anchor.clip->linkId() > 0 ? ... : allocateGroupId()`) and makes
the removed clip adopt the remaining member's notes. The 1st RED therefore
fails on note counts; the new slots assert the inverse op and the restored
group id directly, so the 2nd RED fails on exactly this finding's symptom.
On the fixed tree the inverse is `control.undo`, replay restores the
checkpointed original id, and both new slots pass.

## Self-check

- **Decision with evidence.** ALREADY-FIXED, backed by the current code at
  `src/core/ControlCommandsClipLink.cpp:165-175,241,288`,
  `src/core/ControlCommandsClipLinkState.cpp:214-219` and
  `src/core/ControlReversibilityTableVerbs.cpp:128-137`, all read this session,
  plus the ancestor commit `eed2f07cb0` (`git merge-base --is-ancestor` EXIT=0).
  The brief's quoted lines (detachTransaction at :165 building a
  `clip.link_create` inverse) describe the pre-2761 tree; that function no
  longer exists here.
- **Deterministic regression.** Two new slots
  (`aReplayedDissolvedPairUnlinkInverseRestoresTheOriginalGroupId`,
  `aReplayedDissolvedPairMakeUniqueInverseRestoresTheOriginalGroupId`) replay
  the recorded inverse of a dissolved two-member unlink/make-unique and assert
  the original group id; the older divergent-note slots cover the same path
  with content. No sleeps, threads or wall-clock time: everything is a
  synchronous `ControlRegistry::invoke`, and the divergence in the older slots
  is made under `ClipLinks::MirroringSuspension` (helper `makeBDivergent`,
  lines 121-139). RED (2761 product fix reverse-applied) EXIT=8 with the new
  slots failing on the inverse op itself (`clip.link_create` vs
  `control.undo`); GREEN (fix applied) EXIT=0. Both recorded above from logs
  seen this session.
- **Complete / siblings.** All four `clip.link_*` writers record
  `control.undo`: create (`ControlCommandsClipLink.cpp:241`), remove and
  make_unique via the shared `detachClip` (`:288`), sync
  (`ControlCommandsClipLinkState.cpp:217-219`). `link_get_state` is read-only.
  The A16 mechanism text matches (`ControlReversibilityTableVerbs.cpp:133-136`).
  Because the verdict is ALREADY-FIXED, no product file was changed, so there is
  nothing to keep consistent beyond verifying the existing state — which is done.
- **No collateral damage.** No product source changed in this job (only two
  test slots plus this report and its fork-sources registration), so saved
  projects, schemas and behaviour outside the finding are untouched. The
  ControlCommandsSnapshot canary does not move: no command was added or
  re-schematised.
- **Realtime / undo.** Nothing new runs on the audio thread (no code changed).
  Undo stays one honest journal step per link command; the recorded inverse
  being `control.undo` is the existing grooveClipInverse convention, not a new
  mechanism.
- **Gates.** `feature_check.py` EXIT=0, all PASS (re-run after the new slots
  and report; logs `feature-check.log` / `feature-check-2.log` in the run log
  folder). `submit_check.py` re-run after this commit; result in
  `submit-check.log` and the proof manifest.

Test matrix: normal path (unlink and make-unique replay on a dissolved pair) and
the 3+-member path are covered by the two replay slots plus
`aReplayedLinkCreateInverseRestoresTheNewcomersNotes` /
`aReplayedLinkSyncInverseRestoresTheDivergentMember`; failure paths (typed
refusals) are covered by the persistence suite's existing slots. Exhaustion and
reconfiguration do not apply — the finding involves no limit or resource.
Audio-thread constraints: control-surface handlers only, untouched. Platforms:
the existing fix uses only Qt JSON calls available in Qt 5 and 6.

## Other findings

None for this job. (The reverse-applied RED also fails the link_create and
link_sync replay slots, but both are already fixed on this branch by the same
commit and pass GREEN.)
