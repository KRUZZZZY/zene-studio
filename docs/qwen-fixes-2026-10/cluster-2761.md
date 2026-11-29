FIXED

# Cluster 2761 — `clip.link_remove`'s advertised inverse can overwrite the removed clip's content

2761: FIXED

## Decision: REAL

- `src/core/ControlCommandsClipLink.cpp:165-175` (before the fix): `detachTransaction()`, used by both
  `clip.link_remove` and `clip.link_make_unique` (`detachClip`, line 293), recorded the inverse
  `{op: "clip.link_create", args: {clip: <remaining member>, clips: [<removed clip>]}}`.
  Re-issuing `clip.link_create` runs `ClipLinks::mirrorContent(anchor)` (line 235), so the removed
  clip ADOPTS the remaining member's notes. If the removed clip had diverged, its own notes are lost,
  which breaks what `clip.link_remove` promises: it "keeps the content it has" (line 303).
- `control.undo` itself was not affected. It dispatches a recorded inverse command only when
  `applies == "command"` (`src/core/ControlCommandsControl.cpp:387-388`), and these records carry no
  `applies`, so undo unwinds the journal checkpoint. The defect is the **recorded transaction**: what
  `control.transactions` advertises as the inverse is a command that does not undo the edit.
  The repository has a stated convention for checkpoint-backed edits:
  `src/core/ControlCommandsGrooveEdit.cpp:87-100` records `control.undo` "deliberately NOT ... a
  descriptor that does not undo anything". `ControlChordSupport.cpp:114-118`,
  `ControlCommandsSampleEdit.cpp:68-69` and `ControlNoteScaleVerbsTest.cpp:725` (`control.undo` with
  empty args) follow it. The link group broke that convention.
- The earlier SKIPPED-SCOPE note was right that undo goes through the journal. It did not address the
  advertised inverse, which is what this finding is about and what a client replays.
- Siblings with the same defect (DoD 3, same command family):
  - `clip.link_create` recorded `clip.link_remove {clip: anchor}`. Replaying it removes the anchor
    instead of the newcomers, and the newcomers keep the notes they adopted. Their original notes are
    not restored.
  - `clip.link_sync` (`src/core/ControlCommandsClipLinkState.cpp:214-217`) recorded `clip.link_sync`
    as its own inverse. Replaying it is a no-op, and the divergent member's overwritten notes stay lost.

## Fix

- `src/core/ControlCommandsClipLink.cpp:165-175`: `detachTransaction` is replaced by
  `linkJournalTransaction(before)`, which records `control.undo` with empty args (the checkpoint the
  command took restores both membership and notes). It is used by `clip.link_create` (line 241) and
  by `clip.link_remove` / `clip.link_make_unique` (line 288).
- `src/core/ControlCommandsClipLinkState.cpp:214-219`: `clip.link_sync` records `control.undo` the
  same way.
- `src/core/ControlReversibilityTableVerbs.cpp:133-136`: the `clip.link_remove` row's mechanism text
  claimed "the recorded inverse op is clip.link_create". It now names `control.undo`. The text is not
  in `tools/mcp-zene-control/zene_control/commands_snapshot.json` (searched for it: 0 matches), so the
  ControlCommandsSnapshot canary does not move.
- Unchanged: the `before` state, `reversible: true`, the mechanism clause, the checkpoints, the undo
  path (still journal) and all command schemas. No command was added, and nothing runs on the audio
  thread (control-surface handlers only).

## Regression test

`tests/src/core/ClipLinkPersistenceTest.cpp` adds four slots in section 6. Each runs a link command
and then replays the recorded inverse exactly as a client would, using
`registry->invoke(inverse.op, inverse.args)`.
- `aReplayedUnlinkInverseKeepsTheRemovedClipsOwnNotes`: divergent member b of a pair →
  `clip.link_remove b` → replay. b keeps its 2 notes, a keeps 1, and both are back in the group.
- `aReplayedMakeUniqueInverseKeepsTheClipsOwnNotes`: the same through `clip.link_make_unique`, on a
  group of three (the path where the group is not dissolved).
- `aReplayedLinkCreateInverseRestoresTheNewcomersNotes`: b (2 own notes) joins a (1 note), then replay.
  b has its 2 notes again, and both are unlinked.
- `aReplayedLinkSyncInverseRestoresTheDivergentMember`: divergent b is overwritten by
  `clip.link_sync a`, then replay. b has its 2 notes again, and both are still in the group.

The divergence is made deterministically: the engine's `MidiClip::addNote` is called under
`ClipLinks::MirroringSuspension`, and the setup is checked before the command runs. There is no
timing, sleep or skip.

Test matrix: the normal path is covered (all four writers). Two failure paths are already covered by
`refusalsAreTypedAndNothingIsHalfWritten`: an unlinked clip is refused, and so is a non-MIDI clip.
Exhaustion and reconfiguration do not apply, since the change has no limit or resource. The audio
thread is not touched (handlers only). Platforms: the change uses only Qt JSON calls that Qt 5 also
has.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2761.r1/logs`)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene ClipLinkPersistenceTest -j4 > 05-build-red.log` | 0 |
| RED test | `cd build/tests && ctest -R ClipLinkPersistenceTest --output-on-failure > 06-test-red.log` | 8 (4 new slots FAIL: `noteCount(b)` is 1, expected 2) |
| GREEN build | `cmake --build build --target zene ClipLinkPersistenceTest ClipLinkTest LinkedClipEditsTest LinkedClipGroupEditsTest -j4 > 10-build-green.log` | 0 |
| GREEN family | `ctest -R 'ClipLink\|LinkedClip' --output-on-failure > 11-test-green.log` | 8: ClipLinkTest, ClipLinkPersistenceTest, LinkedClipEditsTest and LinkedClipGroupEditsTest passed; MidiClipLinkedEditTest was "Not Run" because it was not built yet (built and passed in 21) |
| 4b save+revert | `git diff -- src/core/ControlCommandsClipLink.cpp src/core/ControlCommandsClipLinkState.cpp src/core/ControlReversibilityTableVerbs.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b reverted build | `cmake --build build --target zene ClipLinkPersistenceTest -j4 > 12-build-reverted.log` | 0 |
| 4b reverted test | `ctest -R ClipLinkPersistenceTest --output-on-failure > 13-test-reverted.log` | 8 (the same 4 slots FAIL) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b re-applied build | `cmake --build build --target zene ClipLinkPersistenceTest -j4 > 14-build-reapplied.log` | 0 |
| 4b re-applied test | `ctest -R ClipLinkPersistenceTest --output-on-failure > 15-test-reapplied.log` | 0 (1/1 passed) |
| wider build | `cmake --build build --target zene MidiClipLinkedEditTest ControlSuccessPathsTest NoteNoOpEditUndoStepTest ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest -j4 > 20-build-family.log` | 0 |
| wider tests | `ctest -R 'ClipLink\|LinkedClip\|LinkedEdit\|ControlSuccessPaths\|NoteNoOpEditUndoStep' > 21-test-family.log` | 8: 6/8 passed; ControlSuccessPathsTest / ControlSuccessPaths failed (see Other findings) |
| reversibility | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest ClipLinkTest -j4 > 22-build-rev.log`; `ctest -R 'ReversibilityContract\|ReversibilityUndo\|ClipLinkTest' > 23-test-rev.log` | 0; 8: ReversibilityContractTest, ReversibilityUndoTest and ClipLinkTest passed; ReversibilityUndoDeviceTest was "Not Run" (matched by the regex but never built) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 24-feature-check.log` | 0 |

feature_check table (`24-feature-check.log`):
```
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

Registration: every changed product file is already in `tests/fork-sources.txt` (lines 1773, 1774
and 2077). No new file was added.

## Self-check

`submit_check.py <worktree> 2761` → `RESULT: PASS - submit`, EXIT=0 (`30-submit-check.log`).

- **The test fails with the fix reverted and passes with it.** Yes. With `git apply -R fix.patch`,
  the rebuild exited 0 and `ctest -R ClipLinkPersistenceTest` exited 8 (`13-test-reverted.log`: the
  4 new slots fail with `noteCount(b)` 1, expected 2). After `git apply fix.patch`, the rebuild
  exited 0 and the same ctest exited 0 (`15-test-reapplied.log`, 1/1 passed).
- **The test is deterministic.** Yes. There is no clock, sleep, thread or socket. The divergence is
  made synchronously through `ClipLinks::MirroringSuspension` plus `MidiClip::addNote` (helper
  `makeBDivergent`, which checks the result before going on). The replay is a synchronous
  `ControlRegistry::invoke` of `lastTransaction()->inverse`, copied before the call.
- **The fix is at the cause and complete.** Yes. The cause is the inverse recorded in the
  transaction. Every writer in the `clip.link_*` family was checked and now records the same
  `control.undo`: create (`ControlCommandsClipLink.cpp:241`), remove and make_unique (`:288`, the one
  `detachClip` path), and sync (`ControlCommandsClipLinkState.cpp:218`). `link_get_state` is
  read-only. The A16 row text that described the old inverse
  (`ControlReversibilityTableVerbs.cpp:134`) was corrected. Undo dispatch
  (`ControlCommandsControl.cpp:383-388`) does not change, because `applies` is still the default
  `journal`. The only place that compares against the string `"control.undo"` is
  `ControlEventHub.cpp:155`, and it compares the command id, not the inverse.
- **No collateral damage.** Yes. Nothing about serialization changed: no load or save code and no
  `link` attribute handling, so old projects load as before. No limit or check was added. The
  schemas, `before` states, the `reversible` flag and the mechanism clauses are unchanged, so the
  ControlCommandsSnapshot canary does not move. The family tests and ReversibilityContract/UndoTest
  pass (`21-test-family.log`, `23-test-rev.log`). The ControlSuccessPaths failures are file-write
  slots that do not involve link commands (Other findings).
- **ALREADY-FIXED or FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED (REAL).

Delegation: Sonnet wrote the four regression slots and ran the RED build and test (logs 01-06).
Haiku ran the GREEN build, the family tests and the full 4b revert/re-apply sequence (logs 10-15,
fix.patch). A second Haiku run built and ran the wider family, the reversibility tests and
feature_check (logs 20-24). I did the diagnosis, the fix (three small edits), the review of both
diffs and the logs, the report and the commit.

## Other findings

- `ControlSuccessPathsTest` fails 3 slots in this sandbox: `controllerFeedbackTakeoverAndTemplates`
  (`controller.template_save` refused), and `failedBuiltInDocumentKeepsCurrentSession` /
  `failedBuiltInDocumentSaveKeepsCurrentSession` (`QDir().mkpath(...)` returned FALSE). They are file
  writes to cache and template directories, and none of them involves the link commands. I did not
  re-run them on the base commit, so "pre-existing" is not verified here.
