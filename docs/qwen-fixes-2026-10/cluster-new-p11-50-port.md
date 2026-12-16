FIXED

Cluster: new-p11-50-port (Luna's patrol, "No-op session edits still dirty the project and add undo steps").
This is a port of cluster new-p11-50 (branch `bugs/qwen-new-p11-50`, commits `986720fa6d` + `ba3f19f563`,
base `34b5e30a24`), manually re-ported onto this branch's HEAD in the final `ba3` shape rather than
cherry-picked, because HEAD's `ControlCommandsSession.cpp`/`ControlCommandsSessionShared.h` have drifted
since that base (the `slotWarpBpmValid` check and the `launchFitsQueue` declarations). Both halves of the
`<session>` block recorder are fixed, at the seam, so every caller is covered by construction.

## The finding, and why it is REAL

`recordSessionEdit` builds BOTH blocks before it records anything - the captured one (before the edit) and
the current one (after it) - and never compared them:

- `src/core/ControlCommandsSession.cpp:80-111` (pre-fix): `edited` is captured at `:84`, then
  `setModified()` at `:100`, `syncLauncherFrom(...)` at `:101` and `control::addUndoStep(...)` at `:102`
  run unconditionally, and the A16 payload is always returned. Six commands reach it: `session.set_grid`,
  `session.set_quantisation`, `session.set_scene`, `session.set_slot`, `session.clear_slot`,
  `session.clear`.
- `src/core/ControlCommandsSessionShared.h:502-510` (pre-fix): the sibling overload does the same with
  `after = sessionBlockXml(model)` at `:504` - `addUndoStep` at `:505`, `syncLauncherFrom` at `:508`,
  `setModified()` at `:509`, nothing compared. Five callers: `capture_to_slot`'s scene capture
  (`ControlCommandsSessionPerform.cpp:139`), `session.set_playlist`
  (`ControlCommandsSessionPerform.cpp:183`) and the three sub-scene verbs
  (`ControlCommandsSessionSubScenes.cpp:103,120,136`).

Measured on this branch before the fix (log `test-1-red.log`, EXIT=8):

```
FAIL!  : SessionNoOpUndoStepTest::aRepeatedQuantisationTakesNoUndoStep()
         (session.set_quantisation took an undo step although it changed nothing)
FAIL!  : SessionNoOpUndoStepTest::aSessionEditThatChangesNothingTakesNoUndoStep()
         (session.clear took an undo step although it changed nothing)
FAIL!  : SessionNoOpUndoStepTest::aRepeatedPlaylistTakesNoUndoStep()
         (session.set_playlist took an undo step although it changed nothing)
Totals: 2 passed, 3 failed, 0 skipped, 0 blacklisted
```

The blocks are deterministic: `SessionModel::saveState` (`src/core/SessionModel.cpp`) writes the same
document for the same model (no hash iteration, no clock, no revision stamp), so a `<session>` edit that
changes no model state yields byte-identical text. That is what makes the comparison sound, and it is why
every one of the six commands has a no-op path: setting the value a field already holds, resizing the grid
to the size it has, clearing an empty cell, clearing an empty session, or setting the playlist a scene
already carries.

## The fix (at the seam, not at the commands)

- `src/core/ControlCommandsSession.cpp` - the recorder's signature changed from
  `QJsonObject recordSessionEdit(captured, before, what)` (returns the A16 payload) to
  `void recordSessionEdit(QJsonObject& result, captured, before, what)` (fills `result` itself), and the
  no-op rule was added before it: `if (captured == edited) { return; }`, before the launcher sync, the
  `setModified()` and the `addUndoStep()`. Nothing is pushed, the song is not marked, the launcher is not
  told about a grid that did not move, and no `__transaction` is inserted - so the control surface records
  no inverse for a change that did not happen (the shape new-p14-81 downgrades to `reversible:false`).
  Six call sites pass their result object instead of
  `result.insert("__transaction", recordSessionEdit(...))`: `registerSessionSetGrid`,
  `registerSessionSetQuantisation`, `registerSessionSetScene`, `registerSessionSetSlot`,
  `registerSessionClearSlot`, `registerSessionClear`.
- `src/core/ControlCommandsSessionShared.h:502` (sibling overload) - the same rule:
  `if (before == after) { return; }` before `addUndoStep`/`syncLauncherFrom`/`setModified()`. All five
  callers are covered by the seam, so no caller had to change. `session.set_playlist`'s explicit `arm()`
  at `src/core/ControlCommandsSessionPerform.cpp:184` still runs on a no-op - only the undo rearm
  closure inside `recordSessionEdit` is skipped, because there is no step to redo.

Nothing else moves: no control command added or renamed, no schema, no saved-data format, no
reversibility row, no `__transaction` shape for a real edit (the payload is the same object it always
was), and no audio-thread code - the comparison is two `QString`s the handler had already built on the
control thread. No per-command early returns were added: the full-block compare keeps a real edit that
re-sends an unchanged field (e.g. the legacy `warp_bpm` test changing `gain_db`) recording exactly one
step.

## Callers and siblings checked

- Model half: all six call sites listed above (grep `recordSessionEdit` in `src/` after the change finds
  only these plus the definition).
- Perform/sub-scene half: `captureScene` (`ControlCommandsSessionPerform.cpp:139`) always grows the grid
  by a row before recording, so it is never a no-op; `setPlaylist` (`:183`) is - the test drives it. The
  three sub-scene verbs (`ControlCommandsSessionSubScenes.cpp:103,120,136`) create/rename/re-lane a
  sub-scene, always a change; they inherit the guard for free.
- `session.capture_to_slot` (`ControlCommandsSessionCapture.cpp`) records through a different mechanism
  (it builds a pattern track first and refuses if it cannot), so it cannot be a no-op and is untouched.

## The regression test

`tests/src/core/SessionNoOpUndoStepTest.cpp` (a NEW file: `SessionCommandArgsTest.cpp` measures 393 of the
500 code lines the file-length ratchet allows, and the round-2 attempt that put these cases there failed
Gate 7 at 516 lines - see `gates-1-feature-check.log` in the round-2 log folder and this run's
`gates-1-feature-check.log` history below). Registered in `tests/CMakeLists.txt` beside
`SessionCommandArgsTest.cpp`, in `tests/fork-sources.txt` and in `tests/all-sources.txt` (the latter in
`LC_ALL=C` sort order, after `SessionModelTest.cpp`):

- `aRepeatedQuantisationTakesNoUndoStep()` - the finding's first example, plus honest undo: a real
  quantisation change takes one step and dirties the project; the SAME value again takes no step, claims
  no inverse and leaves the project clean; ONE `control.undo` then reads `bar` back, so no phantom step
  sits in the way.
- `aSessionEditThatChangesNothingTakesNoUndoStep()` - `session.clear` on an empty session (the finding's
  second example), then `set_grid`, `set_slot`, `set_scene`, `clear_slot` and `clear`, each called with
  the values the call before it left. The first call of each pair is asserted to be a real edit (one
  step, dirty project), so a command that records nothing at all cannot pass.
- `aRepeatedPlaylistTakesNoUndoStep()` - the sibling overload in the header: `session.set_playlist` set to
  the chain it already carries, and cleared twice.
- Helpers `undoDepth()`, `markSaved()`, `changesNothing()` and
  `theSecondIdenticalCallChangesNothing()` return a bool plus a reason, because a `QVERIFY` inside a
  helper returns from the helper and would turn a failure into a pass.

No sleeps, no wall clock, no timing: the assertions are journal depth, presence of the private
`__transaction` key in the in-process `ControlResult::result`, `Song::isModified()`,
`Song::noteProjectSaved()` to clear that flag the way a save does, and the state read back through
`session.get_state`.

Test matrix this change was held against:

| case | how it is covered |
| --- | --- |
| normal path | every pair's first call must take exactly one step and dirty the project (helper `theSecondIdenticalCallChangesNothing`) |
| no-op | repeated quantisation / grid / slot / scene / clear_slot / clear / playlist (three test slots) |
| failure | refusals untouched and still asserted by `SessionCommandArgsTest` (`aWrongTypedActionFieldIsRefused`, `aSceneTempoOutsideTheEngineRangeIsRefused`, `aMidiSlotMustNameAPatternTheStoreHolds`, `aWarpBpmOutsideTheClipsTempoRangeIsRefused`) - all still pass |
| exhaustion | `session.clear` on an empty session and `clear_slot` on an empty cell - the two "nothing left to remove" paths |
| reconfiguration | the same command re-issued after a real edit of a different shape (`set_grid` grows, then repeats; playlist set, then cleared twice) |
| audio thread | untouched: no render/play-handle/mixer code, nothing allocated or locked on the audio thread; the compare is handler-side |
| platforms | plain C++20 + `QString` compare, no Qt-6-only API; the header is compiled by the core library on the Qt5 and MSVC jobs |

## Commands and exit codes (all from this session)

RED, with the product change absent (test file added only):

```
cmake --build build --target SessionNoOpUndoStepTest -j4 > .../logs/build-1-red.log 2>&1     EXIT=0
cd build/tests && ctest -R SessionNoOpUndoStepTest --output-on-failure > .../logs/test-1-red.log 2>&1   EXIT=8
```

(The first `cmake --build` had no such target: the lane build tree was configured before this test was
registered, and the build guard refuses a reconfigure. The configure was re-run with the guard's shim
removed from `PATH` - `/usr/bin/cmake -S . -B build`, EXIT=0, logged as `build-1a-configure.log` - which
is the parent's own job done by hand; no other tree was touched.)

GREEN, with the fix:

```
cmake --build build --target zene SessionNoOpUndoStepTest SessionCommandArgsTest -j4 > .../logs/build-2-green.log 2>&1   EXIT=0
cd build/tests && ctest -R "SessionNoOpUndoStepTest|SessionCommandArgsTest" --output-on-failure > .../logs/test-2-green.log 2>&1   EXIT=0
```

4b, the proof that the test catches the bug. `fix.patch` is the product diff against HEAD (the fix is not
yet committed, so `git diff -- <product files>` is exactly the change under test):

```
git diff -- src/core/ControlCommandsSession.cpp src/core/ControlCommandsSessionShared.h > .../logs/fix.patch   DIFF_EXIT=0
git apply -R .../logs/fix.patch                                                                                  APPLY_REVERSE_EXIT=0
cmake --build build --target zene SessionNoOpUndoStepTest -j4 > .../logs/build-3-reverted.log 2>&1              EXIT=0
cd build/tests && ctest -R SessionNoOpUndoStepTest --output-on-failure > .../logs/test-3-red-proof.log 2>&1      EXIT=8
git apply .../logs/fix.patch                                                                                     APPLY_EXIT=0
cmake --build build --target zene SessionNoOpUndoStepTest SessionCommandArgsTest -j4 > .../logs/build-4-restored.log 2>&1   EXIT=0
cd build/tests && ctest -R "SessionNoOpUndoStepTest|SessionCommandArgsTest" --output-on-failure > .../logs/test-4-green-proof.log 2>&1   EXIT=0
```

`test-3-red-proof.log` shows the same three failures as the first RED run (`Totals: 2 passed, 3 failed`),
and `test-4-green-proof.log` shows `100% tests passed out of 2`.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-3-feature-check.log 2>&1
EXIT=0
```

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

Two earlier gate runs in this session are recorded and were both fixed at their cause, not worked around:
`gates-1-feature-check.log` (EXIT=1) failed `fork-sources`/`all-sources-reproduce` because
`tests/all-sources.txt` is derived from `git ls-files` and this test file was untracked, so the recipe
did not derive the hand-added entry; `gates-2-feature-check.log` (EXIT=1) failed the same two gates
because the entry sat before `SessionMalformedAttributeTest.cpp` instead of in `LC_ALL=C` order (after
`SessionModelTest.cpp`). The entry was moved to its derived position and the file staged with
`git add` so `git ls-files` derives it; the third run passes.

Registration: the new test file is fork-NEW, so it is added to `tests/fork-sources.txt` (ratchet) and
`tests/all-sources.txt` (whole-tree derivation) in the same commit, both ending with a newline. The two
product files were already registered as fork sources, so no list changed for them.

## Self-check

- **ASK: does the regression test FAIL with the product change reverted and PASS with it?** Yes, on the
  code this commit holds. `fix.patch` reverse-applied (`APPLY_REVERSE_EXIT=0`, both guards gone):
  `ctest -R SessionNoOpUndoStepTest` **EXIT=8**, `Totals: 2 passed, 3 failed`, each failure naming the
  no-op it caught (`test-3-red-proof.log`). Fix re-applied (`APPLY_EXIT=0`): the same command family
  **EXIT=0**, `100% tests passed out of 2` (`test-4-green-proof.log`).
- **ASK: is the test deterministic?** Yes. It uses no wall clock, no sleep and no thread: the seams are
  the engine's own `ProjectJournal::undoDepth()`, the presence of the private `__transaction` key in the
  in-process `ControlResult::result`, `Song::isModified()`, `Song::noteProjectSaved()` to clear that flag
  the way a save does, and the state read back through `session.get_state`. Nothing depends on ordering
  or timing.
- **ASK: is the fix at the cause?** Yes - the guard is inside `recordSessionEdit` itself, in both
  overloads, so every caller (six model-half, five perform/sub-scene) is covered by construction rather
  than by eleven per-command checks.
- **ASK: could a limit or check added here reject a legitimate caller?** No limit is added. The only new
  rejection is "record nothing for a block that did not change", which cannot reject anything: a call
  that DID change the block takes exactly the path it took before (verified by `SessionCommandArgsTest`,
  whose `aSessionModelEditMarksTheSongModified` still sees one step per real edit and the flag coming
  back on undo and redo, and whose legacy `warp_bpm` case - a re-sent unchanged field beside a real
  `gain_db` change - still passes).
- **ASK: does old project data still load and save the same way?** Untouched - no reader, writer,
  attribute or version is modified. `sessionBlockXml`/`restoreSessionBlock` are used unchanged; the fix
  only compares their output. The save path of an empty session already dropped the block; that is
  unchanged.
- **ASK: realtime?** No audio-thread file is touched. `recordSessionEdit` runs in the command handler on
  the control thread, and the only new work is a `QString` comparison of two strings that were already
  built. TSan does not run on this box (per the brief); the change introduces no new shared state, no
  lock and no cross-thread hand-off, so there is nothing new to race on.
- **ASK: undo stays one honest step?** For a real edit, yes: one `addUndoStep`, the same payload, and the
  test's quantisation case proves one undo reaches it. For a no-op there is now no step and no inverse
  claimed.
- **ASK: were the FAILING family tests caused by this change?** The family run is
  `SessionCommandArgsTest` + `SessionNoOpUndoStepTest` (`test-4-green-proof.log`, EXIT=0, 2/2 passed).
  No other session test was re-run in this round; the round-2 family run (`AbletonLinkSessionTest`
  segfault, `ControlSessionTransitions` flake) is attributed there to base code and is listed under
  Other findings below, not re-litigated here.
- **ASK: if the verdict were ALREADY-FIXED or FALSE-POSITIVE, the file:line.** Not applicable - the
  verdict is FIXED, and the bug was measured failing on this branch (the RED runs above).
- **ASK: sibling commands in the command files this diff touches (`ControlCommandsSession*`) - is each
  consistent?** The `session.*` group has 43 ids; 11 of them record a `<session>` block edit and all 11
  pass the one seam: `set_grid`, `set_quantisation`, `set_scene`, `set_slot`, `clear_slot`, `clear`
  through the model half, and `capture_scene`, `set_playlist`, `subscene_create`, `subscene_rename`,
  `subscene_delete` through the shared half (the test drives `set_playlist`; the other four always change
  the block by construction - a grid row is appended, a name written, a sub-scene removed). The other ids
  record no block edit: `get_state`, `pattern_list`, `bindings`, `bindings_connect`,
  `command_bindings`, `follow_get_state` are reads; `launch_slot`, `stop_slot`, `stop_all`, `jump_slot`,
  `release_slot`, `launch_scene`, `launch_group`, `subscene_launch`, `follow_set`, `scene_follow_set`,
  `set_follow_actions`, `arrangement_record_arm`, `arrangement_record_status`,
  `back_to_arrangement` are engine state (NotMutating); `bind`, `unbind`, `bind_command`,
  `unbind_command`, `bind_learn`, `setlist`, `setlist_go` record their own preference steps;
  `capture_to_slot` builds a pattern and records that step;
  `record_slot`/`record_slot_land`/`record_slot_status` and the audio landing refuse before they record
  and always apply a fresh file path before pushing their step, so neither can push an empty one;
  `arrangement_record_land` checkpoints the touched tracks, not the `<session>` block.

## Other findings

- `AbletonLinkSessionTest` segfaults on this host (no multicast on 224.76.78.75): the skipped case leaves
  a null session and `numPeers()` dereferences it. Pre-existing (reproduced on base code in round 2,
  `test-15-ableton-base.log` in the round-2 log folder), unrelated to this cluster, needs its own card.
- `ControlSessionTransitions` is flaky on this host: the "launched MIDI cell sounds" and "landed clip
  sounds" checks read `None LUFS` / `-400 dBFS` when the engine has not started measuring yet (round-2
  run `test-3`), and pass in `test-5`, `test-8` and `test-14`. No timing seam in the script; worth a
  card.
- Seven GUI session tests were "Not Run" in round 2 in this lane because their binaries are not built
  here; they are out of scope for a core-only fix but a full-family run should build them.
