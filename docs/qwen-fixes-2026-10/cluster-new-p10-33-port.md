FIXED

# cluster new-p10-33-port: accepted muted-clip identity fix ported to the lane tree

The accepted fix and regression test from `bugs/qwen-new-p10-33` (`8e2485c877`) were ported onto this
lane's tree, which is based on `050/m0-train-83` (`6eb5ab5b31`; it carries the 050/m0-train-81 line and
all of its tests). The original manifest patch hunk was not replayed blindly: every train test and every
manifest entry was kept, and the new test plus the new-p10-33 documentation entries were added alongside
them.

## Verdict evidence (REAL, fixed at the cause)

The freeze record previously held only `(startTicks, lengthTicks)` and every reader resolved it to the
first clip at that window:

- `include/Track.h:235` - `Track::FrozenTake::MutedClip::clipId`, the muted clip's stable id (`-1` on a
  record from an older build).
- `include/ArrangementEdits.h:67` and `src/core/ArrangementEdits.cpp:115,130` - `isolateRegion()` fills
  its new `insideClips` out-parameter with the same clip objects whose windows it returns.
- `src/core/ControlCommandsFreeze.cpp:79-94` - `isolateFreezeRegion()` records each clip's stable
  `Clip::id()` beside its window; both region entry points (`freeze.region` and `render.queue_bounce`)
  reach it through `control::installFreezeTake`.
- `src/core/Track.cpp:180` - `clipForMuted()` resolves by `clipId` when present, falling back to the old
  window match only for a record without an id. The mutated/resolved paths all use it:
  `src/core/Track.cpp:387` (`unmuteFrozenClips`), `:1633` (`freezeToAudio` mute loop) and `:1665`
  (`unfreeze`).
- `src/core/Track.cpp:283` / `:302` / `:331` / `:364` - the record grammar is `start:length[:clipId]`
  (two fields still parse); a COPY payload (clone `<clonedtrack>` / Ctrl-drag `<dnddata>`) additionally
  writes `frozenMutedPos` in `saveTrack` (`:945-949`) and resolves it by position against the clips the
  copy created in `loadTrack` (`:1183-1187`), before either release path (`:1195`, `:1204-1205`).
- No control command was added, the freeze still takes one Track journal checkpoint, and nothing new
  runs on the audio thread: the new code is control/load-thread logic, and the one new write to
  `m_frozen` takes the existing `requestChangesGuard()`.

## Port / manifest conflict resolution

- `tests/CMakeLists.txt:700` - added `src/core/FreezeMutedClipIdentityTest.cpp` while preserving
  `FrozenTakeCapacityTest.cpp`, `FrozenTakeWindowBoundsTest.cpp` and every other train registration.
- `tests/all-sources.txt:3134` - added the new test in sorted position.
- `tests/fork-sources.txt:3026-3031` - added the test and the two new-p10-33 documentation entries
  (`cluster-new-p10-33.md`, `cluster-new-p10-33-port.md`) beside the existing freeze tests.
- `tests/upstream-modifications.txt:6796-6799` - added the new-p10-33 divergence entries for
  `include/Track.h`, `src/core/Track.cpp` (rounds 1 and 2) and `tests/CMakeLists.txt`, leaving every
  earlier entry intact.
- The accepted report `docs/qwen-fixes-2026-10/cluster-new-p10-33.md` was ported verbatim as
  documentation; this port report is `docs/qwen-fixes-2026-10/cluster-new-p10-33-port.md`.

## Regression test and proof

`tests/src/core/FreezeMutedClipIdentityTest.cpp` covers the normal path, persistence, clone copy,
Ctrl-drag payload copy, one-step undo, and old window-only data. It is deterministic: it uses
`QTemporaryDir`, generated WAV tones, `AudioEngineWorkerThread::setDeterministicProcessing(true)`,
direct save/load and registered control invocations; no wall-clock timing, sleeps or races.

RED (all behavioral product changes reversed, keeping only the `Track.h` field declaration so the test
compiles, as the accepted review note did):

```
$ git diff -- include/ArrangementEdits.h src/core/ArrangementEdits.cpp src/core/ControlCommandsFreeze.cpp src/core/Track.cpp > $L/fix-behavior.patch
DIFF_BEHAVIOR_EXIT=0
$ git apply -R $L/fix-behavior.patch
REVERT_BEHAVIOR_EXIT=0
$ cmake --build build --target zene FreezeMutedClipIdentityTest -j4     # logs/build-red-1.log
EXIT=0
$ cd build/tests && ctest -R FreezeMutedClipIdentityTest -V            # logs/test-red-1.log
EXIT=8
Totals: 3 passed, 5 failed, 0 skipped
```

GREEN (behavioral patch reapplied):

```
$ git apply $L/fix-behavior.patch
APPLY_EXIT=0
$ cmake --build build --target zene FreezeMutedClipIdentityTest -j4     # logs/build-green-3.log
EXIT=0
$ cd build/tests && ctest -R FreezeMutedClipIdentityTest -V            # logs/test-green-2.log
EXIT=0
Totals: 8 passed, 0 failed, 0 skipped
```

The complete product patch (`logs/fix.patch`, all five product files) was also produced and its full
reverse/restore verified (`DIFF_EXIT=0`, `APPLY_REVERSE_EXIT=0`, `RESTORE_EXIT=0`); because the test
reads `MutedClip::clipId`, the assertion-level RED above retains that field while reversing every
behavioral product change.

Focused + freeze-family (including the train's capacity/window-bounds tests):

```
$ cmake --build build --target RenderQueueFreezeRefusalTest BatchFreezeTest ControlVerbInverseTest \
    FrozenTakeHandoffTest FrozenTakeRoundTwoTest FrozenTakeCapacityTest FreezeRegionRepairTest \
    FrozenTakeWindowBoundsTest MixerBusFreezeTest MixerBusFreezeMenuTest FreezeMutedClipIdentityTest -j4
                                               # logs/build-family-1.log
EXIT=0
$ cd build/tests && ctest -R "Freeze|Frozen|ControlVerbInverse" -E "Transcript" --output-on-failure
                                               # logs/test-family-2.log
EXIT=0
100% tests passed, 0 tests failed out of 11
(FrozenTakeCapacityTest, FreezeRegionRepairTest, FreezeMutedClipIdentityTest,
 FrozenTakeWindowBoundsTest and 7 others all Passed)
```

Gates:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-33-port
                                               # logs/feature-check-2.log
EXIT=0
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

The same gate is re-run on the committed tree (`logs/feature-check-final.log`, EXIT=0).
`submit_check.py <worktree> new-p10-33-port` also printed `RESULT: PASS - submit` (`logs/submit-check-1.log`,
EXIT=0) with every mechanical item PASS and the ASK items answered in this Self-check.

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `logs/test-red-1.log` EXIT=8 with 5 assertions failed (`aRegionFreezeMutes...`,
   `aSavedMutedClipRecord...`, `aClonedFrozenTrack...`, `aDroppedFrozenTrackPayload...`,
   `theTakeAndItsRecord...`), after `logs/build-red-1.log` EXIT=0; `logs/test-green-2.log` EXIT=0
   with 8 passed after `logs/build-green-3.log` EXIT=0.
2. **Deterministic.** The test injects all timestamps/fixtures itself: `QTemporaryDir`, generated
   WAV files, `AudioEngineWorkerThread::setDeterministicProcessing(true)`, direct XML/DataFile round
   trips and `control.undo`; no sleeps, clocks or render-loop races.
3. **Fix at the cause and complete; every caller/sibling checked.**
   `isolateRegion()` is called by the control builder (`ControlCommandsFreeze.cpp:84`) and tests;
   both region freeze entry points (`freeze.region` and `render.queue_bounce`) go through
   `installFreezeTake` (`ControlCommandsFreeze.cpp:122`). Every reader of `mutedClips` resolves via
   `clipForMuted`: unfreeze (`Track.cpp:1665`), replaced-take release in `freezeToAudio`
   (`Track.cpp:1630-1633`), and both load release paths (`Track.cpp:1195`, `1204-1205`).
   Sibling commands named by the submit check:
   - `freeze.region` and `bounce.in_place`: both call `control::installFreezeTake`
     (`ControlCommandsFreeze.cpp:252` and `:122`), which builds the id-carrying record through
     `isolateFreezeRegion()` when `!wholeTrack`; consistent.
   - `freeze.track` / `freeze.tracks`: whole-track freezes pass an EMPTY muted-clip list
     (`!wholeTrack` guard, `ControlCommandsFreeze.cpp:122`), so no record/id is needed; consistent.
   - `freeze.unfreeze`: calls `Track::unfreeze()`, which now uses `unmuteFrozenClips()` /
     `clipForMuted()` (`Track.cpp:1653-1666`); covered by `FreezeMutedClipIdentityTest` and
     `FreezeRegionRepairTest`.
   - `freeze.bus` / `freeze.unfreeze_bus`: use `MixerChannel`'s separate frozen-bus record and never
     touch `Track::FrozenTake::MutedClip`; unaffected.
   - `bounce.land`: mutes the whole source track (`src/core/ControlCommandsBounceLand.cpp`) and keeps
     no muted-clip record; unaffected.
   - `control.undo`: the freeze still takes exactly one Track journal checkpoint; the test proves one
     `control.undo` restores take plus record.
4. **No collateral damage.** Two-field legacy records parse unchanged (`Track.cpp:337-345`), `-1`
   cannot collide with an allocated clip id, and malformed/oversized `frozenMutedPos` returns the
   original record (`Track.cpp:367-370`); the project-file path writes no `frozenMutedPos` (guarded by
   `!ProjectIds::isDocumentElement` at `Track.cpp:945`). No new limits or checks reject other callers.
5. **Audio thread.** The added code runs only in control/load paths; `loadTrack`'s new record
   resolution takes the existing `requestChangesGuard()` before writing `m_frozen`; no allocation,
   lock, wait, log or Qt signal is added to the render path.
6. **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE evidence item is not applicable.

## Other findings

None.
