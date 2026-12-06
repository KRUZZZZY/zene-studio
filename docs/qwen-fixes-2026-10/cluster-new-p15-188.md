FIXED

# Cluster new-p15-188

`Arrangement-record events can outlive their audio clip pointer` - the ring queues a raw
`const SampleBuffer*` for an audio cell's launch, and nothing dropped those events when the
project that owned the buffer was closed. `Song::clearProject()` retires the session audio
cache and the close AFTER that frees the buffers (`include/SessionAudioCells.h`, "Lifetime"),
so a performance queued across two closes left events naming freed storage, and
`session.arrangement_record_land` dereferenced them. Fixed at the cause: a project close now
discards the queued events (`SessionArrangementRecorder::discard()`), because the grid, the
pattern ids and the clips a queued event names all belong to the project being destroyed.

## Why the item is real (evidence, this branch)

1. The event stores the pointer: `include/SessionArrangementRecorder.h:99` -
   `const SampleBuffer* audioClip = nullptr;` inside `Event`, and `recordStart()` at
   `include/SessionArrangementRecorder.h:152-158` copies it in.
2. The audio thread fills it from the launched cell's published content:
   `src/core/SessionFollow.cpp:510-519` (`recordArrangementStart()` ->
   `m_recorder.recordStart( track, scene, tick, content->patternId, content->clip )`).
   All three producers (`afterLaunchEvents` line 230, the Follow Action fire line 369 in the same
   file, the scene follow `src/core/SessionSceneFollow.cpp:290`) run on the audio thread through
   that one function.
3. That clip is model-thread cache storage: `src/core/SessionPlayback.cpp:214-226`
   (`publishSessionCell()` -> `sessionaudio::prepare()`), and `include/SessionAudioCells.h:96-101`
   states the contract - "The pointer stays valid until the project is closed twice over
   (retire())".
4. The second close frees it: `src/core/SessionAudioCells.cpp:276-291` (`retire()`; the free is
   `all.retired.clear()` at line 281) and `src/core/Song.cpp:1868`, where `clearProject()`
   calls it while holding the model-change lock.
5. The ring did not follow the project out: `src/core/SessionFollow.cpp:475-478` says the ring
   is deliberately NOT cleared by a scheduler reset (the performance that just ended is what a
   land pass needs), and before this fix nothing else cleared it - the class had `pop()` and
   `snapshot()` only, and `Song::clearProject()` never touched the recorder.
6. The dereference that closes the loop: `src/core/ControlCommandsSessionRecordLand.cpp:221`
   (`pair.audioClip->empty()`) and lines 227-234 (`->data()`, `->size()`, `->sampleRate()`,
   `->audioFile()`). `validateLandPairs()` (same file, line 263) only skips a pair whose song
   track or grid cell is gone, so a fresh project that has a track at that index and a cell at
   that scene reaches the dereference. Two closes plus one land is exactly the reported trigger.

The regression test proves both halves deterministically: `sessionaudio::holdsClipForTest()`
(the seam added by cluster new-p15-204) reports the buffer owned after the first close and
freed after the second, while the ring still carried the events before the fix.

## The fix

- `include/SessionArrangementRecorder.h:210-223` - `discard()`: the consumer index moves to the
  producer's, which is how an SPSC queue drops its contents. It writes no index the producer
  owns, moves no storage, allocates nothing, and is model-thread only ("and only where no
  producer runs" - `clearProject()` holds the model-change lock, the same guarantee
  `sessionaudio::retire()` already relies on). The counters keep their tally and the armed state
  is untouched: those are the tap's, not the project's.
- `src/core/Song.cpp:1864-1868` - `clearProject()` calls it immediately BEFORE
  `sessionaudio::retire()`, so at no instant does the ring name a buffer the close is about to
  free. This is the one place the session audio cache is retired, and every project
  replacement goes through it (`Song::loadProject` -> `clearProject()`, `src/core/Song.cpp:2171`;
  `Engine::destroy()` -> `s->clearProject()`, `src/core/Engine.cpp:114`).
- `docs/SESSION-ARRANGEMENT-RECORD.md` - the ring section now states the rule the code follows:
  a reset keeps the performance, a project close discards it.
- `tests/upstream-modifications.txt` - the entry for `src/core/Song.cpp` naming this reason
  (the file is inherited; the header and the test are fork-new, `tests/fork-sources.txt:1439`
  and `:2883`).

No scheduler `reset()` semantics changed: `session.stop_all` and `session.back_to_arrangement`
still keep the performance landable (the doc bullet and the tests that drive it are untouched).
No control command was added; no audio-thread code path changed.

## Regression test

`tests/src/core/ControlSessionRecordLandPlaybackTest.cpp` -
`aProjectCloseDropsThePerformanceItsClipsBelongTo()`, in the existing file for this area
(it already owns the audio-cell fixture, `setAudioCell()`, `playOneSpan()` and the armed ring):

1. an audio cell on a sample track is published from the scheduler and launched+stopped, so the
   ring holds the launch's `start` (with the clip `prepare()` published) and its `stop`;
   the test reads the queued clip pointer from `snapshot()` and asserts
   `sessionaudio::holdsClipForTest()` owns it;
2. `Song::clearProject()` - the first close: **the ring must be empty**, and the clip is still
   owned (retired, not freed);
3. `Song::clearProject()` - the second close: the buffer is now FREED
   (`!holdsClipForTest()`, asserted, so the test cannot pass by never reaching the hazard) and
   the ring is still empty;
4. `session.arrangement_record_land` on the fresh project refuses with
   `nothing has been recorded` instead of reading the freed buffer.

Deterministic: no sleeps, threads, timers or wall clock. The test drives the scheduler periods
itself (`playOneSpan()`), injects the launch/stop ticks, and reads ownership through the
`LMMS_TESTING` seam. Without the fix step 2 fails (`pending() == 2`), which is the run recorded
as RED below. Test matrix:

| Path | What it checks | Where |
| --- | --- | --- |
| normal | a performance lands, and lands with the launch's audio, before any close | `anAudioCellsGainAndLoopReachTheLandedClip`, `aCellWithNoPlaybackSettingsLandsANeutralClip`, `ControlSessionRecordLandTest.*` (family run) |
| failure | a land on a fresh project refuses instead of dereferencing | new case, step 4 |
| exhaustion | ring capacity / dropped events are untouched (`Capacity`, `dropped()`, `shouldRecord()`) | `SessionArrangementRecordTest` (family run) |
| reconfiguration | an engine-rate change replaces clips and parks them (new-p15-204); the queue is discarded at the close either way | `SessionAudioCellPlaybackTest.aRateReplacedClipSurvivesTheCloseThatStillNamesIt` (family run) |
| audio thread | `discard()` is model-thread only, under the model-change lock; no allocation, lock, wait, free or log; `push`/`pop`/`snapshot`/`shouldRecord` byte-identical | diff + `audioPathIsLockFree()` static_assert (unchanged) |
| platform | no platform-specific code; atomics already declared by the class; no Qt API used | build |

## Commands and EXIT codes

Run from the worktree root unless the working directory says otherwise. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-188.r1/logs/`.

| # | Command | EXIT | Log |
| --- | --- | ---: | --- |
| 0 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` (baseline, before any edit) | 0 | `build-1-baseline.log` |
| 0 | `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`; baseline green) | 0 | `test-1-baseline.log` |
| 1 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` (test added, fix NOT applied) | 0 | `build-2-red.log` |
| 2 | `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **RED**, without the fix | 8 | `test-2-red.log` |
| 3 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` (with the fix) | 0 | `build-3-green.log` |
| 4 | `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **GREEN** | 0 | `test-3-green.log` |
| 5 | `cmake --build build --target zene ControlSessionRecordLandPlaybackTest ControlSessionRecordLandTest ControlSessionRecordLandUndoTest SessionArrangementRecordTest SessionAudioCellPlaybackTest SessionPlaybackTest SessionPlaybackRenderTest SessionSchedulerTest SessionModelTest SessionFollowTest SessionSceneFollowTest SessionGridRecordTest SessionTransportBarTest SessionTransitionsTest SessionAudioRecorderTest SessionAudioRecordTest -j4` (header changed: `zene` plus the whole family) | 0 | `build-4-family.log` |
| 6 | `ctest -R '^(ControlSessionRecordLandPlaybackTest\|ControlSessionRecordLandTest\|ControlSessionRecordLandUndoTest\|SessionArrangementRecordTest\|SessionAudioCellPlaybackTest\|SessionPlaybackTest\|SessionPlaybackRenderTest\|SessionSchedulerTest\|SessionModelTest\|SessionFollowTest\|SessionSceneFollowTest\|SessionGridRecordTest\|SessionTransportBarTest\|SessionTransitionsTest\|SessionAudioRecorderTest\|SessionAudioRecordTest)$' --output-on-failure` (in `build/tests`) - 16/16 | 0 | `test-4-family.log` |
| 7 | `ctest -R '^ControlSessionTransitions$' --output-on-failure` (in `build/tests`) - the agent-path driver: arm, launch, land, `project.save` + `project.open` | 0 | `test-5-transitions.log` |
| 8 | `git diff -- include/SessionArrangementRecorder.h src/core/Song.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 9 | `git apply -R .../logs/fix.patch` (product change reversed) | 0 | - |
| 10 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` (reversed) | 0 | `build-5-red-reversed.log` |
| 11 | `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **RED again** | 8 | `test-6-red-reversed.log` |
| 12 | `git apply .../logs/fix.patch` (restored) | 0 | - |
| 13 | `cmake --build build --target ControlSessionRecordLandPlaybackTest zene -j4` (restored) | 0 | `build-6-green-restored.log` |
| 14 | `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **GREEN again** | 0 | `test-7-green-restored.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 16 | `git diff HEAD~1 HEAD -- include/SessionArrangementRecorder.h src/core/Song.cpp > .../logs/fix-from-commit.patch` (the reproduction the proof manifest cites: the product hunks alone, taken from the commit) | 0 | `fix-from-commit.patch` |
| 17 | `git apply -R .../logs/fix-from-commit.patch` (product change reversed from the COMMIT; only those two files are modified) | 0 | - |
| 18 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` then `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **RED** from the commit (build 0, test 8) | 8 | `build-7-red-from-commit.log`, `test-8-red-from-commit.log` |
| 19 | `git apply .../logs/fix-from-commit.patch` (restored; `git status` clean) | 0 | - |
| 20 | `cmake --build build --target ControlSessionRecordLandPlaybackTest -j4` then `ctest -R '^ControlSessionRecordLandPlaybackTest$' --output-on-failure` (in `build/tests`) - **GREEN** from the commit (build 0, test 0) | 0 | `build-8-green-from-commit.log`, `test-9-green-from-commit.log` |

The RED output is a behavioural failure, not a build failure (steps 2 and 11 are identical):

```
FAIL!  : ControlSessionRecordLandPlaybackTest::aProjectCloseDropsThePerformanceItsClipsBelongTo()
         'recorder().pending() == 0' returned FALSE.
         (a project close left queued the performance that the closed project's grid, patterns and clips belong to)
Totals: 8 passed, 1 failed, 0 skipped, 0 blacklisted, 973ms
0% tests passed, 1 tests failed out of 1
```

With the fix the same binary prints `100% tests passed out of 1` (steps 4 and 14), and the
family run prints `100% tests passed out of 16`.

Gate table (`gates-1.log`, exit 0):

```
feature-check kads-new-p15-188 (base 8e48d6bd3, 5 changed files; ...)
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

## Files changed

- `include/SessionArrangementRecorder.h` (fork-new: `discard()`)
- `src/core/Song.cpp` (inherited: the `clearProject()` call, registered in
  `tests/upstream-modifications.txt`)
- `tests/src/core/ControlSessionRecordLandPlaybackTest.cpp` (fork-new: the regression case and
  the `recordedAudioClip()` helper)
- `tests/upstream-modifications.txt` (registration)
- `docs/SESSION-ARRANGEMENT-RECORD.md` (the ring's close rule)
- `docs/qwen-fixes-2026-10/cluster-new-p15-188.md` (this report)

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes):**
  yes, both directions measured. Reversed (steps 8-11): `git apply -R` exit 0, rebuild exit 0,
  `ctest` **exit 8** with the assertion quoted above. Restored (steps 12-14): `git apply` exit 0,
  rebuild exit 0, `ctest` **exit 0**. Before the fix existed at all (steps 1-2) the same binary
  failed the same way, exit 8 - so the test fails for the bug, not for the patch application.
  Rows 16-20 repeat the pair from the COMMIT itself (reverse `git diff HEAD~1 HEAD -- <product
  files>`, rebuild, run: exit 8; re-apply, rebuild, run: exit 0) - that is the reproduction
  `logs/proof.json` names, and the working tree is clean afterwards.
- **Deterministic:** yes. No sleeps, timers, threads or wall clock. The test drives the
  scheduler's periods itself (`playOneSpan()`), injects the launch/stop ticks, and reads clip
  ownership through the `LMMS_TESTING` seam `sessionaudio::holdsClipForTest()`. The dummy render
  thread is stopped in `initTestCase()` (the repo's idiom), so the test is the only producer.
- **The fix is at the cause and complete:** yes. The cause is "the queue outlives the project
  whose resources it names"; the free it races has exactly one caller
  (`sessionaudio::retire()`, `src/core/Song.cpp:1868`) and every project replacement reaches that
  caller through `clearProject()` (load path `src/core/Song.cpp:2171`, shutdown
  `src/core/Engine.cpp:114`), so the discard sits in the one window where no producer runs and
  before the free. Siblings checked and left alone on purpose: the scheduler `reset()` keeps the
  performance (documented contract, `src/core/SessionFollow.cpp:475-478`), the audio recorder's
  own queue is already cancelled one line above, `sessionarrangement recorder`'s producers
  (`afterLaunchEvents`, Follow Action fire, scene follow) are untouched, and no reader of the
  event's `audioClip` other than the land pass exists (grep: `audioClip` in
  `ControlCommandsSessionRecordInternal.h` / `ControlCommandsSessionRecordLand.cpp`).
- **No collateral damage:** yes. Nothing is saved or loaded differently - the change touches
  only the in-memory queue at close, and `all-sources-reproduce` plus the 16-test family and the
  `ControlSessionTransitions` driver (which saves and reopens the project) pass. No limit or
  check was added, so no caller can be newly rejected: `discard()` cannot refuse anything, and
  the land's existing refusals are unchanged. A project that never closes is unaffected.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED, and the code
  evidence above is from this branch before the change (the ring had no clear path at all).
- **Realtime, undo, commands:** `discard()` runs on the model thread inside the model-change
  lock; it allocates nothing, frees nothing, locks nothing, waits on nothing and logs nothing.
  The audio-thread producer path (`push()`, `shouldRecord()`, `closesRecordedStart()`) is
  byte-identical, and `audioPathIsLockFree()`'s static_assert is untouched. The land pass's ONE
  composite journal checkpoint is unchanged, so undo is still one honest step. No control
  command was added: the diff touches no `ControlCommands*`, `ControlReversibilityTable*`,
  `ControlRegistry*` or `tools/mcp-zene-control/zene_control/commands_snapshot.json` file, so
  the snapshot canary and its sibling set (`session.*`) are unmoved by this change.
- **Portability:** no Qt API in the fix, no `std::filesystem`, no POSIX paths in the test (it
  uses `QTemporaryDir`).

## Other findings

- An armed tap survives a project close, so the reset the close requests can still push the
  `stop` of a slot it ends into the fresh ring, where it lands as an unmatched stop. Harmless
  in itself (no clip is made), but if such a stop arrives after a NEW start for the same cell it
  would close that span early. Pre-existing, and outside this finding: the fix deliberately
  leaves the armed state alone because the arm command documents it as mode state, not project
  state.
- `session.arrangement_record_status` keeps answering `recorded`/`dropped` with the closed
  project's tally after a close (the queue is dropped, the counters are not reset). Left as is
  on purpose - the counters are the tap's cumulative telemetry, and resetting them would change
  reported state outside this bug.
