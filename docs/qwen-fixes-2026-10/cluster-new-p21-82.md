FIXED

# Cluster new-p21-82: vca.remove undo silently loses the group when its id was reused

## Verdict: REAL (fixed)

Before the fix, `restoreGroup` (`src/core/ControlCommandsVca.cpp:108` in the
finding's numbering) re-created the removed group with its recorded id and
returned `nullptr` when that id was taken, and the undo lambda discarded the
result:

```cpp
VcaGroup* group = mixer->createVcaGroup(snap.name, snap.id);
if (group == nullptr) { return nullptr; }
...
[mixerRef, snap]() { restoreGroup(mixerRef, snap); }
```

`Mixer::createVcaGroup` allocated the lowest unused id
(`src/core/Mixer.cpp:1274-1287` before the fix), so a group created after the
remove reused the removed group's id and the undo reported success over a
group that was not restored.

Note on reachability, checked this session: through the journal alone,
undo is strict LIFO (`ProjectJournal::undo()` pops the top step and replays
its actions in reverse, `src/core/ProjectJournal.cpp:139-168`), so a purely
journaled intervening `vca.create` is itself undone first and frees the id
again. The loss needs a creation that is not on the journal above the remove
- the Mixer API directly (used unjournalled by `Mixer::loadSettings`'s
duplicate-id fallback, by the GUI/test seams, and whenever journalling is
off). That is the seam the regression test drives, and it is exactly the
contract `restoreGroup`'s own comment promised ("one control.undo puts the
whole group back").

## The fix (cause: id reuse, plus the two silent siblings)

1. **Allocation never reuses an id within a group set's lifetime.**
   `Mixer::createVcaGroup` (`src/core/Mixer.cpp:1272-1301`) now takes
   `m_nextVcaGroupId` (`include/Mixer.h:902-906`) instead of scanning for the
   lowest unused id. An explicit id (project load, undo restore) still works
   exactly as before and advances the counter past itself, so old projects
   load with the same group ids; only the next automatic id differs from the
   old lowest-free choice. The counter restarts only in `clearVcaGroups()`
   (`src/core/Mixer.cpp:1353-1367`), the fresh-mix boundary that
   `Mixer::loadSettings` crosses via `clear()` - where no undo snapshot of
   the old set is live. Exhaustion at `INT_MAX` returns `nullptr` instead of
   wrapping.

2. **Restore detects the collision instead of no-oping.** `restoreGroup`
   (`src/core/ControlCommandsVca.cpp:125-161`): if the recorded id is held by
   an explicit create, it restores the snapshot under a fresh automatic id
   (the same answer `Mixer::loadSettings` gives a duplicate id,
   `src/core/Mixer.cpp:3214-3221`) and only if
   even that fails reports through `recordActionRestoreFailure` so
   `control.undo` answers typed `Refused` instead of `undone: true`
   (the established channel, `include/ControlReversibility.h:514-539`).

3. **Undo/redo coherence for renumbered restores.** `vca.remove`'s recorded
   pair now shares a `RemoveRestoreState` (`src/core/ControlCommandsVca.cpp:96-100,249-275`):
   the undo stores the id the restore actually used, the redo deletes that
   group - never the holder of the original id - and a redo after a failed
   restore declines typed via `ProjectJournal::declineRedo` instead of
   deleting by a stale id.

4. **Sibling: `vca.create`'s redo** (`src/core/ControlCommandsVca.cpp:189-205`)
   had the same silent no-op shape
   (`if (vcaGroup(id) == nullptr) create...`). It now declines the redo typed
   when the id is held, keeping the step on the redo stack. The other
   id-based siblings (`vca.create` undo deleting by id, `vca.rename`'s
   undo/redo resolving by id at undo time) are safe once automatic allocation
   cannot reuse an id - which is the invariant their by-id resolution already
   assumed. No control commands were added and no registration changed.

No realtime impact: `createVcaGroup`/`clearVcaGroups` are control-thread only
(the `m_vcaGroups` comment at `include/Mixer.h:900`); the change adds one int
increment and the same linear scan the old allocation already did, nothing
on the audio thread.

## Regression tests

Two new slots in `tests/src/core/ControlVcaCommandsTest.cpp`:

- `undoingRemoveAfterInterveningCreateRestoresTheGroup` (line 670): create +
  assign + set_gain 0.5, `vca.remove`, intervening automatic
  `mixer->createVcaGroup` (the unjournalled seam), then `control.undo`.
  Asserts the intervening id differs, the original group is back under its
  own id with name/volume/member and published gain 0.5, the intervening
  group is untouched, and `control.redo` re-removes only the restored group.
- `undoingRemoveWhenItsIdIsTakenRestoresUnderAFreshId` (line 717):
  same setup, but the intervening group takes the recorded id explicitly.
  Asserts the snapshot is restored under a fresh id with its fader/member,
  the holder keeps the original id, and redo deletes the restored group -
  not the holder.

## Commands run (with EXIT codes)

All build/test output in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-82.r1/logs/`.

RED (tests written before the fix):

```
cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?   # EXIT=0
ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?          # EXIT=8
```
test-1.log: both new slots FAIL (`'intervening->id() != originalId' returned
FALSE`; group count `1` vs expected `2`), all 17 pre-existing slots PASS.

GREEN:

```
cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?   # EXIT=0
ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?          # EXIT=0
cmake --build build --target zene VcaGroupTest ControlVcaEditGroupsTest ControlVcaNestTest VcaRefreshAtomicityTest MixerToolsTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'VcaGroupTest|ControlVca|VcaRefreshAtomicityTest|MixerToolsTest' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?  # EXIT=8 (only failure: ControlVcaLockedEditsTest executable not built yet - Not Run)
cmake --build build --target ControlVcaLockedEditsTest VcaStripViewTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'ControlVcaLockedEditsTest|VcaStripViewTest' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?  # EXIT=0
cmake --build build --target MixingRoutingTest zene -j4 > .../logs/build-7.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R 'MixingRoutingTest' --output-on-failure > .../logs/test-7.log 2>&1; echo EXIT=$?  # EXIT=0
```
7 of the 8 suites in test-3 passed (VcaGroupTest, VcaRefreshAtomicityTest,
ControlVcaCommandsTest, ControlVcaEditGroupsTest, ControlVcaNestTest,
MixerToolsTest, ControlVcaCommands transcript); the 8th passed in test-4
once built.

Proof the tests catch the bug (procedure 4b):

```
git diff -- include/Mixer.h src/core/Mixer.cpp src/core/ControlCommandsVca.cpp > .../logs/fix.patch  # EXIT=0
git apply -R .../logs/fix.patch  # EXIT=0
cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?  # EXIT=8 (both new slots FAIL again)
git apply .../logs/fix.patch  # EXIT=0
cmake --build build --target ControlVcaCommandsTest -j4 > .../logs/build-6.log 2>&1; echo EXIT=$?  # EXIT=0
ctest -R ControlVcaCommandsTest --output-on-failure > .../logs/test-6.log 2>&1; echo EXIT=$?  # EXIT=0
```

A comment-only wording fix in the load path (`src/core/Mixer.cpp:3209-3211`)
followed; the final source was rebuilt and retested:
`build-8.log` EXIT=0, `test-8.log` EXIT=0 (ControlVcaCommandsTest).

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-82 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?
# EXIT=0 - RESULT: PASS, all 8 rows PASS (complexity and file-length: no new item in changed files)
```

## Self-check

Answers to the ASK items from `submit_check.py` (run on the committed tree,
`.../logs/submit-check-1.log`: RESULT: PASS - submit, with six `?` items):

1. **Regression test fails without the fix, passes with it.** Procedure 4b
   above: with `fix.patch` reverse-applied, `test-5.log` EXIT=8 (both new
   slots FAIL); with it applied, `test-6.log` EXIT=0. Same test file, same
   target, only the three product files differ between the runs.
2. **Deterministic, no timing/races.** No sleeps or wall-clock anywhere in
   the new slots. The seam is a direct synchronous
   `Mixer::createVcaGroup` call between `vca.remove` and `control.undo`
   (the unjournalled allocation path), and every value asserted (ids, gain
   0.5/0.75, member count) is set explicitly by the slot itself.
3. **Fix at the cause, complete across callers/siblings.** Cause is id
   reuse in `Mixer::createVcaGroup`, fixed there
   (`src/core/Mixer.cpp:1272-1301`, counter at `include/Mixer.h:902-906`).
   Every production caller of `createVcaGroup` was checked: `vca.create`
   (automatic id - now monotonic), `restoreGroup` (explicit snapshot id -
   now renumber-on-collision with shared undo/redo state,
   `src/core/ControlCommandsVca.cpp:125-161,249-275`), `vca.create` redo
   (explicit id - now declines typed on collision,
   `src/core/ControlCommandsVca.cpp:189-205`), and `Mixer::loadSettings`
   (explicit file id with duplicate fallback at
   `src/core/Mixer.cpp:3214-3221`, unchanged apart from the fallback now
   drawing a never-reused id). No other production caller allocates group
   ids (GUI group creation goes through `vca.create`).
4. **No collateral damage.** Old projects load exactly as before: explicit
   file ids are preserved and advance the counter, so a saved
   `<vcagroup id="N">` still loads as `vca-N` - proven by the
   `VcaGroupTest` save/load round trip and the `vca-0` load assertions,
   both passing (test-3.log). The only behaviour change is which id the
   next *automatic* group receives. The one limit added, id exhaustion at
   `INT_MAX` returning `nullptr`, cannot be hit by legitimate callers short
   of two billion groups in one group-set lifetime, and an explicit
   `INT_MAX` id from a file is still accepted once
   (`src/core/Mixer.cpp:1296-1299`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - the
   verdict is FIXED, a real defect (evidence under "Verdict: REAL" above).
6. **Sibling commands, one by one** (the checker lists: vca.assign,
   vca.color_members, vca.create, vca.edit_fade, vca.edit_move,
   vca.edit_slip, vca.edit_split, vca.edit_trim, vca.get_state, vca.list,
   vca.remove, vca.rename, vca.set_gain, vca.set_links, vca.set_mute):
   - `vca.create`, `vca.remove`: fixed directly - allocation (item 3),
     restore renumber + shared undo/redo state, create-redo decline.
   - `vca.rename`: resolves the group by id at undo time
     (`src/core/ControlCommandsVca.cpp:358-370`); monotonic ids are exactly
     the invariant that makes by-id resolution sound, so it needs no change.
   - `vca.assign`, `vca.set_gain`, `vca.set_mute` (and their unlisted
     siblings set_solo/unassign/track_add/track_remove in the same files):
     resolve the live group by id at command time and mutate
     properties/membership, allocating no ids; their undo steps are
     property/membership restores on that resolved group. Unaffected except
     that the id they resolve is now stable for the group set's lifetime.
   - `vca.set_links` (nest half): its apply step resolves by id at undo
     time (`src/core/ControlCommandsVcaNest.cpp:68`); same reasoning.
   - `vca.color_members` (mixer-tools half): reads live groups by id and
     paints members; allocates no ids. Unaffected.
   - `vca.edit_move`, `vca.edit_fade`, `vca.edit_slip`, `vca.edit_split`,
     `vca.edit_trim`: resolve the group once, then operate on clips/tracks;
     their undo is clip/track checkpoints, not group re-creation.
     Unaffected - and covered by ControlVcaEditGroupsTest /
     ControlVcaLockedEditsTest passing in test-3.log/test-4.log.
   - `vca.list`, `vca.get_state`: reads; they report whatever ids exist,
     monotonic or explicit, unchanged.
   Suites proving the siblings above still pass are in test-3.log
   (ControlVcaCommandsTest incl. the two new slots, ControlVcaEditGroupsTest,
   ControlVcaNestTest, VcaGroupTest, MixerToolsTest) and test-4.log
   (ControlVcaLockedEditsTest, VcaStripViewTest).
7. **Realtime/undo/registration** (from the brief's definition of done):
   nothing new allocates, locks, waits or logs on the audio thread
   (`createVcaGroup` is control-thread only and adds one int increment to
   the scan it already did); undo stays one recorded step; no control
   commands added - feature_check fork-sources and all-sources-reproduce
   PASS (`.../logs/feature-check-2.log`, EXIT=0 on the final source). No new
   product or test files: `Mixer.h`/`Mixer.cpp` are already registered
   upstream modifications and `ControlCommandsVca.cpp` is already in
   fork-sources, so no registration list changes were needed.
8. **No skips added:** neither new slot uses `QSKIP`, `QEXPECT_FAIL` or any
   skip; both run unconditionally on this platform.

## Other findings

None fixed here. Noted while checking siblings: `vca.create`'s undo and
`vca.rename`'s undo/redo still resolve/delete purely by id; they are correct
under the new never-reuse allocation for every production creation path, and
only an explicit-id create that deliberately reclaims a live snapshot's id
can confuse them - the restore path now survives that case by renumbering,
the others would act on the holder. Left as is: changing them to
identity-checked resolution would break merged-window undo, where a restore
legitimately re-creates the same id under a new object (the by-id design the
rename comment at `src/core/ControlCommandsVca.cpp:358-362` documents).
