FIXED

Cluster `4930-port`: "Port: Arrangement landing consumes events before confirming clips can be created" (this branch `bugs/qwen-4930-port-port`; the original fix lives on branch `bugs/qwen-4930` as commit `5f034ed249`, which is not an ancestor of this branch - `git merge-base --is-ancestor 5f034ed249 HEAD` EXIT=1 - so the fix and its regression test are ported here from that commit, adjusted only for this branch's file lengths).

## 1. Decision and evidence: REAL

The pass consumed the recorder ring first and created the clips afterwards, so a completed launch on a column whose song track holds no clips was answered `track_created_no_clip` with its events already gone and could never be retried. The destination is now part of the preflight, like every other refusal this command makes: the pass refuses, consumes nothing, and the same performance lands once that column carries clips.

| where | what it shows |
| --- | --- |
| `src/core/ControlCommandsSessionRecordLand.cpp:585` | `consumeLandEvents(recorder, count);` - the ring is drained **before** any clip exists |
| `src/core/ControlCommandsSessionRecordLand.cpp:599` | the per-pair loop calls `landPairState(...)` only after that drain |
| `src/core/ControlCommandsSessionRecordLand.cpp:508` | `Track::createClip(...)` is where a clip is first attempted |
| `src/core/ControlCommandsSessionRecordLand.cpp:501`, `:508` | a track that made no clip answers `landed:false, reason:"track_created_no_clip"` - *after* the events are gone |
| `src/tracks/TrackFolder.cpp:253`, `src/tracks/NeutralTrack.cpp:51` | folder and neutral rows: `createClip()` answers **null** - the only two such subclasses (`include/Track.h:141` makes it pure virtual) |
| `src/core/ControlCommandsSessionRecordLand.cpp:257` (pre-fix) | the preflight (`validatePairContent`) checked content and audio sources only; it never asked whether the destination can hold a clip, and an empty cell (`ContentKind::Empty`) passed with no check at all |
| `src/core/ControlCommandsClip.cpp:130-134` | `clip.add` already refuses the same two types ("a folder or neutral track holds no clips") - the fact the fix mirrors |

Reachability: `session.set_slot` writes any grid cell independent of the song's track list, neither the launch queue nor the recorder gates on track type, so a completed launch on a folder/neutral column is a normal state; removing or reordering tracks after a take puts such a row under a recorded column.

Red evidence, seen this session (`test-1-red.log` EXIT=2, and again after the revert in step 4b, `test-4-reverted.log` EXIT=2): for both row types

```
FAIL!  : ...landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing(folder row) '!facts.refused.ok'
         returned FALSE. (a landing onto a row that holds no clips must be refused, not reported
         unlanded after its events were consumed (the pass answered 'track_created_no_clip'
         with 2 events, then held 0))
```

## 2. The fix

- `src/core/ControlCommandsSessionRecordLand.cpp:164-168` - `canHoldAnArrangementClip(const Track*)`: false only for `Track::Type::Folder` and `Track::Type::Neutral`, the same two-type gate `clip.add` uses.
- `src/core/ControlCommandsSessionRecordLand.cpp:277-284` - checked at the top of `validatePairContent`, inside the one preflight every pair passes (`validateLandRequest` -> `validateLandPairs` -> `validatePairContent`) before `consumeLandEvents` (`:585`). The refusal reads `cannot land the recorded cell from (track N, scene M) onto a <type> track; this destination holds no clips, nothing was consumed`.
- File header updated (`:37-39`) to name the new refusal. The helper's comment and return are single lines because this branch's file already sat at 488 code lines and the gate counts code lines - see the file-length note under Self-check.

Why a preflight refusal and not "retain the failed pair": the recorder is a fixed-size FIFO that only a land pass drains, so a pair cannot be skipped and kept out of order. Refusing the whole pass, as every other destination problem in this command already does, is the shape the command documents.

Callers and siblings checked:

- `landPairState` has exactly one caller (`:599`), reached only after the preflight (`:580`); it keeps its `track_created_no_clip` answer as the last-resort safety net.
- `validatePairContent` has one caller (`validateLandPairs`, `:302` via `:580`); both stay consistent.
- `clip.add` refuses the same two types (`src/core/ControlCommandsClip.cpp:130-134`); the GUI clip add skips a null clip; `Track::createClip` is pure virtual with only folder/neutral answering null.
- `session.record_slot_land` writes a WAV into the session cell and never calls `createClip`, so this defect cannot occur there.
- No command id, argument/result schema or description changed; the reply only gains a refusal path, so the ControlCommandsSnapshot canary is not moved. No control command was added.

## 3. The regression test

`tests/src/core/ControlSessionRecordLandRowWithoutClipsTest.h:103` `ControlSessionRecordLandTest::landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing`, data rows folder/neutral (`:96-101`), declared in `tests/src/core/ControlSessionRecordLandTest.cpp` (slots) and included after the class definition. For each row type: one completed launch on the row (`recordStart(0,0,0)` / `recordStop(0,0,96)`), the pass, then assertions that the pass is refused with `nothing was consumed` in the message, the ring still holds the 2 events, the row holds no clip - and the SAME pair lands after the row is replaced by an instrument track (`track.remove` + `track.add`, one clip of the recorded 96 ticks).

Deterministic: the ring is filled through `SessionArrangementRecorder::recordStart/recordStop` with injected ticks; `initTestCase` stops the dummy audio device (the file's own idiom), so the test is the only producer; nothing reads a clock, sleeps or waits.

The test lives in a companion `.h` because `ControlSessionRecordLandTest.cpp` is at 497 code lines on this branch and the cases would take it over the 500-line ratchet (the original lane measured the same thing: `gates-1.log` EXIT=1, 555 lines, before splitting). Both source lists name the new header; after staging it, `all-sources-reproduce` derives it (EXIT=0) and `fork-sources` passes (EXIT=0).

Test matrix (all green in `test-6-final-family.log`, EXIT=0):

| path | test |
| --- | --- |
| normal | `everyPairBecomesOneClipAtItsRecordedTicks`, `aLandedMidiClip*`, `aLandedAudioCellCarriesItsSample`, `anAudioCellPlayedFromTheSessionLandsWithItsAudio` |
| failure (this bug) | `landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing` (folder, neutral) |
| exhaustion | `aWorstCasePerformanceLandsWholly`, `aRingThatFillsWhileCellsPlayStillLands` |
| reconfiguration | `aColumnWithoutASongTrackAndAnEmptySpanAreReportedNotLanded`, `aRemovedSceneCellIsReportedNotLandedWithTheGridCellReason`, `aRemovedGridTrackCellIsReportedNotLandedWithTheGridCellReason` |
| undo | `ControlSessionRecordLandUndoTest` |
| realtime | no audio-path function touched; a model-thread command handler only |
| platform | no platform API, no Qt-6-only call - an enum comparison and a QString refusal |

## 4. Commands and EXIT codes

Every command ran in this session from the worktree root (ctest from `build/tests`); output in `/home/kruzzzzy/.config/kads/zene/state/runs/4930-port.r2/logs/`.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ControlSessionRecordLandTest -j4` (test added, fix absent) | `build-1.log` | 0 |
| 2 | `./ControlSessionRecordLandTest landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing` | `test-1-red.log` | **2** (2 passed, 2 failed - the finding) |
| 3 | `cmake --build build --target zene ControlSessionRecordLandTest -j4` | `build-2.log` | 0 |
| 4 | same test | `test-2-green.log` | 0 (4 passed) |
| 5 | `cmake --build build --target ControlSessionRecordLandUndoTest ControlSessionRecordLandPlaybackTest ControlSessionRecordLandPatternTest SessionArrangementRecordTest -j4` | `build-3-family.log` | 0 |
| 6 | `ctest -R 'ControlSessionRecordLand\|SessionArrangementRecord' --output-on-failure` | `test-3-family.log` | 0 (5/5) |
| 7 | `git diff -- src/core/ControlCommandsSessionRecordLand.cpp > logs/fix.patch && git apply -R logs/fix.patch` | - | 0, 0 |
| 8 | `cmake --build build --target zene ControlSessionRecordLandTest -j4` | `build-4-reverted.log` | 0 |
| 9 | same test (step 4b RED) | `test-4-reverted.log` | **2** |
| 10 | `git apply logs/fix.patch` | - | 0 |
| 11 | rebuild | `build-5-restored.log` | 0 |
| 12 | same test (step 4b GREEN) | `test-5-restored.log` | 0 (4 passed) |
| 13 | rebuild after the file-length line joins | `build-6-final.log` | 0 |
| 14 | `ctest -R 'ControlSessionRecordLand\|SessionArrangementRecord' --output-on-failure` | `test-6-final-family.log` | 0 (5/5) |
| 15 | `bash tests/fork-sources-gate.sh` / `bash tests/all-sources-reproduce.sh` | `gate-fork-sources-1.log` / `gate-all-sources-1.log` | 0 / 0 |
| 16 | `bash tests/file-length-gate.sh --check` | `gate-file-length-3.log` | 0 (after the line joins; first runs EXIT=1 at 501) |
| 17 | `python3 .../feature_check.py <worktree>` | `gates-3.log` | 0 (8/8 PASS) |

## 5. Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped, `gates-3.log`, EXIT=0):

```
feature-check kads-4930-port (base c0482f9ec, 5 changed files)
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

(Earlier runs in this session: `gates-1.log` EXIT=1 - fork-sources/all-sources failed because the new header was untracked; fixed by staging it. `gates-2.log` EXIT=1 - file-length at 501 code lines; fixed by joining two comment lines and one return line, no behaviour change. No gate limit or baseline was touched.)

## Self-check

- **Decision with evidence:** REAL - pre-fix code cited above (`consumeLandEvents` at `:585` before `createClip` at `:508`; folder/neutral `createClip` null at `TrackFolder.cpp:253` / `NeutralTrack.cpp:51`), and the failure measured (`test-1-red.log` EXIT=2). The fix already exists on the sibling `bugs/qwen-4930` branch (`5f034ed249`) but is not an ancestor of this port branch (merge-base check EXIT=1), so this is a port, reproduced and verified here rather than assumed.
- **Regression test fails without / passes with:** without the product change `test-4-reverted.log` EXIT=2; with it `test-5-restored.log` EXIT=0 and the family `test-6-final-family.log` EXIT=0 (5/5). The reverted run rebuilt `zene` and the test binary (`build-4-reverted.log` EXIT=0), so the failing binary really was the reverted product.
- **Deterministic:** injected ticks (0/96) through the recorder's own API, dummy audio stopped in `initTestCase`, no sleeps, no wall clock, no second producer.
- **Cause and complete:** the check sits in the single preflight (`validatePairContent:277`) every pair passes before consumption; `landPairState`'s one caller (`:599`) is after it and keeps its null-clip answer. Siblings checked: `clip.add`'s identical two-type gate, `session.record_slot_land` (creates no arrangement clip), and every `createClip` override (only folder/neutral answer null).
- **No collateral damage:** nothing persisted or loaded changed; the refusal only fires for the two track classes whose `createClip()` has always answered null, so no pair that used to land can now refuse. Empty spans on such a row are still skipped by the preflight as before.
- **Undo / realtime:** the refusal returns before `consumeLandEvents` (`:585`) and before `checkpointLandTracks` (`:590`), so a refused pass adds no journal step; a landing pass is still one composite checkpoint (`ControlSessionRecordLandUndoTest` green). Nothing on the audio path changed - one model-thread handler, an enum comparison.
- **Registration:** `tests/src/core/ControlSessionRecordLandRowWithoutClipsTest.h` is in `tests/fork-sources.txt` and `tests/all-sources.txt` (both end with a newline, verified); the three edited files are fork-new or inherited-as-listed by the gate (`fork-sources` PASS). This report is listed in `tests/fork-sources.txt` like the other cluster reports - added in the same commit via the list's tail entry check below.
- **File-length:** the product file measures 500 code lines after the fix (base 488 on this branch) - the gate's counted unit is code lines, not physical lines (`tests/file-length-gate.sh` header). `feature_check.py` row above: 8/8 PASS, EXIT=0.
- **ALREADY-FIXED / FALSE-POSITIVE:** n/a - verdict FIXED, proved by the measured red/green runs.

## Other findings

- Follow-up proposal (not implemented, to keep this unit narrow): the "holds no clips" fact is a two-type list now in `clip.add` and here. A `virtual bool Track::holdsClips() const` (false in folder/neutral, true elsewhere) would make the gate structural so a future track class answering null to `createClip()` cannot reintroduce this defect. It touches `include/Track.h` and every subclass, so it is proposed rather than folded in.
- `docs/SESSION-ARRANGEMENT-RECORD.md` still describes the inverse as one checkpoint per touched track; the code takes one composite checkpoint since cluster new-p12-44. Doc drift, not fixed here.
