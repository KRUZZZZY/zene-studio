FIXED

# Cluster new-p11-85: import silently drops clips a track cannot create

## Verdict: REAL (fixed at the cause)

The finding is real on `bugs/qwen-new-p11-85` (branch base `3436a808b6`). The reader keeps the
clip; the applier threw the engine's null away and still reported success.

- Before the fix, `src/core/DawProjectSession.cpp:330-333` (base `3436a808b6`):
  `void importClip(Track*, const DawProjectClip&)` did `Clip* clip = track->createClip(TimePos(0));`
  and then `if (clip == nullptr) { return; }` - no error, no count, no refusal. Its only caller,
  `applyDawProjectModel` (`:709`), then returned `true`, so `dawproject.import` replied success.
- The track type can really refuse: `TrackFolder::createClip()` returns `nullptr`
  (`src/tracks/TrackFolder.cpp:209-212`) and `NeutralTrack::createClip()` returns `nullptr`
  (`src/tracks/NeutralTrack.cpp:51-54`). `ControlCommandsClip.cpp:125-132` already names this fact
  and refuses before creating ("a folder or neutral track holds no clips").
- The reader really keeps the clip: `src/core/DawProjectReadTracks.cpp:230-234` appends a
  `<Clip>` that carries `<Notes>` to `state.model->tracks[state.currentTrack].clips` for whichever
  track the lane names, with no test of that track's type.
- The documented contract already promised a refusal: `include/DawProjectInterchange.h:543-548`
  (`applyDawProjectModel` "False - with `\a error` set - when a track type cannot be created"),
  and the file's own design note says a refusal is discovered BEFORE the session is touched so a
  refusal writes nothing (`src/core/DawProjectSession.cpp:40-46`, cluster 5069's
  `allTrackTypesCreatable`).

Observed directly: with the fix reverted, the new test's own premise assertions passed
(`reread.tracks.last().clipCount() == 1`, `noteCount() == 1` - the reader kept the clip) and the
next assertion failed, because `applyDawProjectModel` returned `true` for a model whose folder
track carries that clip.

## The fix

- `src/core/DawProjectApplyShared.h` (new, internal header): the applier's pre-flight questions,
  moved out of `DawProjectSession.cpp` together with the new one - `trackTypeFromName`,
  `trackTypeCreatable`, `allTrackTypesCreatable`, the new `trackTypeHoldsClips` (folder and neutral
  own no clips) and the new `allClipsCreatable` (every clip of the model has a track that can hold
  it). The split follows the module's own precedent, `src/core/DawProjectReadShared.h:58-62`
  ("the seam ... so gate 7's file-length cap does not decide ..."): with the fix in place
  `DawProjectSession.cpp` would have crossed the 500-code-line ratchet (533 vs 500), and both
  halves of the pre-flight now sit together with the type table they ask about.
- `src/core/DawProjectSession.cpp:590`: `applyDawProjectModel` asks `applydetail::allClipsCreatable`
  next to `allTrackTypesCreatable`, i.e. before `song->aboutToClearTracks()`, so a refusal writes
  nothing (no track, tempo, metre, mixer strip or map is touched).
- `src/core/DawProjectSession.cpp:291-296` and `:678-683`: `importClip` returns `bool` and sets a
  typed error when `createClip()` returns null, and the clip loop propagates it. After the
  pre-flight this branch is unreachable, so no path can silently drop a clip again.
- `include/DawProjectInterchange.h:543-548`: the contract of `applyDawProjectModel` now states the
  clip refusal too (comment only).
- Registration: `src/core/DawProjectApplyShared.h` added to `tests/fork-sources.txt` and
  `tests/all-sources.txt` (both in sorted position, before `src/core/DawProjectModel.cpp`).

Every caller and sibling checked:

- `dawproject.import` (`src/core/ControlCommandsDawProject.cpp:539-542`) already returns
  `ControlResult::failure(ControlErrorKind::Refused, error)`, so the refusal reaches the user as a
  typed refusal. Its undo step (`addStructuralUndoStep`, `:546-552`) is recorded only after a
  successful apply, so a refused import records no undo step and does not clear redo.
- The redo arm (`:550`) re-applies a model that already imported successfully; that model cannot
  carry a clip on a clip-less track, so the new check cannot make a redo fail.
- The export direction is untouched: `dawProjectModelFromSong` iterates `track->getClips()`, and a
  folder or a neutral row has none, so nothing this build writes can now be refused on import.
- The two other pre-flights (`allTrackTypesCreatable`, `timelineEndpointsFit`) keep their order and
  behaviour; `trackTypeCreatable` and `trackTypeFromName` are the same code, moved, so the refusal
  messages of cluster 5069 and cluster new-p14-89 are unchanged.
- No control command was added or changed; the `ControlCommandsSnapshot` canary still passes.

## Regression test

`tests/src/core/DawProjectInterchangeRoundTripTest.cpp`, slot
`aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation` (added after
`aTrackTypeTheEngineCannotCreateIsRefusedBeforeAnyMutation`).

It applies `previousSessionModel()` to have a real session, builds a document with a folder track
that carries a NOTES clip, writes it with `dawProjectXmlFromModel`, reads it back with
`dawProjectModelFromXml` and asserts the clip SURVIVED the read (the finding's premise), then:

- `applyDawProjectModel` must return false, and its error must name both the type (`folder`) and
  the track (`Drums Folder`), while tracks, tempo, metre and the tempo map are unchanged;
- `dawproject.import` on the same document must refuse with `ControlErrorKind::Refused` and the
  applier's words, and must leave the session unchanged.

Deterministic: no timing, sleeps threads or races. It drives the real conversion functions on an
in-memory model, and the only external artefact is a `.dawproject` file written and read inside the
test's own `QTemporaryDir`. The neutral-row arm is covered by the same predicate
(`trackTypeHoldsClips`), which the folder arm exercises.

## Commands and exit codes (copied from the logs)

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-85.r1/logs`.

RED, pre-fix tree (test added, product untouched):

```
cmake --build build --target DawProjectInterchangeRoundTripTest -j4   > logs/build-1.log  EXIT=0
cd build/tests && ctest -R DawProjectInterchangeRoundTripTest --output-on-failure \
                                                                     > logs/test-1-red.log   EXIT=8
```

`test-1-red.log`: `65 passed, 1 failed`; the one failure is the new slot
`FAIL!  ... aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation() '!applyDawProjectModel(song, reread, &refusedError)' returned FALSE`
at `DawProjectInterchangeRoundTripTest.cpp(1870)`.

GREEN with the fix:

```
cmake --build build --target zene DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest -j4 \
                                                                     > logs/build-2.log  EXIT=0
cd build/tests && ctest -R DawProject --output-on-failure             > logs/test-2-green.log EXIT=0
cd build/tests && ./DawProjectInterchangeRoundTripTest aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation \
                                                                     > logs/test-2-slot-green.log EXIT=0
```

Step 4b, final cycle (product files only in the patch: `include/DawProjectInterchange.h`,
`src/core/DawProjectSession.cpp`, `src/core/DawProjectApplyShared.h`):

```
git diff -- include/DawProjectInterchange.h src/core/DawProjectSession.cpp \
            src/core/DawProjectApplyShared.h > logs/fix.patch                DIFF_EXIT=0 (325 lines)
git apply -R logs/fix.patch                                              REVERSE_APPLY_EXIT=0
cmake --build build --target DawProjectInterchangeRoundTripTest -j4  > logs/build-10-no-fix.log  EXIT=0
cd build/tests && ./DawProjectInterchangeRoundTripTest aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation \
                                                                     > logs/test-11-slot-red.log  RED_EXIT=1
git apply logs/fix.patch                                                  APPLY_EXIT=0
cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4 \
                                                                     > logs/build-11-refix.log    EXIT=0
cd build/tests && ./DawProjectInterchangeRoundTripTest aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation \
                                                                     > logs/test-12-slot-green.log GREEN_EXIT=0
cd build/tests && ctest -R DawProject --output-on-failure              > logs/test-13-family.log   EXIT=0
```

`test-11-slot-red.log`: `Totals: 2 passed, 1 failed`, the failure on the `!applyDawProjectModel`
assertion. `test-12-slot-green.log`: `Totals: 3 passed, 0 failed`. `test-13-family.log`:
`100% tests passed out of 2` (`DawProjectInterchangeRoundTripTest`,
`DawProjectDeflateImportTest`).

Wider family (before the last test edit; same product code):

```
cd build/tests && ctest -R "DawProject|Snapshot" --output-on-failure   > logs/test-7-family.log  EXIT=8
```

EXIT=8 there is three tests with no binary in this build tree - `WatsynWaveSnapshotTest (#147)`,
`MpeStreamSnapshotTest (#181)`, `RealtimeSnapshotTest (#400)`, all `***Not Run`, all missing from
`build/tests` before this session's change (`test -x` says MISSING) - while the three that exist
passed: `DawProjectInterchangeRoundTripTest`, `DawProjectDeflateImportTest`,
`ControlCommandsSnapshot (#982)`.

Gates:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-final.log EXIT=0
```

```
feature-check kads-new-p11-85 (base 3436a808b, 6 changed files)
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

(`logs/feature-check.log` is the intermediate run before the split: `FAIL file-length  NEW: new file
over 500 lines: src/core/DawProjectSession.cpp (533)`, which is what the split above answers.)

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuilt, `logs/build-10-no-fix.log` EXIT=0): slot run
   `RED_EXIT=1` with `'!applyDawProjectModel(song, reread, &refusedError)' returned FALSE`
   (`logs/test-11-slot-red.log`). Restored (`git apply logs/fix.patch`, `logs/build-11-refix.log`
   EXIT=0): `GREEN_EXIT=0`, `Totals: 3 passed, 0 failed` (`logs/test-12-slot-green.log`). The
   pre-fix tree was also proven red before any product edit (`logs/test-1-red.log`, EXIT=8).
2. **Deterministic.** No wall-clock time, sleeps, threads or races: the test builds a model in
   memory, uses the real `dawProjectXmlFromModel`/`dawProjectModelFromXml`/`applyDawProjectModel`
   and one `dawproject.import` against a file inside its own `QTemporaryDir`. Nothing is injected
   because nothing in the path reads a clock.
3. **Cause and complete.** The drop was `importClip`'s null return plus `applyDawProjectModel`
   answering true; both are gone (the pre-flight refuses before the session is touched, and
   `importClip` now propagates the failure it used to swallow). Callers checked: `dawproject.import`
   (`ControlCommandsDawProject.cpp:539-542`, typed `Refused` with no undo step recorded), its redo
   arm (`:550`), the export direction (`track->getClips()` on a folder is empty), and the two
   neighbouring pre-flights, whose messages and order are unchanged. The neutral row is refused by
   the same predicate as the folder (`trackTypeHoldsClips`).
4. **No collateral damage.** Nothing this build writes is refused: a model from a session gives no
   clip to a folder or a neutral row (they own none), so round trips, undo/redo and every existing
   `DawProject*` slot behave as before - `ctest -R DawProject` EXIT=0 and all 66 slots of the
   round-trip binary pass. The new check is a pre-flight, not a new bound on tracks, clips or
   times, so no other caller that legitimately exceeds a limit is touched. Old projects are
   untouched: `applyDawProjectModel` is only reached by `dawproject.import` and tests, and the
   `.mmp`/`.mmpz` loader is not in this change.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED with the base-commit code
   cited above (`src/core/DawProjectSession.cpp:330-333` and `:709` at `3436a808b6`).

## Re-verification on the committed tree

The whole cycle was repeated after the fix was committed (`a60addf93e`, clean tree) under new log
numbers, so none of it depends on a working tree that no longer exists. Every number is the exit
code of the command beside it.

```
git apply --check -R logs/fix.patch                                    CHECK_REVERSE_EXIT=0
git apply -R logs/fix.patch                                            APPLY_REVERSE_EXIT=0  (logs/revert.exit)
cmake --build build --target DawProjectInterchangeRoundTripTest -j4    BUILD_EXIT=0          (logs/build-20-redcycle.log)
cd build/tests && ./DawProjectInterchangeRoundTripTest aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation
                                                                       RED_SLOT_EXIT=1       (logs/test-21-red-slot.log)
git apply logs/fix.patch                                               APPLY_EXIT=0          (logs/reapply.exit)
cmake --build build --target zene DawProjectInterchangeRoundTripTest -j4
                                                                       BUILD_EXIT=0          (logs/build-22-greencycle.log)
cd build/tests && ./DawProjectInterchangeRoundTripTest aClipOnATrackThatCannotHoldOneIsRefusedBeforeAnyMutation
                                                                       GREEN_SLOT_EXIT=0     (logs/test-23-green-slot.log)
cd build/tests && ctest -R DawProject --output-on-failure               FAMILY_EXIT=0         (logs/test-24-family.log)
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>  EXIT=0                (logs/feature-check-25.log)
```

Both builds recompiled the product file (`Building CXX object
src/CMakeFiles/lmmsobjs.dir/core/DawProjectSession.cpp.o` in `build-20-redcycle.log` and
`build-22-greencycle.log`), so neither result is a stale binary. RED fails on
`'!applyDawProjectModel(song, reread, &refusedError)' returned FALSE` at
`DawProjectInterchangeRoundTripTest.cpp(1870)` while the premise assertions above it
(`reread.tracks.last().clipCount() == 1`, `noteCount() == 1`) pass - the clip was read and then
accepted-and-dropped. GREEN is `Totals: 3 passed, 0 failed`, the family is
`100% tests passed out of 2`, and the gate is `RESULT: PASS` (it now counts 7 changed files
because the committed report joins the diff; the earlier run's 6 was before that commit).

## Other findings

- `src/core/ControlCommandsDawProject.cpp:548-551`: the redo arm calls `applyDawProjectModel` and
  discards its error (`QString ignored;`). It cannot fail for a model that imported successfully,
  but an error dropped on the floor is the same shape as this cluster; not changed here.
- `src/core/AafImportBuild.cpp:120-121` has the same silent-null-drop shape
  (`if (made == nullptr) { return; }` with no count) for AAF import. Same defect class, different
  importer; out of scope for this cluster.
- The reader (`src/core/DawProjectReadTracks.cpp:230-234`) still keeps a clip for a lane whose
  track cannot hold one, and the refusal therefore arrives at apply time. Refusing at read time
  would name the document location; left alone to keep one behaviour change.
- `ctest -R "DawProject|Snapshot"` reports `WatsynWaveSnapshotTest`, `MpeStreamSnapshotTest` and
  `RealtimeSnapshotTest` as `***Not Run` because those binaries were never built in this tree
  (pre-existing, unrelated to this change).
