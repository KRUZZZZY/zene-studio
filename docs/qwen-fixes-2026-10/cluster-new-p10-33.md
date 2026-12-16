FIXED

# cluster new-p10-33 - a region freeze could not tell two clips at the same window apart

BUG 5 as reported: `src/core/ControlCommandsFreeze.cpp:108` (historical line) - "the freeze records
muted clips by start and length only, not by clip identity".

Round 1 fixed the identity of the record. Round 2 fixes the second half the reviewer found: a
COPIED track (Clone track, Ctrl-drag) kept the source's ids while its own clips got fresh ones, so
unfreezing the copy released nothing and the copied source clips stayed muted for good - and it adds
the undo coverage the manifest claimed without driving it.

## The verdict, and the code that shows it

REAL. The record of the clips a region freeze muted carried a window and nothing else, and every
reader of that record resolved it to *the first clip of that window*:

- `include/Track.h:226` `Track::FrozenTake::MutedClip` held `startTicks` and `lengthTicks` only.
- `src/core/Track.cpp:133` `clipAt(clips, startTicks, lengthTicks)` returned the FIRST clip whose
  position and length matched - the comment above it said so ("A freeze records a clip it muted by
  its TICKS"), on the now-stale ground that clip ids were "still index-derived".
- `src/core/ControlCommandsFreeze.cpp:79` `control::isolateFreezeRegion` built the record from
  `arrangement::isolateRegion`'s `(start, length)` pairs, so no identity ever entered it.
- Both the mute (`Track::freezeToAudio`) and the release (`Track::unfreeze`, and
  `unmuteFrozenClips`) went through `clipAt`.

The consequence, seen in the RED runs below: a track with two clips at the same window, the first
muted by the user and the second playing, had `isolateRegion` skip the muted one and record only the
window - and the freeze then muted the FIRST clip of the window (the user's, already muted) instead
of the recorded one, so the clip the take was supposed to cover kept playing under it. Unfreezing
released the user's clip instead: their own mute was lost.

The copy-half the reviewer found (round 2): `Track::clone()` (`src/core/Track.cpp:750`) and the
Ctrl-drag grip (`src/gui/tracks/TrackGrip.cpp:86-87`) both write the track into a COPY container
(`<clonedtrack>`, `<dnddata>`), and `Clip::saveState` deliberately omits a clip's `id` there
(`src/core/Clip.cpp:175`, rule R4: a copy is a new object). The copy's clips are therefore created
with fresh ids, while `frozenMuted` travelled verbatim - so the record named clips that stayed in
the source and `clipForMuted` found nothing on the copy.

`Clip::id()` is the stable identity the record needs, and it already existed: assigned once in the
constructor (`src/core/Clip.cpp:66`), written as the `id` attribute of the clip's element
(`src/core/Clip.cpp:175`), read back by `Clip::restoreState` (`:236`) and by a journal checkpoint
restore.

## The fix

The record now names the clip, not its window; the window stays as a fallback for data written
before the id existed; and a COPY payload carries where its muted clips sit so the copy can name its
OWN clips.

Round 1 - identity in the record:

- `include/Track.h:235` - `MutedClip::clipId` (stable id, `-1` = "not recorded": an older file).
  Clip ids are non-negative (`ProjectIds` starts at 0; `Clip::setId` ignores negatives), so `-1` is a
  sentinel no clip can wear.
- `src/core/Track.cpp:154` - `clipForMuted()` is the one resolver: the clip with that id when the
  record carries one (a clip that moved is still found; the one deleted since is skipped), else
  `clipAt()` for a window-only record, exactly as before. `unmuteFrozenClips` (`:361`), the freeze's
  mute loop (`:1574`) and `unfreeze()` (`:1594`) all use it.
- `src/core/ControlCommandsFreeze.cpp:79` - `isolateFreezeRegion` records `clip->id()` beside the
  window, taking the clips themselves from `arrangement::isolateRegion`'s new `inside`
  out-parameter (`include/ArrangementEdits.h:66`, `src/core/ArrangementEdits.cpp:115`) - filled in
  the same loop that builds the pairs, so it cannot drift from them. Both entry points into a
  regional freeze (`freeze.region`, and `render.queue_bounce`'s freeze) reach it through
  `installFreezeTake`.
- `src/core/Track.cpp:257` / `:305` - the `frozenMuted` attribute is `start:length:id` and an entry
  with two fields still parses (id `-1`, window match). Saving a record that has no id keeps the
  two-field form, so a project written by an older build re-saves byte-identically.

Round 2 - identity through a copy:

- `src/core/Track.cpp:910-913` - `saveTrack` ALSO writes `frozenMutedPos` ("p0,p1,...", one entry per
  record entry, `-1` for a clip the track no longer holds) when the element is a COPY payload
  (`!ProjectIds::isDocumentElement(element)`). A project file, a journal checkpoint and a preset
  never carry it: they write ids alone.
- `src/core/Track.cpp:1131-1135` - `loadTrack`, after the clip walk (the clips exist only then),
  resolves that list against the clips it created and publishes the rebuilt record under the take's
  guard (`requestChangesGuard()`; the render thread reads `m_frozen`). It runs BEFORE the two
  release paths, so a copy whose take audio is missing - or whose take this load rejected - releases
  its OWN clips too.
- `src/core/Track.cpp:167` `clipAtPosition`, `:174` `positionOfClip`, `:276`
  `mutedClipPositionsAttribute`, `:338` `resolveCopiedMutedClips` - the mapping. POSITION, not
  window: the payload's clips are written in `m_clips` order and created in that order, so two clips
  that share a window stay told apart (the reviewer's "preserve the distinction"). A payload whose
  list does not line up with the record is left as it is, so a malformed payload can never be read
  as a different clip.

No control command was added, no undo step changed (the freeze still takes exactly one Track
checkpoint), and nothing new runs on the audio thread: the record is built, mapped, matched and
serialised on the control/load thread, and `MutedClip` gained a scalar.

## The regression tests, and proof that they catch the bugs

`tests/src/core/FreezeMutedClipIdentityTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`; a companion file rather than more slots in
`FreezeRegionRepairTest`, which the file-length gate holds at its limit).

Test matrix:

| path | test |
| --- | --- |
| normal | `aRegionFreezeMutesAndReleasesTheClipItRecordedNotItsIdenticalTwin`: two clips at one window, the first muted by the user; the freeze mutes the recorded one, the user's stays muted, unfreeze releases exactly the recorded one |
| persistence | `aSavedMutedClipRecordNamesTheClipByItsStableId`: the saved `frozenMuted` names the clip's id and the file carries no `frozenMutedPos`; after `project.open`, `freeze.unfreeze` releases that clip and leaves the user's mute alone |
| copy - Clone track | `aClonedFrozenTrackReleasesItsOwnCopiedClip`: the clone's record names the CLONE's clip (fresh id), unfreezing it releases that clip and keeps the copied user-mute, and the source's pair is untouched |
| copy - Ctrl-drag drop | `aDroppedFrozenTrackPayloadReleasesItsOwnCopiedClip`: the DragNDropData payload the grip writes carries `frozenMutedPos`; the drop creates a track whose record names its own clip, and unfreezing it does the same |
| undo | `theTakeAndItsRecordComeBackThroughOneUndo`: `freeze.unfreeze` then ONE `control.undo` puts the take AND its mute on the recorded clip back; unfreeze then releases exactly that clip |
| reconfiguration / old data | `aMutedClipRecordWithoutAClipIdStillReleasesItsWindow`: a window-only record (every file written before this fix) still parses and releases the clip its window names |
| exhaustion / limits | no new limit: one `int` per muted clip in a record that already existed, and one position per entry in a copy payload; `-1` cannot collide with an allocated id or a position |
| audio thread | no read, allocation or lock added on the render path; the one new write to `m_frozen` takes the existing `requestChangesGuard()`, and `freezeToAudio`/`unfreeze` keep theirs |
| platform | Qt 5/6-safe API only (`QString::split(QLatin1Char, Qt::SkipEmptyParts)`, `QString::number`, `QStringList`), C++20 aggregate init, `DataFile`/`QDomElement` as the product uses them, no Qt-6-only call |

4b, reverted and re-applied (`$L` = the r2 log folder; the round-2 product diff is
`src/core/Track.cpp` only, so reverting it restores exactly the state the reviewer tested):

```
$ git diff -- src/core/Track.cpp > $L/fix.patch
DIFF_EXIT=0
$ git apply -R $L/fix.patch
APPLY_REVERSE_EXIT=0
$ cmake --build build --target zene FreezeMutedClipIdentityTest -j4    # logs/build-red-2.log
EXIT=0
$ cd build/tests && ctest -R FreezeMutedClipIdentityTest -V            # logs/test-red-2.log
179: FAIL!  : aClonedFrozenTrackReleasesItsOwnCopiedClip() 'copiedRecordNamesItsOwnClip(copy, twins.theirs)'
             returned FALSE. (the clone's record names a clip of the SOURCE, not the clone's own recorded clip)
179: FAIL!  : aDroppedFrozenTrackPayloadReleasesItsOwnCopiedClip()
             'element.hasAttribute(QStringLiteral("frozenMutedPos"))' returned FALSE.
             (a copy payload must carry where its muted clips sit, its clips having no ids)
179: Totals: 6 passed, 2 failed, 0 skipped, 0 blacklisted, 525ms
0% tests passed, 1 tests failed out of 1
EXIT=8
$ git apply $L/fix.patch
APPLY_EXIT=0
$ cmake --build build --target zene FreezeMutedClipIdentityTest -j4    # logs/build-green.log
EXIT=0
$ cd build/tests && ctest -R FreezeMutedClipIdentityTest -V            # logs/test-green.log
179: PASS   : aRegionFreezeMutesAndReleasesTheClipItRecordedNotItsIdenticalTwin()
179: PASS   : aSavedMutedClipRecordNamesTheClipByItsStableId()
179: PASS   : aMutedClipRecordWithoutAClipIdStillReleasesItsWindow()
179: PASS   : aClonedFrozenTrackReleasesItsOwnCopiedClip()
179: PASS   : aDroppedFrozenTrackPayloadReleasesItsOwnCopiedClip()
179: PASS   : theTakeAndItsRecordComeBackThroughOneUndo()
179: Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted, 519ms
100% tests passed out of 1
EXIT=0
```

The final test file (with the "a project file carries no `frozenMutedPos`" guard added) was rebuilt
and rerun again: `logs/build-final.log` EXIT=0, `logs/test-final.log` EXIT=0, the same six test
functions PASS, `Totals: 8 passed, 0 failed`.

Round 1's red/green for the identity itself is in the r1 log folder (`test-red-3-newfile.log`
EXIT=8 with 2 failed, `test-green-5-restored.log` EXIT=0 with 5 passed) and is re-run above in the
same binary: `aRegionFreezeMutesAndReleasesTheClipItRecordedNotItsIdenticalTwin` and
`aSavedMutedClipRecordNamesTheClipByItsStableId` still fail with the round-1 product change reverted
and pass with it.

## The family, and the gates

```
$ cd build/tests && ctest -R "Freeze|Frozen|ControlVerbInverse" -E "Transcript" --output-on-failure
                                               # logs/test-family.log
 1/9 Test  #46: RenderQueueFreezeRefusalTest ......   Passed    0.79 sec
 2/9 Test  #47: BatchFreezeTest ...................   Passed    4.79 sec
 3/9 Test #114: ControlVerbInverseTest ............   Passed    0.57 sec
 4/9 Test #176: FrozenTakeHandoffTest .............   Passed    2.08 sec
 5/9 Test #177: FrozenTakeRoundTwoTest ............   Passed    8.89 sec
 6/9 Test #178: FreezeRegionRepairTest ............   Passed    1.92 sec
 7/9 Test #179: FreezeMutedClipIdentityTest .......   Passed    0.66 sec
 8/9 Test #180: MixerBusFreezeTest ................   Passed    0.63 sec
 9/9 Test #568: MixerBusFreezeMenuTest ............   Passed    3.16 sec
100% tests passed out of 9
EXIT=0

$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
feature-check kads-new-p10-33 (base 8e48d6bd3, 11 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0                                        # logs/feature-check-final.log
                                              # (on the committed tree; the earlier
                                              #  logs/feature-check.log passed too)
```

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-33.r2/logs`.

## Siblings checked (the same pattern elsewhere)

- `Track::freezeToAudio` releases the replaced take's record before muting the new one (cluster
  5428): it goes through `unmuteFrozenClips`, so it resolves by id too.
- `Track::loadTrack`'s two release paths (a take whose audio did not load, and a take the load
  rejected) both go through the resolved record / `resolveCopiedMutedClips` - so a copy with a
  missing or rejected take releases its own clips, not the source's.
- Both copy paths: `Track::clone()` (`<clonedtrack>`) and `TrackGrip`'s Ctrl-drag payload
  (`<dnddata>`, dropped through `Track::create`) - one mechanism in `saveTrack`/`loadTrack` covers
  both, and each has its own test.
- `freeze.track` / `freeze.tracks` freeze whole tracks and record nothing (`installFreezeTake`'s
  `!wholeTrack` guard; `BatchFreeze` passes `{}`), so they write no positions and no ids.
- `freeze.bus` / `freeze.unfreeze_bus` use a different record on a different object
  (`MixerChannel::m_freeze`, `busfreeze::install`/`clear`) and never touch `MutedClip`.
- `bounce.land` mutes the whole SOURCE TRACK (`src/core/ControlCommandsBounceLand.cpp:98`) and keeps
  no muted-clip record; `bounce.in_place` renders only.

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Round 2: `logs/test-red-2.log` - with `git apply -R $L/fix.patch` (APPLY_REVERSE_EXIT=0) and a
rebuild (build-red-2.log EXIT=0), `ctest -R FreezeMutedClipIdentityTest -V` reports
`Totals: 6 passed, 2 failed` and ctest **EXIT=8**, failing `aClonedFrozenTrackReleasesItsOwnCopiedClip`
on the record's identity and `aDroppedFrozenTrackPayloadReleasesItsOwnCopiedClip` on the missing
`frozenMutedPos`. With `git apply $L/fix.patch` (APPLY_EXIT=0) and a rebuild (build-green.log
EXIT=0) the same command reports `Totals: 8 passed, 0 failed` and **EXIT=0**
(`logs/test-green.log`), and again in `logs/test-final.log`. Round 1's identity tests have their own
red/green in the r1 log folder (`test-red-3-newfile.log` EXIT=8, `test-green-5-restored.log`
EXIT=0).

**The test is deterministic: no wall-clock timing, sleeps or races.** It drives mute flags, the
production record builder (`control::isolateFreezeRegion`), `Track::freezeTo`/`Track::freezeToAudio`,
`Track::clone()`, the exact DragNDropData payload the grip writes (`DataFile` -> wire text -> drop),
`Track::unfreeze`, and the real commands `freeze.unfreeze` and `control.undo`, with a WAV fixture the
test writes itself (`taketest::writeToneWav`, a fixed 2 s sine). There is no `qWait`, no `sleep`, no
thread and no render loop; `initTestCase` stops the audio device and sets
`AudioEngineWorkerThread::setDeterministicProcessing(true)`, as the sibling freeze tests do. Clip ids
are allocated by the project counter, so the assertions compare ids the test read itself rather than
constants.

**The fix is at the cause and complete.** Round 1: the record gained `Clip::id()`, recorded where the
clips are enumerated, and all readers go through the one resolver `clipForMuted`
(`unmuteFrozenClips`, `Track::unfreeze`, the freeze's mute loop, the replaced take's release and both
load-time releases). Round 2: the record that a COPY payload carries is rebuilt from the clips the
copy created, by position (`resolveCopiedMutedClips`, published under `requestChangesGuard()`), for
both copy paths, and the same resolution feeds the two load-time release paths. The writer and reader
of each attribute are one place (`mutedClipsAttribute`/`mutedClipPositionsAttribute`,
`parseMutedClipsAttribute`/`resolveCopiedMutedClips`). `include/Track.h` and its definition moved
together (round 1) and every target that includes it was rebuilt; round 2 changed no header.
`git diff --stat` for the two commits: `include/Track.h`, `src/core/Track.cpp`,
`include/ArrangementEdits.h`, `src/core/ArrangementEdits.cpp`, `src/core/ControlCommandsFreeze.cpp`,
the test file and the registrations.

**No collateral damage.** A two-field record (every file written before this fix) parses to
`clipId = -1` and is matched by its window exactly as before - pinned by
`aMutedClipRecordWithoutAClipIdStillReleasesItsWindow` and by the whole existing freeze family
(`logs/test-family.log`, 9/9 Passed). A project file carries `frozenMuted` ids alone:
`aSavedMutedClipRecordNamesTheClipByItsStableId` asserts the file contains no `frozenMutedPos`, and a
journal checkpoint is a document element too (no positions). A copy payload whose position list does
not line up with its record is left untouched, so a malformed payload cannot be read as a different
clip. No new limit or check was added, and `-1` cannot collide with an allocated id (ids start at 0
and `Clip::setId` ignores negatives) or with a position.

**ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, and the code above shows the
defect before the change and the fix after it.

**Sibling commands in the command files I changed** (`src/core/ControlCommandsFreeze.cpp` registers
four verbs; `src/core/ArrangementEdits.cpp` registers none):

| verb | consistent with this fix because |
| --- | --- |
| `bounce.in_place` | renders only, installs no take and records no clip (`bounceInPlace`), so the record change cannot reach it |
| `bounce.land` | mutes the whole SOURCE TRACK (`source->setMuted(true)`, `src/core/ControlCommandsBounceLand.cpp:98`) and keeps no muted-clip record |
| `freeze.track` | whole-track: `installFreezeTake` passes an EMPTY muted list (`!wholeTrack` guard, `src/core/ControlCommandsFreeze.cpp:122`), so it writes neither ids nor positions |
| `freeze.tracks` | same, per track: `BatchFreeze` calls `freezeToAudio(..., {}, ...)`; unchanged |
| `freeze.region` | the fixed path: records `Clip::id()` (`:79`), and `render.queue_bounce`'s freeze reaches the same `installFreezeTake`, so both entry points agree |
| `freeze.unfreeze` | `Track::unfreeze` calls the same `unmuteFrozenClips`/`clipForMuted` the mute used, so mute and release cannot disagree; the round-2 test drives it plus `control.undo` |
| `freeze.bus` / `freeze.unfreeze_bus` | a different record on a different object (`MixerChannel::m_freeze`); no `MutedClip`, untouched |

## Other findings

1. `ControlFreezeCommandsTranscript` fails in this build, and it is the build's plugin set, not this
   change: `logs/test-transcript.log` (EXIT=8) shows its own output - `no audible instrument in this
   build: the audibility checks cannot run` / `PASS: no audible instrument in this build: Skipped,
   never Passed`. Its script returns 77 there (see its `main()`), but its registration
   (`tests/CMakeLists.txt:8028`) sets no `SKIP_RETURN_CODE`, so ctest reports Failed where the two
   sibling transcripts report Skipped. Round 1 recorded the same failure with the product code
   reverted (`r1/logs/test-transcript-1-reverted.log`, EXIT=8), so it is independent of this fix.
   Pre-existing harness gap; not touched here. The family log cited above therefore excludes the
   three transcript tests (`-E "Transcript"`), and every unit test in the family passes.
2. `src/core/Track.cpp`'s `clipAt` comment claimed clip ids were "still index-derived
   (SPEC-stable-ids.md slice 2)" - false since S3 gave `Clip` a stable id. Corrected in round 1; worth
   a sweep for other comments that repeat that stale claim.
3. `Testing/Temporary` was untracked in the worktree when round 1 was reviewed. It is not present now
   and `git status` (including untracked files) is clean; nothing under it was touched by this work.
