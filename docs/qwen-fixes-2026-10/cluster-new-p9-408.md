ALREADY-FIXED

## Decision

The finding describes the record handle's destructor writing to `m_clip` (`setSampleBuffer`, `setRecord(false)`) after a clip was deleted. That code existed in an earlier revision of this branch and was removed by commit `e3083dce06` (2026-10-08, "build clip takes on the main thread, hand them back without touching the clip on the audio thread"), which is an ancestor of HEAD (`git merge-base --is-ancestor e3083dce06 HEAD` -> `EXIT=0`). In the current tree the destructor never touches any clip, the take carries a `QPointer<SampleClip>` instead of a raw one, and the only clip write (the reaper's) is guarded on that pointer. The finding's two side claims are also answered below: `isFinished()` returning false is the inherited design and the record handle is removed by type at stop, seek, clip teardown and track teardown; the cleanup is clip-level as well as track-level.

No product change and no new regression test are added, on purpose: submit_check.py's claim-only closure exists for exactly this case (ALREADY-FIXED in the report's first lines and no `src/`, `include/` or `plugins/` file changed), and a test written now would pass before and after any edit - the wrong test the brief warns about. What is added is the evidence below plus a run of the area's existing lifetime tests at this commit.

## Evidence in the current tree (product code at `8e48d6bd35`, branch `bugs/qwen-new-p9-408`; the commits after it change only this report)

| Claim | Code |
| --- | --- |
| The destructor does not dereference a clip at all; it finishes the accumulator and queues the take for the main thread | `src/core/SampleRecordHandle.cpp:144-163` |
| The take holds a lifetime-safe reference: `QPointer<SampleClip> clip`, so a clip deleted mid-take is not written to | `src/core/SampleRecordHandle.cpp:54-64`, field at `:59` |
| The only clip write in the record path is the reaper's, guarded on `take->clip.data()` | `src/core/SampleRecordHandle.cpp:183-192` |
| `m_clip` is still a member but is never dereferenced: the single use is the constructor initialiser, the other hit is a commented-out line | `include/SampleRecordHandle.h:122`, `src/core/SampleRecordHandle.cpp:122`, `:413` |
| Deleting an armed clip releases both prepared handles under the engine's change lock, then removes the live handle | `src/core/SampleClip.cpp:161-173`, `:269-282` |
| The live handle is removed by type (`PlayHandle::Type::SamplePlayHandle`, the type the handle registers with at `SampleRecordHandle.cpp:114`) on stop/seek and on clip updates | `src/core/SampleClip.cpp:539-547`, `src/core/SampleTrack.cpp:402-407`, `src/core/Track.cpp:417-425` |
| Removal sweeps both the render list and the staging list under `requestChangeInModel()`, so a handle that was added this period cannot outlive its track | `src/core/AudioEngine.cpp:1911-1964` |
| The handle is registered as a `SamplePlayHandle`, so every clip/track sweep above matches it | `src/core/SampleRecordHandle.cpp:114` |

## History: the code the finding describes, and the commit that removed it

`git show e3083dce06^:src/core/SampleRecordHandle.cpp`, lines 71-81, is the destructor the finding reports:

```
71: SampleRecordHandle::~SampleRecordHandle()
72: {
76: 	if (m_accum != nullptr)
77: 	{
78: 		if (auto buffer = m_accum->finish()) { m_clip->setSampleBuffer(std::move(buffer)); }
79: 	}
80: 	m_clip->setRecord( false );
81: }
```

The commit that replaced it says in its own message: "The handle's destructor, also on the audio thread, joined the drain thread and wrote the clip (setSampleBuffer, setRecord(false))." Its replacement queues the take and installs it later on the main thread through the `QPointer`.

## The finding's two side claims

- "`isFinished()` always returns false": true and inherited (`src/core/SampleRecordHandle.cpp:421-424`; the same three lines are in `e3083dce06^`). It is not a lifetime hole: the handle's life is the recording pass, and it is removed by type - at stop/seek/jump (`SampleClip::playbackPositionChanged`, `src/core/SampleClip.cpp:539-547`), on a clip update (`SampleTrack::updateClips`, `src/core/SampleTrack.cpp:402-407`), on clip destruction (`src/core/SampleClip.cpp:167-172`) and on track destruction (`src/core/Track.cpp:417-425`).
- "The visible cleanup in `SampleTrack` is track-level, not clip-level": no longer true. `SampleClip::~SampleClip` releases its own two prepared takes under `AudioEngine::requestChangesGuard()` (`src/core/SampleClip.cpp:161-173`, `:269-282`), which is the clip-level cleanup cluster new-p15-177 added and `SampleClipRecordTeardownTest` proves.

## Test matrix (procedure step 3, before any edit)

| Path | What exists | Evidence this session |
| --- | --- | --- |
| Normal path: an armed clip's prepared take is claimed, records, is installed on stop | `RecordingRealtimeTest::armedClipClaimsItsPreparedTakeWithoutAllocation`, `::claimedTakeRecordsItsInput`, `::recordPressedThenPlayRecords`, `::claimedTakeCompletionIsDeferredToTheReaper` | `ctest -R '^RecordingRealtimeTest$'` -> `EXIT=0`, 1/1 passed in 13.96 s (`logs/test-2.log`) |
| Failure path: the clip is gone before the take is installed | `RecordingRealtimeTest::clipDeletedBeforeTheTakeIsInstalledIsSafe` (`tests/src/core/RecordingRealtimeTest.cpp:826`) | same run |
| Clip teardown and claim race | `SampleClipRecordTeardownTest`, both cases | 4 passed / 0 failed in the QtTest summary; see the flake note under Other findings (`logs/test-1.log`, `logs/test-4-ctest1..5.log`) |
| Exhaustion: full take ring, full retired-take queue | `RecordingRealtimeTest::queueFullIsCounted`, `::fullRetiredTakeQueueStillInstallsClaimedTake`, `::droppedFramesArePaddedWithSilenceInTheTake` | same run |
| Audio-thread constraints: the destructor allocates nothing, the hand-over is a lock-free MPSC push | `RecordingRealtimeTest::recordHandleDestructionPerformsNoAllocation` (`:568`); the queue at `src/core/SampleRecordHandle.cpp:70-72`, the allocation-free fallback at `:98-108`, the destructor's push at `:150-160` | same run |
| Supported platforms | no platform-specific code is involved and no file is changed | `feature_check.py` PASS |

The two tests were not built in this tree and were built for this check (they are registered in `tests/CMakeLists.txt` at `:812` and `:815`).

## Commands run, with their exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-408.r1/logs`.

| Command | Result |
| --- | --- |
| `git merge-base --is-ancestor e3083dce06 HEAD; echo "ANCESTOR_EXIT=$?"` | `ANCESTOR_EXIT=0` |
| `git show e3083dce06^:src/core/SampleRecordHandle.cpp` (lines 71-81, quoted above) | `EXIT=0`, old destructor printed |
| `{ timeout 2500 cmake --build build --target RecordingRealtimeTest SampleClipRecordTeardownTest -j4; echo "EXIT=$?"; } > .../logs/build-1.log 2>&1` (run from the worktree) | `EXIT=0`, both binaries linked (`build-1.log`) |
| `timeout 2400 ctest -R '^SampleClipRecordTeardownTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo "EXIT=$?" >> .../logs/test-1.log` (run from `build/tests`) | `EXIT=8`: all four QtTest cases passed ("Totals: 4 passed, 0 failed") and the process then died of a SEGFAULT during exit teardown - see Other findings |
| `timeout 2400 ctest -R '^RecordingRealtimeTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo "EXIT=$?" >> .../logs/test-2.log` (run from `build/tests`) | `EXIT=0`, "100% tests passed out of 1", 13.96 s |
| `ctest -R '^SampleClipRecordTeardownTest$'` five more times (`logs/test-4-ctest1..5.log`) | `EXIT=0` on each, 1/1 passed |
| `for i in $(seq 1 15); do ./SampleClipRecordTeardownTest; done` (`logs/test-5-failures.txt`) | `FAILS=2 OF 15` (rc=139 on runs 1 and 12) |
| `for i in $(seq 1 20); do ./SampleClipRecordTeardownTest; done` (`logs/test-6-run.log`) | `FAILS=0 OF 20` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` before this report (`logs/gates-1.log`) | `EXIT=0`, eight rows PASS, "0 changed files" |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` with this report committed (`logs/gates-2.log`) | `EXIT=0`, eight rows PASS, "1 changed files" |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-408` (`logs/check-1.log`) | `EXIT=0`, "RESULT: PASS - submit": commits on the branch, working tree clean, report, claim-only closure and gates all PASS, five ASK items listed and answered in the Self-check below |

## Other findings

- `SampleClipRecordTeardownTest` crashes intermittently **after** its last case has passed, during process-exit teardown: the first ctest run of the session crashed (`logs/test-1.log`), 2 of 15 direct runs crashed (`logs/test-5-failures.txt`, rc=139), 0 of 20 further direct runs crashed (`logs/test-6-run.log`), 5 further ctest runs passed (`logs/test-4-ctest*.log`) and 0 of 15 completed runs under gdb crashed (`logs/test-7-gdb-*.log`, `logs/test-8-gdb-*.log`; a sixteenth gdb run was interrupted when its loop was stopped and shows neither outcome). The test calls `lmms::Engine::init(true)` but neither `Engine::destroy()` nor `AudioEngine::audioDev()->stopProcessing()` in `cleanupTestCase`, unlike most engine tests in `tests/src/core`, so the engine's render thread is still alive when static destruction begins. The crash is after "Totals: ... 0 failed", so it is not an assertion in either case and not the destructor this finding names; the worktree is unchanged from the train base (`git diff --name-only 8e48d6bd35..HEAD` is empty before this report), so the behaviour is pre-existing. I did not change it: it is a different defect (test teardown, or engine shutdown) and this job forbids fixing unrelated problems here.
- `m_clip` (`include/SampleRecordHandle.h:122`) is now write-only - the constructor initialiser is its only use, and the use at `src/core/SampleRecordHandle.cpp:413` is commented out. It is not a lifetime hazard, and removing it would be a product change on an already-fixed bug, so it is left for a cleanup lane.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable: this verdict adds no product change, so there is nothing to revert and no red/green pair exists. The finding's defect was real and was fixed by `e3083dce06`; `git show e3083dce06^:src/core/SampleRecordHandle.cpp` lines 71-81 (this session, `EXIT=0`) show the destructive destructor, and `git merge-base --is-ancestor e3083dce06 HEAD` returned `EXIT=0`, so the fix is in this branch. The area's existing tests were built and run instead: `RecordingRealtimeTest` `EXIT=0` (`logs/test-2.log`), `SampleClipRecordTeardownTest` 4 passed / 0 failed (`logs/test-1.log`).
- **Deterministic test, no wall-clock timing, sleeps or races.** The tests I cite use no injected clock: `RecordingRealtimeTest::clipDeletedBeforeTheTakeIsInstalledIsSafe` deletes the handle, then the track, then drives `SampleRecordHandle::reapRetiredTakes()` explicitly and asserts `takesReaped()` advanced; `SampleClipRecordTeardownTest` decides on `AudioEngine::modelChangeWaiters()` and `takesReaped()` states, with a deadline that only converts a missing lock into a failure. I added no test, so I added no timing.
- **The fix is at the cause and complete: every caller and sibling checked.** No edit was made. The callers and siblings of the code were read instead: the destructor (`SampleRecordHandle.cpp:144-163`), the take (`:54-64`), the reaper (`:168-216`), the two handle slots and their release (`SampleClip.cpp:195-282`), clip destruction (`:161-173`), the stop/seek sweep (`:539-547`), clip updates and track destruction (`SampleTrack.cpp:402-407`, `Track.cpp:417-425`) and the sweep itself (`AudioEngine.cpp:1911-1964`). Every one of them treats the clipped pointer as either a `QPointer` or a null-checked `take->clip.data()`; none dereferences `m_clip`.
- **No collateral damage.** No source, header, data, command or project-format file changed: the only file this verdict adds is this report. Old projects load as before because nothing that reads or writes a project changed; no limit or check was added.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `src/core/SampleRecordHandle.cpp:144-163` (destructor: no clip access), `:54-64` with the field at `:59` (`QPointer<SampleClip>`), `:183-192` (guarded install), `:122` (the only, non-dereferencing use of `m_clip`), `src/core/SampleClip.cpp:161-173` and `:269-282` (clip-level release under the change lock), `src/core/AudioEngine.cpp:1911-1964` (removal by type under the change lock), and the history above. The contract is stated in the header at `include/SampleRecordHandle.h:47-51` ("When the engine removes the handle, its destructor hands the take to the main thread ...") and in the destructor's own comment at `src/core/SampleRecordHandle.cpp:146-149`.
