FIXED

# Cluster 4910-port: undoing VCA removal can lose overlapping channel memberships

## Verdict: REAL (one sibling path remained)

- The control-command undo half was already fixed by cluster 4909:
  `restoreGroup` in `src/core/ControlCommandsVca.cpp:132` calls
  `group->addMember(member, true)`, so undoing `vca.remove` through
  `control.undo` restores a member shared with another group.
- The sibling restore path was not fixed. `Mixer::loadSettings` recreated each
  `<vcagroup>` member with `group->addMember(channel)` (formerly
  `src/core/Mixer.cpp:3309`, no `alongsideOthers`). `Mixer` is a
  `JournallingObject` (`include/Mixer.h:631`), so this loader is also what a
  journal restore of mixer state - the undo of a mixer checkpoint, and a
  project load - runs to recreate the groups. `VcaGroup::addMember`
  (`src/core/VcaGroup.cpp:105-112`) refuses a channel already in another group
  unless `alongsideOthers` is set, so a channel recorded in two groups
  (`vca.assign also:true`, `src/core/ControlCommandsVcaMix.cpp:416`) was
  silently dropped from every group after the first one naming it. The save
  side writes every group's members unconditionally
  (`src/core/Mixer.cpp:2926-2931`), so overlapping memberships were saved and
  then lost on restore.

## Fix (`src/core/Mixer.cpp:3309-3318`)

`Mixer::loadSettings` now calls `group->addMember(channel, true)` for a member
that passed the existing bounds checks (existing non-master channel; the
refusals at `src/core/Mixer.cpp:3301-3308` are unchanged). A recorded
membership was already valid when it was written, so this widens nothing on
the write path: `VcaGroup::addMember` still refuses a second group without
`alongsideOthers` for live assignment. The saved format is unchanged
(saveSettings untouched), and a project with no `<vcagroup>` elements or with
single-valued memberships loads exactly as before. No control command, schema
or undo step was added or changed.

Siblings checked - every product `addMember` call site:

- `src/core/ControlCommandsVca.cpp:132` (`restoreGroup`, the 4909 fix): already `true`.
- `src/core/ControlCommandsVcaMix.cpp:416` (`vca.assign`): passes the caller's `also` flag; correct.
- `src/core/ControlCommandsVcaMix.cpp:434` (redo of assign): replays the captured `also`; correct.
- `src/core/ControlCommandsVcaMix.cpp:494` (undo of `vca.unassign`): passes `sharedElsewhere(...)` computed before removal; correct.
- `src/core/Mixer.cpp:3318` (`loadSettings`): was the only remaining recorded-restore call without it; fixed here.

## Regression test (`tests/src/core/VcaGroupTest.cpp:974`)

`overlappingMembershipSurvivesMixerRestore`: channels 2 and 7 are put in two
groups at once (faders 0.5 and 0.25, so the published gain is the product
0.125), the mixer state is saved, the second group is deleted, and the saved
state is restored through `loadSettings` - the delete-then-restore shape of
undoing that group's removal through the mixer-state path. It asserts both
loaded groups contain both shared channels and that channel 2 and 7 publish
0.125 again. Without the fix the restored second group is empty and the
channels publish 0.5 only.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4910-port.r2/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target VcaGroupTest -j4 > build-1.log` | 0 |
| RED test | `ctest -R '^VcaGroupTest$' --output-on-failure > test-1.log` (from `build/tests`) | 8 (new slot FAIL: `loadedSecond->contains(2) && loadedSecond->contains(7)` returned FALSE; the other 23 slots PASS) |
| GREEN build | `cmake --build build --target VcaGroupTest zene -j4 > build-2.log` | 0 |
| GREEN test | `ctest -R '^VcaGroupTest$' --output-on-failure > test-2.log` | 0 |
| Family build | `cmake --build build --target VcaRefreshAtomicityTest ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaNestTest ControlVcaLockedEditsTest VcaStripLifetimeTest VcaStripViewTest -j4 > build-3.log` | 0 |
| Family test | `ctest -R Vca --output-on-failure > test-3.log` | 0 (9/9: VcaGroupTest, VcaRefreshAtomicityTest, ControlVcaCommandsTest, ControlVcaEditGroupsTest, ControlVcaNestTest, ControlVcaLockedEditsTest, VcaStripLifetimeTest, VcaStripViewTest, ControlVcaCommands) |
| 4b save patch | `git diff -- src/core/Mixer.cpp > logs/fix.patch` | 0 |
| 4b revert fix | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild, fix absent | `cmake --build build --target VcaGroupTest -j4 > build-4.log` | 0 |
| 4b test, fix absent | `ctest -R '^VcaGroupTest$' --output-on-failure > test-4.log` | 8 (same FAIL line, 23 passed / 1 failed) |
| 4b reapply fix | `git apply logs/fix.patch` | 0 |
| 4b rebuild + test, fix present | `cmake --build build --target VcaGroupTest zene -j4 > build-5.log`, then `ctest -R '^VcaGroupTest$' --output-on-failure > test-5.log` | 0 / 0 (100% passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` | 0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |

Registration: `tests/upstream-modifications.txt` gained one line for
`src/core/Mixer.cpp` (already registered there for earlier clusters; the file
still ends with a newline). No new file, so no `tests/fork-sources.txt` entry.

## Self-check

- Regression test FAILS without the fix and PASSES with it: test-4.log EXIT 8
  with the product change reverted by `git apply -R`, test-5.log EXIT 0 after
  `git apply` restored it (and the original RED in test-1.log EXIT 8 before
  the fix was written).
- Deterministic: no wall-clock timing, sleeps, threads or races. The test
  injects fixed fader values (0.5, 0.25) and channel indices (2, 7), drives
  `saveSettings`/`deleteVcaGroup`/`loadSettings` synchronously on the test
  thread, and compares the published gain bit-exactly against the product
  0.125 (both factors are exact binary fractions).
- Fix at the cause, complete: the cause is the recorded-restore call refusing
  an already-valid overlapping membership. Every product `addMember` caller
  and sibling was enumerated above; the loader was the only recorded-restore
  site still passing the default, and it now matches `restoreGroup`
  (`ControlCommandsVca.cpp:132`). Live assignment still refuses a second
  group without `also:true` (`ControlCommandsVcaMix.cpp:416`), and
  `membershipIsSingleValuedAndSurvivesChannelEdits` still passes inside
  VcaGroupTest (test-3.log, family EXIT 0).
- No collateral damage: saveSettings and the file format are untouched;
  single-valued and group-less projects take the same path as before except
  that a channel already in another group is no longer refused - which is
  exactly the recorded overlapping state. `legacyProjectLoadsAndRendersUnchanged`
  and `groupingSurvivesSaveAndReload` pass in the same run. No new limit or
  check was added; the loader's existing channel-bounds refusals are unchanged.
- ALREADY-FIXED / FALSE-POSITIVE evidence (for the control-undo half only):
  the 4909 fix is present at `src/core/ControlCommandsVca.cpp:132` and its
  test `undoingRemoveRestoresASharedMember` passes (ControlVcaNestTest in the
  family run, test-3.log). The remaining defect was in the un-fixed sibling
  loader, so the verdict for this cluster is FIXED, not ALREADY-FIXED.
- Realtime / undo: nothing runs on the audio thread. `loadSettings` and
  `addMember` are control-thread restore code; the only audio-facing effect is
  the existing `refreshGroups()` publish of per-channel gains, which already
  multiplies overlapping groups (`src/core/Mixer.cpp:1392-1394`). No new
  control command was added, so the ControlCommandsSnapshot canary is
  untouched, and undo remains the one recorded step `vca.remove` already had.
  No GUI file was changed (the GUI Remove action invokes the unchanged
  `vca.remove` command), so no GUI harness/screenshot applies. TSan does not
  run on this box; the change is control-thread only and adds no shared state.
- Portability: the change is one boolean argument plus a comment - no Qt or
  platform API - so Qt 5.15 / MSVC / macOS are unaffected.

## Other findings

- None in scope. A hand-edited file that lists one channel in several
  `<vcagroup>` elements now loads that recorded overlap instead of keeping
  only the first group's membership; that is the same recorded-state rule the
  other loader fields follow, and overlapping membership is a supported
  shape the application itself writes.
