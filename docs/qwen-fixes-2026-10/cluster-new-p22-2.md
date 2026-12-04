FIXED

cluster new-p22-2 - "clip.set_mute records an undo step even when the value is unchanged"
(`src/core/ControlCommandsClipMute.cpp`, historical line 119).

## Verdict: FIXED (REAL, one cause)

The finding is real. `clip.set_mute` wrote the clip's mute and returned a
`__transaction` descriptor on every call, including a call that asked for the mute the clip
already carried. `ControlRegistry` refuses to treat such a call as "changed nothing" precisely
because the result carries a transaction (`src/core/ControlRegistry.cpp:322-333`, the guard at
`:324` returns false when `__transaction` is present), so it recorded a transaction whose
journal step is 0. `BoolModel::setValue` does not checkpoint an unchanged value, so there is no
step under that record. The record is then downgraded to `reversible:false`
(`src/core/ControlRegistry.cpp:661-668`), and the NEXT `control.undo` meets it first
(`src/core/ControlCommandsControl.cpp:432-439`): the engine refuses `irreversible` -
"no journal step was recorded for this inverse, so unwinding the journal now would take back an
OLDER edit" - and the real mute edit underneath stays. That is the "spurious undo step that
shadows the previous real edit" the finding describes.

Every other clip/track write of one model in this family already carries the guard:
`clip.set_record` (`src/core/ControlCommandsClipRecord.cpp:82-89`, the sibling the finding
names) and `clip.set_gain` (`src/core/ControlCommandsClipEdits.cpp:362`). The clip mute was the
one that did not.

## The fix

| File:line | Change |
|---|---|
| `src/core/ControlCommandsClipMute.cpp:111-126` | `wanted` is read once; when it equals `previous`, the handler returns the unchanged state `{clip, muted}` and writes neither the model nor a transaction. The change path is untouched and now uses the same `wanted` value. |

The reply keeps the schema's two keys, so a client cannot tell the two paths apart by the shape
of the answer - the same contract `clip.set_record` states for its own guard. No control command
was added, so the `ControlCommandsSnapshot` canary does not move; no description, schema, saved
attribute or loader changed, so old projects load exactly as before and a no-op no longer writes
a `<z:change>` provenance entry either (`ControlRegistry.cpp:671` is not reached).

## Regression test

`tests/src/core/ReversibilityUndoTest.cpp:261-297`,
`clipMuteNoOpRecordsNoUndoStepThatShadowsTheRealEdit`:

1. add a track and a clip; `clip.set_mute {muted:true}` (the REAL edit) - the clip is muted;
2. the same call again - both calls answer `ok`, the reply names the clip and reports
   `muted:true`;
3. ONE `control.undo` (`REV_UNDO_OR_FAIL`) must take the REAL edit back: the clip must be
   unmuted, and the newest `clip.set_mute` record must be the real, reversible one.

Without the fix step 3 fails with the engine's own typed refusal (see the RED log below);
with it, exactly one record exists for the two calls and one undo unmutes the clip.

Test matrix (the area has no exhaustion or reconfiguration path of its own):

| Path | Covered by |
|---|---|
| normal change | step 1-2 above, plus `scalarsAndFlowsUndoToTheirPreCommandState` (`clip.set_mute` set/read back/undo) |
| no-op repeat | the new slot, steps 2-3 |
| failure | unknown clip id still refuses typed through `resolveAnyClip` before the new guard; `ControlSampleBakeGuardTest` and `clip.set_record`'s no-op assertion in `tests/control-audio-editing.py` are unchanged and green |
| exhaustion / caps | none - the fix adds no bound, cap or limit |
| audio thread | the handler runs on the control thread; no render/process/play-handle code is touched, and the guard only reads one bool |
| platforms | plain C++20 and Qt containers, no platform-specific API, no new header |

## Commands and exit codes (this session, logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-2.r1/logs`)

| Command | EXIT | Log |
|---|---|---|
| `cmake --build build --target ReversibilityUndoTest -j4` | `BUILD_EXIT=0` | `build-1.log` |
| `ctest -R '^ReversibilityUndoTest$' --output-on-failure` (from `build/tests`), test-first, before any product change | `CTEST_EXIT=8` | `test-1-red.log` |
| `cmake --build build --target zene ReversibilityUndoTest -j4` with the fix | `BUILD_EXIT=0` | `build-2-green.log` |
| `ctest -R '^ReversibilityUndoTest$' --output-on-failure` with the fix | `CTEST_EXIT=0` | `test-2-green.log` |
| `cmake --build build --target ReversibilityContractTest ReversibilityUndoDeviceTest UnmuteChaseTest -j4` | `BUILD_EXIT=0` | `build-3-family.log` |
| `ctest -R 'Reversibility\|UnmuteChase' --output-on-failure` | `CTEST_EXIT=8` | `test-3-family.log` |
| `cmake --build build --target ladspaeffect ControlArmReversibilityTest -j4` | `BUILD_EXIT=0` | `build-4-family-deps.log` |
| `ctest -R 'Reversibility\|UnmuteChase' --output-on-failure` | `CTEST_EXIT=8` | `test-4-family.log` |
| `cmake --build build --target amplifier -j4` | `BUILD_EXIT=0` | `build-5-amplifier.log` |
| `ctest -R 'Reversibility\|UnmuteChase' --output-on-failure` | `CTEST_EXIT=0` (6/6) | `test-5-family.log` |
| `git diff -- src/core/ControlCommandsClipMute.cpp > .../logs/fix.patch` | `DIFF_EXIT=0` | `fix.patch` |
| `git apply -R .../logs/fix.patch` | `APPLY_REVERSE_EXIT=0` | - |
| `cmake --build build --target zene ReversibilityUndoTest -j4` (fix reverted) | `BUILD_EXIT=0` | `build-6-red-proof.log` |
| `ctest -R '^ReversibilityUndoTest$' --output-on-failure` (fix reverted) | `CTEST_EXIT=8` | `test-6-red-proof.log` |
| `git apply .../logs/fix.patch` | `APPLY_FORWARD_EXIT=0` | - |
| `cmake --build build --target zene ReversibilityUndoTest -j4` (fix restored) | `BUILD_EXIT=0` | `build-7-green-proof.log` |
| `ctest -R 'Reversibility\|UnmuteChase' --output-on-failure` (fix restored) | `CTEST_EXIT=0` (6/6) | `test-7-green-proof.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `GATES_EXIT=0`, `RESULT: PASS` | `gates-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-2` (before the commit and this report) | `SUBMIT_EXIT=1` | `submit-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-2` (after the commit, with this report) | `SUBMIT_EXIT=0`, `RESULT: PASS` | `submit-2.log` |

The RED-proof run (fix reverted) failed exactly on the shadowing, not on a compile error:

```
FAIL!  : ReversibilityUndoTest::clipMuteNoOpRecordsNoUndoStepThatShadowsTheRealEdit()
'_rev_undo.ok' returned FALSE. (cannot undo 'clip.set_mute' (class 'true_inverse'): ...
[no journal step was recorded for this inverse, so unwinding the journal now would take back an
OLDER edit than the one asked for; ProjectJournal (Clip mute BoolModel checkpoint)];
there is no fallback: the change cannot be reversed)
   Loc: [../../tests/src/core/ReversibilityUndoTest.cpp(292)]
```

The same file with the fix restored: `100% tests passed out of 6`, `CTEST_EXIT=0`.

Two runs were red for reasons outside the bug, and both were build-tree gaps, not code:
`ControlArmReversibilityTest` had never been built, and `ReversibilityUndoDeviceTest` /
`ControlReversibilityTranscript` need the `ladspaeffect` and `amplifier` plugin binaries.
They were built (rows above) and the family went green; `test-4-family.log` shows the
`amplifier`-related transcript failure is the missing plugin, and the LADSPA segfault there
disappeared once the plugin existed. On the committed tree the family run is `test-7-green-proof.log`.

## Callers and siblings checked

* `ClipView::toggleMute` (`src/gui/clips/ClipView.cpp:1357-1359`) dispatches
  `muted = !clip->isMuted()`, so the guard can never fire from the GUI gesture; the GUI is
  unchanged and needs no screenshot (no file under `src/gui` changed).
* `Clip::toggleMute()` (`src/core/Clip.cpp:388-391`) writes `!isMuted()` - same answer.
* `resolveAnyClip` runs BEFORE the guard, so an unknown id or a pattern-store clip resolves
  exactly as before and a refusal is still a refusal.
* The change path keeps its one-step BoolModel checkpoint and its transaction, so
  `ReversibilityUndoTest::scalarsAndFlowsUndoToTheirPreCommandState`,
  `UnmuteChaseTest::clipUnmuteThroughControlRegistryChasesTheNoteOnce` (journal depth +1 after
  an idempotent repeat) and the GUI's unmute chase keep their behaviour.
* `ControlReversibilityTableLive.cpp:112` still classifies `clip.set_mute` as `true_inverse`;
  the registry's `changedNothing` now recognises the no-op and records nothing.
* `track.set_mute` is the same shape but a different command (see Other findings); it was not
  changed here.

## No collateral damage

Saved bytes: no attribute, schema, description or loader changed. A no-op now also stops writing
a provenance `<z:change>`, which is the intended "records nothing". No limit or check was added,
so no caller can be newly refused. Undo stays one honest step: the change path is byte-identical
in behaviour and the no-op adds no record.

## Self-check

* The regression test FAILS with the product change reverted and PASSES with it (exit codes).
  Reverted: `git apply -R .../fix.patch` (`APPLY_REVERSE_EXIT=0`), `cmake --build ...`
  (`BUILD_EXIT=0`, `build-6-red-proof.log`), `ctest -R '^ReversibilityUndoTest$'`
  (`CTEST_EXIT=8`, `test-6-red-proof.log`, the `_rev_undo.ok` failure quoted above).
  Restored: `git apply .../fix.patch` (`APPLY_FORWARD_EXIT=0`), `cmake --build ...`
  (`BUILD_EXIT=0`, `build-7-green-proof.log`), the same ctest (`CTEST_EXIT=0`, 6/6,
  `test-7-green-proof.log`). The first test-first RED is `test-1-red.log` (`CTEST_EXIT=8`).
* The test is deterministic: no wall clock, no sleep, no thread, no audio rendering. It drives
  `ControlRegistry::invoke` directly and reads state back through `arrangement.get_state`
  (`clipMuted`) and `control.transactions` (`stateOf`); the only "timing" is the journal's own
  step serial, read synchronously.
* The fix is at the cause and complete: the guard sits in the one handler every caller reaches
  (agent, GUI `ClipView::toggleMute`, `Clip::toggleMute`), before the model write and the
  transaction, and the callers/siblings listed above were checked and stay consistent.
* No collateral damage: no saved-data change, no new limit, no behaviour change outside the
  no-op; `clip.set_mute`'s change path, its class and its one-step checkpoint are as before.
* ALREADY-FIXED / FALSE-POSITIVE: not claimed. The verdict is FIXED; the pre-fix code is the
  evidence (`ControlCommandsClipMute.cpp:111-126` before this change had no comparison between
  the requested and current value).

## Other findings

* `track.set_mute` (`src/core/ControlCommandsArrangement.cpp:437-458`) has the same shape
  without a guard, and it calls `getMutedModel()->addJournalCheckPoint()` unconditionally, so
  an idempotent `track.set_mute` leaves an explicit empty journal step plus a transaction
  record. Same class of defect, different command and different mechanism; not part of this
  finding and not changed here.
* This build tree had no `ladspaeffect`/`amplifier` plugin binaries and no
  `ControlArmReversibilityTest` binary, which made three unrelated tests in the
  `ctest -R Reversibility` family red until they were built. Worth a tree-health check, not a
  code defect.
