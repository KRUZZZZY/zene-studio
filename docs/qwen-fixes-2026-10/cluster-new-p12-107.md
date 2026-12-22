ALREADY-FIXED

new-p12-107: "Linked edge-edit arithmetic can overflow signed ticks" at `src/core/LinkedClipEdits.cpp:79-88`. The finding matched real code until 2026-10-09: those exact lines were `peerRefusal()`, which added the edited clip's deltas to every linked peer's start and end and moved its source offset, all in `tick_t`. The 2026-10-09 owner ruling makes linked-clip geometry per-instance, and commit `0ce68cced6` (an ancestor of HEAD) deleted that function with the rest of the group edge edit. On this branch a trim never reads, moves or offsets a peer, so the described overflow has no site. No product change is made. The two linked-clip suites were built and run in this session and pass (13 + 11 test functions, 0 failed, 0 skipped).

## The code the finding pointed at is gone

- HEAD: `src/core/LinkedClipEdits.cpp` is 76 lines (`wc -l`); lines 79-88 do not exist. The file's whole content after the namespace is `checkpointGroupTracks` (`:41`, a journal checkpoint) and `adoptTrimmedContent` (`:55`, a note-list copy). Neither reads a position or an offset.
- `peerRefusal` no longer exists in code: `multi_grep`/`grep` for `peerRefusal` returns one hit in the whole tree, `docs/m0-owner-decisions-2026-10-08.md:88`, the historical decision record. The same search finds no `peersOf`, `planEdgeEdit`, `applyEdgeEdit`, `planEdgeEditFor` or `applyEdgeEditFor` outside that file.
- What the cited lines were — `git show 0ce68cced6^:src/core/LinkedClipEdits.cpp`:
  - `:77` `QString peerRefusal(const Clip* peer, tick_t startDelta, tick_t endDelta, tick_t sourceOffsetAfter)`
  - `:79` `const tick_t start = peer->startPosition().getTicks() + startDelta;`
  - `:80` `const tick_t end = peer->endPosition().getTicks() + endDelta;`
  - `:86` `const tick_t offsetBefore = peer->startTimeOffset().getTicks();`
  - `:87` `const tick_t offsetAfter = offsetBefore - startDelta;`
  - `:81` the refusal that ran on the result (`if (end <= start || start < 0)`), `:88` the offset refusal.
  That is exactly the finding's 79-88: the peer position, end and offset arithmetic.
- The commit that removed it: `0ce68cced6` "fix(clips): honor linked windows and clamp crossfades (cluster r3-clips)". For the two files, `git show --stat 0ce68cced6` reports `include/LinkedClipEdits.h | 75 ++------`, `src/core/LinkedClipEdits.cpp | 195 +++---`, "2 files changed, 19 insertions(+), 251 deletions(-)"; the same commit also rewrites `src/core/ControlCommandsClipEdits.cpp`, `src/core/ControlCommandsClipTrim.cpp` and the linked-clip tests. `git merge-base --is-ancestor 0ce68cced6 HEAD` exits 0, and `git diff 0ce68cced6 HEAD -- src/core/LinkedClipEdits.cpp include/LinkedClipEdits.h` is empty: HEAD holds exactly the post-removal state.

## The contract that replaced it

- `include/LinkedClipEdits.h:42-44`: "The arranger's trim of content writes the re-based notes onto every linked instance. Their independent windows and offsets are left unchanged."
- `include/ClipLinks.h:65-68`: "Each member keeps its own start, length, loop window, fades, gain, mute and take lane. Trims, resizes and splits edit only the selected instance".
- `docs/LINKED-CLIPS.md:15-16`: "each instance keeps its own start, length and loop window. A geometry edit changes only the selected instance".

## The live trim path, and its checked arithmetic

- `src/core/ControlCommandsClipTrim.cpp:205` plans one clip, `:207-211` writes only that clip (`addJournalCheckPoint`, `movePosition`, `changeLength`, `setStartTimeOffset`, `setAutoResize`), and `:214` reports `peers_trimmed` as the constant `0`. The command's own description says the same (`:170`).
- The offset arithmetic is widened and refusal-checked: `:137-138` computes in `qint64`, `:139-145` refuses a result outside `tick_t` before anything is written. That is the state cluster new-p22-86 left the same rule in.
- `start` and `end` come from the schema, `[0, MaxSongLength]` and `[1, MaxSongLength]` (`:173-174`), and `MaxSongLength = 9999 * DefaultTicksPerBar = 1,919,808` (`include/Song.h:81`), so the length at `:132` is bounded too.
- No live code touches a link peer's geometry: `linkId() > 0` occurs twice, `src/core/Clip.cpp:478` and `:744`, both in the clip's own save/load of the `link` attribute. Every `ClipLinks::` call outside tests is content or lookup work (`MidiClipView.cpp:475` checkpoint, `:517` `adoptTrimmedContent`).
- The per-instance rule is already pinned by tests that run today: `tests/src/core/LinkedClipGroupEditsTest.cpp:139` (a trimmed member moves, its peer stays at 768 with length 384), `:168` (a peer is not pushed before the song start), `:180` (a peer's offset stays 0); `tests/src/core/LinkedClipEditsTest.cpp:121` and `:181` assert `peers_trimmed == 0`.

## Commands and exit codes

All commands ran from the worktree or `build/tests` as noted. Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-107.r1/logs`.

| Step | Command | EXIT |
| --- | --- | --- |
| Build the two linked-clip suites | `cmake --build build --target LinkedClipGroupEditsTest LinkedClipEditsTest -j4` (log `build-1.log`) | 0 (`Built target LinkedClipEditsTest`, 1:07 total) |
| Run them through ctest | `cd build/tests && ctest -R 'LinkedClip' --output-on-failure` (log `test-1.log`) | 0 (2/2 passed) |
| Verbose run, group edits | `cd build/tests && ./LinkedClipGroupEditsTest -v1` (log `run-verbose-group.log`) | 0 (`Totals: 13 passed, 0 failed, 0 skipped`) |
| Verbose run, content edits | `cd build/tests && ./LinkedClipEditsTest -v1` (same log) | 0 (`Totals: 11 passed, 0 failed, 0 skipped`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (log `feature-check-1.log`) | 0 (8/8 rows PASS, `RESULT: PASS`) |
| Gates after the report commit | the same command (log `feature-check-2.log`) | 0 (8/8 rows PASS, `RESULT: PASS`, 1 changed file) |
| Gates, later run at HEAD `31a1a4962c` | the same command (log `feature-check-4.log`) | 0 (8/8 rows PASS, `RESULT: PASS`, 1 changed file) |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-107` (log `submit-1.log`) | 0 (`RESULT: PASS - submit`) |
| Pre-submit check at HEAD `31a1a4962c` | the same command (log `submit-3.log`) | 0 (`RESULT: PASS - submit`) |

## Self-check

- **Regression test fails with the product change reverted and passes restored.** Not applicable and not claimed: there is no product change. The verdict is ALREADY-FIXED, and the checker's claim-only path applies ("independent QA must verify its cited code/contract"). The change that removes the hazard is `0ce68cced6`, already on this branch; reverting it would restore eight deleted declarations (`peersOf`, `planEdgeEdit`, `applyEdgeEdit`, `planEdgeEditFor`, `applyEdgeEditFor`, `checkpointPeers`, `splitGroupAt`, and the two-argument `adoptTrimmedContent`) plus the callers that no longer exist, so a "revert and rebuild" would not compile. I did not add a guard test: the behaviour it would assert (a trim leaves the peer's start, length and offset alone; `peers_trimmed == 0`) is already asserted by the four tests named above, which ran green this session. A guard at the finding's literal boundary would prove nothing about overflow, because the largest position the command surface can produce is `MaxSongLength = 1,919,808` (`include/Song.h:81`) and no peer arithmetic is executed at all.
- **The test is deterministic.** The suites I ran take no clock, no sleep, no seed and no thread: they build clips through the control registry at fixed ticks and compare exact tick values. `LinkedClipGroupEditsTest` and `LinkedClipEditsTest` both report `0 skipped`.
- **Fix at the cause and complete.** No fix was needed; every sibling of the deleted peer edit was checked. `clip.trim` (`ControlCommandsClipTrim.cpp:205-214`) edits the named clip only and its offset arithmetic is already `qint64` + range-checked (`:137-145`). `clip.resize`, `clip.split`, `range.split` and `arrangement::splitClipAt` edit one instance (`LinkedClipGroupEditsTest.cpp:112` resize, `:154` linked split, `:196` range split; `LinkedClipEditsTest.cpp:110` trim, `:186` split). `ClipLinks::adoptTrimmedContent` copies notes and leaves each peer's window and offset (`LinkedClipEdits.h:42-44`). The only other multi-clip edge edit, `vca.edit_trim`, is a different feature (VCA edit locks, not link groups) and already refuses the whole lock on an out-of-range offset (`ControlCommandsVcaEditMore.cpp:232-240`); see Other findings for its remaining tick addition.
- **No collateral damage.** The product tree is unchanged, so no project file, save format, limit or caller behaves differently. `git status` is clean after the report commits; the only file they add is this report.
- **Verdict evidence.** `src/core/LinkedClipEdits.cpp` is 76 lines (no 79-88); `peerRefusal` exists only in `docs/m0-owner-decisions-2026-10-08.md:88`; the code it was is `git show 0ce68cced6^:src/core/LinkedClipEdits.cpp` lines 77-88; the removal is `0ce68cced6`, an ancestor of HEAD with no later diff to either file; the contract is `include/LinkedClipEdits.h:42-44`, `include/ClipLinks.h:65-68`, `docs/LINKED-CLIPS.md:15-16`.

## Other findings

- `src/core/ControlCommandsVcaEditMore.cpp:219-220` and `:239-240` add the anchor's `dStart`/`dEnd` to every locked clip's start and end in `tick_t` with no widened check; only the offset at `:232` and the emptiness/song-start test at `:221` are checked. Every operand is schema-bounded (`start`/`end` to `[0, MaxSongLength]`, positions written by that same surface), so the largest reachable sum is about 3.84M against `INT32_MAX`, four orders of magnitude short. This is the VCA edit-lock feature, not the link group this finding names, so I did not change it.
