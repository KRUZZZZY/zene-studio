FIXED

# Cluster new-p20-25: split and fade replies could not identify every edited clip

## The finding

> `edit_split` reports each edit with only track and span fields. `edit_fade` likewise reports
> only the track and fade lengths at line 331. A track can contain several clips in the anchor
> span, but these entries omit the clip ID.

Verdict: **REAL** on this branch, at the lines the finding names (moved by two to four lines).

## Evidence that it was real

* `vca.edit_split`'s per-clip entry was `{track, from, at, to}` with no clip id:
  `src/core/ControlCommandsVcaEditMore.cpp:191-192` before the fix.
* `vca.edit_fade`'s per-clip entry was `{track, fade_in, fade_out}` with no clip id:
  `src/core/ControlCommandsVcaEditMore.cpp:341-342` before the fix.
* The file's own contract says a member track can hold several clips in the anchor's span and
  that an entry is then only identifiable by the clip it names: `clipEdge()`'s comment and its
  `clip` key, `src/core/ControlCommandsVcaEditMore.cpp:145-148`; `moveLockedClip()`'s
  `moves` entry, `src/core/ControlCommandsVcaShared.h:247-253`, and its documentation
  (`LockedEditResult::moves` is `{track, clip, from, to}`, `src/core/ControlCommandsVcaShared.h:205`).
* The two siblings were fixed for exactly this reason and these two entries were missed: commit
  `548aa2fde7` ("fix(vca): a locked edit's per-clip entries did not name their clip") changed
  `moveLockedClip` and `clipEdge` only; its regression
  `ControlVcaLockedEditsTest::everyLockedMoveAndEditEntryNamesItsClip` exercises
  `vca.edit_move` only, and the two reply types this finding names were left as they were.
* `vca.edit_fade` applies the SAME fade lengths to every locked clip, so on a member track with
  two clips even the lengths cannot distinguish the entries: only the clip id can.

No client can work around it either: the two entries carry no other per-clip value (`from`,
`at`, `to`, `fade_in`, `fade_out` are shared or track-level), so two entries on one track are
byte-identical in the case the finding describes.

## The fix

Each entry now carries the clip it describes, built the same way as the two siblings already do
(`control::clipIdOf(clip)`):

* `src/core/ControlCommandsVcaEditMore.cpp:195-197` - `vca.edit_split`'s entry is
  `{clip, track, from, at, to}`. The id is the clip the cut hit (the LEFT half, which keeps the
  id it had before the cut: `Clip::id()` is assigned in the constructor and never changes,
  `include/Clip.h:74-86`, and `arrangement::splitClipAlone` keeps the original instance as the
  left half and clones the right one, `src/core/ArrangementEdits.cpp:66-85`).
* `src/core/ControlCommandsVcaEditMore.cpp:349-351` - `vca.edit_fade`'s entry is
  `{clip, track, fade_in, fade_out}`.

Nothing else changed: no argument, no refusal, no checkpoint, no `__transaction` payload, no
command id, no description. `edits` is declared as a bare array property
(`ControlCommandsVcaEditMore.cpp:119`), so no declared schema changed and the committed
`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched - `ControlCommandsSnapshot`
still passes (below).

## Regression test

Added to the existing area suite, `tests/src/core/ControlVcaLockedEditsTest.cpp` (already
registered in `tests/CMakeLists.txt:977`, so no registration change):

* `aLockedSplitNamesEveryClipItCut` (`tests/src/core/ControlVcaLockedEditsTest.cpp:331-347`) -
  two member tracks locked, the peer track given a SECOND clip that also straddles the cut, then
  `vca.edit_split` at tick 1200. Three clips are cut, two of them on one track. Every entry's
  `clip` must resolve to a live clip, and the three ids must be exactly the three clips that
  were cut (the left halves, which keep their ids).
* `aLockedFadeNamesEveryClipItFaded` (`tests/src/core/ControlVcaLockedEditsTest.cpp:352-368`) -
  the same fixture on sample tracks, `vca.edit_fade` with `fade_in` 96: three entries with the
  same fade lengths on two different clips of one track, so only the clip ids tell them apart.
* Helpers `editClips()` / `sortedIds()` (`tests/src/core/ControlVcaLockedEditsTest.cpp:67-82`).

Both run on the registry with fixed clip state and a synchronous `run()`; there is no wall
clock, sleep, timer or thread in either.

## Test matrix

| Path | Case | Held by |
| --- | --- | --- |
| normal | one member track holds two of the cut clips; every entry names its clip | `aLockedSplitNamesEveryClipItCut` |
| normal | every entry names its clip when all locked clips take the same fade lengths | `aLockedFadeNamesEveryClipItFaded` |
| normal | the lock still cuts/fades every member and one undo restores | existing `aLockedSplitCutsEveryMemberAtTheSameTick`, `aLockedFadeSetsEveryAudioMemberAndRefusesMidi` |
| failure | the second peer clip could not be added (fixture refuses) | `QVERIFY2(!peerClip.isEmpty())` in both new slots |
| failure | an entry's clip id does not resolve (a dangling id) | `QVERIFY2(clipOf(id) != nullptr)` in both new slots |
| refusal | unlocked group, MIDI fade, trim that would empty a clip, offset underflow: unchanged, still write nothing | existing `anUnlockedGroupRefusesEveryEdit`, `aLockedTrimThatWouldEmptyOneClipWritesNothing`, `aLockedTrimThatWouldUnderflowAnOffsetWritesNothing`, `aSingleClipTrimThatWouldUnderflowAnOffsetWritesNothing`, `aLockedFadeSetsEveryAudioMemberAndRefusesMidi` |
| exhaustion | none reachable: the reply grows one entry per locked clip and there is no cap, counter or numeric limit on this path (none was added) | n/a |
| reconfiguration | none: no argument, setting or schema was added or changed | `ControlCommandsSnapshot`, `ControlResultSchemaTest` |
| audio thread | not touched: both commands run on the control thread through `ControlRegistry::invoke`; the added lines build a `QString`/`QJsonObject` on that thread only, and no process/render/play code is in the diff | diff below; gates |
| platform | Qt 5/6 and MSVC safe: `QJsonObject`/`QString`/`QStringList` only, no Qt-6-only API, no `windows.h` names, no absolute POSIX path | gates (`check-namespace`), review |

## Commands and results

All ctest commands were run from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-25.r1/logs/`.

| Check | Command | Exit | Result |
| --- | --- | ---: | --- |
| Build the new test (no product fix yet) | `cmake --build build --target ControlVcaLockedEditsTest -j4` | 0 | `build-1.log` |
| RED: new test without the fix | `ctest -R '^ControlVcaLockedEditsTest$' --output-on-failure` | 8 | `test-1-red.log`: `FAIL! aLockedSplitNamesEveryClipItCut ... (a split edits entry names no live clip: )`, `FAIL! aLockedFadeNamesEveryClipItFaded ... (a fade edits entry names no live clip: )`; 12 passed, 2 failed |
| Build product + test with the fix | `cmake --build build --target zene ControlVcaLockedEditsTest -j4` | 0 | `build-2.log` |
| GREEN: same test with the fix | `ctest -R '^ControlVcaLockedEditsTest$' --output-on-failure` | 0 | `test-2-green.log` |
| Build the family | `cmake --build build --target ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaNestTest ControlResultSchemaTest ControlVerbInverseTest LinkedClipEditsTest VcaRefreshAtomicityTest -j4` | 0 | `build-3-family.log` |
| Family with the fix | `ctest -R '^(ControlVcaLockedEditsTest\|ControlVcaCommandsTest\|ControlVcaEditGroupsTest\|ControlVcaNestTest\|ControlResultSchemaTest\|LinkedClipEditsTest\|ControlVerbInverseTest\|VcaRefreshAtomicityTest)$' --output-on-failure` | 0 | `test-4-family.log`: 8/8 passed |
| 4b: capture the product-only patch | `git diff -- src/core/ControlCommandsVcaEditMore.cpp > .../logs/fix.patch` | 0 | `step4b.log` |
| 4b: reverse it | `git apply -R .../logs/fix.patch` | 0 | `step4b.log`; `git diff --stat` on the product file then empty |
| Rebuild reversed | `cmake --build build --target zene ControlVcaLockedEditsTest -j4` | 0 | `build-4-reversed.log` |
| RED again (product change reversed, test kept) | `ctest -R '^ControlVcaLockedEditsTest$' --output-on-failure` | 8 | `test-5-reversed.log`: the same two FAILs, 12 passed |
| Restore it | `git apply .../logs/fix.patch` | 0 | `step4b.log`; `git diff --stat` shows `11 insertions(+), 2 deletions(-)` |
| Rebuild restored | `cmake --build build --target zene ControlVcaLockedEditsTest -j4` | 0 | `build-5-restored.log` |
| GREEN again, whole family | `ctest -R '^(ControlVcaLockedEditsTest\|ControlVcaCommandsTest\|ControlVcaEditGroupsTest\|ControlVcaNestTest\|ControlResultSchemaTest\|LinkedClipEditsTest\|ControlVerbInverseTest\|VcaRefreshAtomicityTest)$' --output-on-failure` | 0 | `test-6-restored.log`: 8/8 passed |
| Command surface unchanged | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure` | 0 | `test-7-snapshot.log`: 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-25` | 0 | `gates-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures all PASS; complexity and file-length "no new item in your files"; RESULT: PASS |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-25 new-p20-25` | 0 | `submit_check-1.log`: every CHECK row PASS (commits, clean tree, this report, tests changed, gates) and `RESULT: PASS - submit`; its six ASK items are answered in `## Self-check` |

## Files committed

- `src/core/ControlCommandsVcaEditMore.cpp`
- `tests/src/core/ControlVcaLockedEditsTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p20-25.md`

Commit: `fix(vca): split and fade replies name every edited clip (cluster new-p20-25)`.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (`git apply -R .../fix.patch`, rebuild): `ctest -R '^ControlVcaLockedEditsTest$'` -> EXIT=8,
  the two new slots fail with empty clip ids (`test-5-reversed.log`). Restored and rebuilt:
  the same command -> EXIT=0 (`test-2-green.log`), and the whole family -> EXIT=0
  (`test-6-restored.log`). Both directions were run in this session.
* **The test is deterministic.** No wall clock, sleep, timer or thread: the fixture builds clips
  with `clip.add` at fixed ticks (1000/1100, length 500), the cut is at tick 1200, the fade is 96
  ticks, and both commands are invoked synchronously through `ControlRegistry::invoke`. The ids
  compared are the persistent `clip-<n>` ids the fixture returned, and the assertions are on the
  reply's contents and on the resolved clips, not on timing.
* **The fix is at the cause and complete.** The cause is two reply builders that did not publish
  the clip they describe. Both now publish it with the same helper their siblings use
  (`control::clipIdOf`), first key first, exactly like `clipEdge()` and `moveLockedClip()`. Every
  producer of such an array was checked: `edits` exists only in
  `src/core/ControlCommandsVcaEditMore.cpp` (trim/slip via `clipEdge()`, split and fade fixed
  here) and `moves` only in `src/core/ControlCommandsVcaEdit.cpp` (already carried the id since
  `548aa2fde7`). No GUI path calls `vca.edit_split`/`vca.edit_fade` (only `vca.edit_move` has an
  Inspector entry, `src/gui/shell/ShellCommandMenus.cpp:332`), so no GUI work is involved.
* **Sibling commands** (`vca.assign`, `vca.color_members`, `vca.create`, `vca.edit_move`,
  `vca.edit_slip`, `vca.edit_trim`, `vca.get_state`, `vca.list`, `vca.remove`, `vca.rename`,
  `vca.set_gain`, `vca.set_links`, `vca.set_mute`, `vca.set_parent`, `vca.set_phase_lock`,
  `vca.set_solo`, `vca.track_add`, `vca.track_remove`, `vca.unassign`): the two edit siblings
  that publish per-clip entries already carry `clip` and are unchanged; the others publish group
  state, membership or mixer values, no per-clip edit entries, so there is nothing to keep in
  step. `vca.edit_move`'s `moves` and `vca.edit_trim`/`vca.edit_slip`'s `edits` are covered by
  the existing `everyLockedMoveAndEditEntryNamesItsClip`, which still passes.
* **No collateral damage.** The change adds a key to a reply; no argument, default, limit, or
  validation was added, so no caller can newly be rejected. Nothing is serialised differently:
  the project file never carries a command reply, so old projects load and render exactly as
  before. Undo is untouched - still one live checkpoint per clip and one merged command step (the
  new slots undo with `REV_UNDO_OR_FAIL`, and the existing undo assertions in the family pass).
  No control command was added; `ControlCommandsSnapshot` (EXIT=0) shows the command surface and
  the committed snapshot are unchanged.
* **Realtime.** The diff touches no process, render, play or mixer code: the only product file is
  a control command handler that runs on the control thread via `ControlRegistry::invoke`. The
  added lines build one `QString` id per entry on that thread; nothing was added to the audio
  thread.
* **Verdict scope.** The verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE code-citation item does not
  apply; the evidence that the defect was real before the change is the product code at the pre-fix
  lines quoted under "Evidence that it was real" (captured from this branch before editing) and the
  RED run above.
* **Gates and registration.** `feature_check.py` exits 0 with every row PASS (`gates-1.log`). No
  file was added, so `tests/fork-sources.txt` needs no change; the changed product file is
  already registered there (`tests/fork-sources.txt:1987`) and the test file is already in
  `tests/CMakeLists.txt:977` and `tests/upstream-modifications.txt:5958`.

## Other findings

Not fixed here (outside this finding's scope):

1. `vca.edit_split` names the clip that was cut (the left half) but not the id of the new right
   piece, while the single-clip `clip.split` reports both (`src/core/ControlCommandsClip.cpp:349-350`
   inserts `left` and `right`). A caller that wants to address the new piece has to re-enumerate.
   The finding asked for each edited clip's id, so only `clip` was added.
2. `docs/VCA-EDIT-GROUPS.md:172` (honest limit 3) still says a clip id is "index-derived ...
   the clip's ordinal in arrangement order", which the vocabulary header itself calls the old
   form ("was its arrangement ordinal", `include/ControlVocabulary.h:103-104`).
