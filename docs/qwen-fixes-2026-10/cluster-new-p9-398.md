FIXED

# Cluster new-p9-398: destroying a RubberBandPool can free a voice still held by a play handle

Verdict: REAL, fixed in the pool's teardown.

## Evidence (file:line on this branch)

- `include/RubberBandStretch.h:179` / `src/core/RubberBandStretch.cpp:387`: `claim()` hands out a raw
  `RubberBandVoice*` into the pool's `m_voices` (`include/RubberBandStretch.h:193`, an array of `unique_ptr`).
- `src/core/SamplePlayHandle.cpp:455`: a clip's `SamplePlayHandle` claims a voice in its constructor and
  `src/core/SamplePlayHandle.cpp:726` calls `m_rubberBand->release()` (a store into the voice) in its destructor.
- `src/core/SampleClip.cpp:870`: the clip owns its pools (`m_rubberBands`), destroyed with the clip's members.
- Before the fix, `RubberBandPool::~RubberBandPool` (`src/core/RubberBandStretch.cpp:382`) only unregistered from
  the recycler and then destroyed both voices, whether or not they were claimed.
- The clip destructor removes only the handles the engine still lists: `src/core/SampleClip.cpp:171` →
  `SampleTrack::updateClips` (`src/tracks/SampleTrack.cpp:404`, which also returns early while clip updates
  are suspended) → `AudioEngine::removePlayHandlesOfTypes` (`src/core/AudioEngine.cpp:1920`). A handle finished on
  the render thread is not deleted there: `disposePlayHandle` → `handOverToOwner()` (`src/core/AudioEngine.cpp:463`)
  → `retireSelf()` (`src/core/SamplePlayHandle.cpp:749`). It sits on the retire list holding its voice until the next
  control tick's `SamplePlayHandle::reclaimRetired()` (`src/core/AudioEngine.cpp:1638`) deletes it
  (`src/core/SamplePlayHandle.cpp:779`). If the clip is deleted before that tick, the destructor's `release()`
  writes into a voice the pool already freed. The same happens to any clip-built handle that is not in the
  engine's lists (consolidate, tests).
- The regression test shows it: with the fix reverted, the claimed voice's live count drops to 0 the moment the pool
  or clip is destroyed. The first run without the test's leak guard corrupted the heap and crashed (Sonnet's
  `02-test-red.log`).

## Fix

`src/core/RubberBandStretch.cpp:126` `RubberBandRecycler::remove()` (called by the pool destructor) now moves every
voice still in state `InUse` into the recycler's `m_orphans` (`:134`), under the registry lock it already took.
`recycleLocked()` (`:171`), run by the recycler thread whenever a release raised `s_dirtyPending`, and by
`recycleNow()`, frees the orphans that are past `InUse`. `release()` (`:357`) is the holder's last touch of the
voice, so freeing after it is safe. Unclaimed voices still die with the pool. `include/RubberBandStretch.h:115`
befriends the recycler so it can read the voice state.

Realtime: `claim()` and `release()` are unchanged (one CAS, one store). The new allocation (`push_back`) and the
frees run only on the pool-destroying control thread and on the recycler thread, never on the audio thread.
Nothing is saved or loaded differently. No control command was added.
TSan does not run on this box, so here is the race reasoning. A voice seen as `InUse` is adopted. Its later
`Dirty` store (any thread) is read with acquire by the recycler before it frees the voice. A voice seen as
`Ready`/`Dirty` cannot be claimed again, because the pool is already unreachable when it is destroyed. A claim
racing pool destruction would be a use-after-free of the pool itself, which no caller does.

Test seam (separate commit 7b69f4cecc, behaviour-neutral): `RubberBandVoice::liveVoices()`, a relaxed atomic
counter bumped in the voice's constructor and destructor. It was committed before the fix so that the RED run is
a runtime assertion failure rather than a compile error.

## Regression test

`tests/src/tracks/RubberBandPoolLifetimeTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`):
- `aClaimedVoiceOutlivesItsPool`: claim, destroy the pool, then check that the voice is alive, renders a block, and
  is freed after release + `recycleNow()`.
- `unclaimedVoicesDieWithThePool`: released or unclaimed voices die with the pool (no leak).
- `aHandleOutlivesItsDeletedClip`: a `SamplePlayHandle` holding a voice of a Complex-mode clip, then `delete clip`;
  the claimed voice survives, and after the handle is destroyed it is freed.
No skips, no sleeps or timing. A build without Rubber Band checks that `claim()` returns nullptr.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-398.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (test written, fix not yet) | `cmake --build build --target RubberBandPoolLifetimeTest -j4 > 03-build-red.log` | 0 |
| RED run | `ctest -R RubberBandPoolLifetimeTest --timeout 120 --output-on-failure > 04-test-red.log` | 8 |
| GREEN build | `cmake --build build --target zene RubberBandPoolLifetimeTest SampleClipRubberBandTest SampleClipWarpModesTest -j4 > 05-build-green.log` | 0 |
| GREEN run | `ctest -R RubberBandPoolLifetimeTest --timeout 300 --output-on-failure > 06-test-green.log` | 0 |
| Family | `ctest -R "RubberBand\|SampleClipWarpModesTest" --timeout 600 --output-on-failure > 07-test-family.log` (3/3 passed) | 0 |
| 4b revert | `git diff -- include/RubberBandStretch.h src/core/RubberBandStretch.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build | `cmake --build build --target RubberBandPoolLifetimeTest -j4 > 08-build-red.log` | 0 |
| 4b RED run | `ctest -R RubberBandPoolLifetimeTest --timeout 300 --output-on-failure > 09-test-red.log` | 8 |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build | `cmake --build build --target zene RubberBandPoolLifetimeTest -j4 > 10-build-green2.log` | 0 |
| 4b GREEN run | `ctest -R RubberBandPoolLifetimeTest --timeout 300 --output-on-failure > 11-test-green2.log` | 0 |
| Gates (before staging the new file) | `python3 .../feature_check.py <worktree> > 12-feature-check.log` | 1 (fork-sources, all-sources-reproduce: new file untracked) |
| Gates (after `git add`) | `python3 .../feature_check.py <worktree> > 13-feature-check.log` | 0, all PASS |

RED failures (09-test-red.log), verbatim:
```
FAIL!  : RubberBandPoolLifetimeTest::aClaimedVoiceOutlivesItsPool() Compared values are not the same
   Actual   (RubberBandVoice::liveVoices()): 0
   Expected (before + 1)                   : 1
   Loc: [../../tests/src/tracks/RubberBandPoolLifetimeTest.cpp(161)]
FAIL!  : RubberBandPoolLifetimeTest::aHandleOutlivesItsDeletedClip() Compared values are not the same
   Actual   (RubberBandVoice::liveVoices()): 0
   Expected (expected)                     : 1
   Loc: [../../tests/src/tracks/RubberBandPoolLifetimeTest.cpp(199)]
```

Notes. The ctest commands ran from `build/tests`. `--timeout` was added because the first RED run (before the test
leaked the handle on failure) hung in Qt's crash handler after the heap corruption. The DeepSeek worker's sandbox
could not write the log folder, so steps 05-11 were written to `runs/new-p9-398.r1/delegate/01-deepseek/logs` and
then copied into the log folder unchanged.

Delegation: Sonnet wrote the regression test and its registrations and ran the RED build and run (01-04).
DeepSeek ran the GREEN, family and 4b revert/re-apply builds and runs (05-11). Haiku was unavailable this session.
I did the diagnosis, the seam, the fix, the review, the gates and the report.

## Self-check

- **The test fails with the fix reverted and passes with it.** With the fix reverted
  (`git apply -R fix.patch`, EXIT 0), the `RubberBandPoolLifetimeTest` run gave EXIT 8, failing
  `aClaimedVoiceOutlivesItsPool` (line 161) and `aHandleOutlivesItsDeletedClip` (line 199), in `09-test-red.log`.
  With the fix re-applied (`git apply fix.patch`, EXIT 0), it gave EXIT 0 in `11-test-green2.log`. The family run
  (`SampleClipRubberBandTest`, `RubberBandPoolLifetimeTest`, `SampleClipWarpModesTest`) gave EXIT 0, 3/3 passed,
  in `07-test-family.log`.
- **The test is deterministic.** It has no sleeps, no `QTRY`, no timing and no skips. It observes the voice's
  lifetime through the seam `RubberBandVoice::liveVoices()` (a constructor/destructor counter, commit 7b69f4cecc).
  It frees released voices synchronously with `RubberBandPool::recycleNow()` before each final count. The
  background recycler cannot change a count the test reads: an adopted voice stays `InUse` (never freed) until the
  test calls `release()` itself, and every count after a release follows `recycleNow()`.
- **The fix is at the cause and complete.** The cause is the pool's teardown, so the fix is there, not in
  any one caller. `RubberBandRecycler::remove()` is called only by `RubberBandPool::~RubberBandPool`
  (`src/core/RubberBandStretch.cpp:382`). Both recycle paths, the recycler thread's `run()` and `recycleAll()`
  (from `RubberBandPool::recycleNow()`), now go through the same `recycleLocked()`, so orphans are freed on either.
  Product code builds pools in only one place, `SampleClip::ensureRubberBandPool` (`src/core/SampleClip.cpp:870`),
  and claims voices in only one place, `SamplePlayHandle` (`src/core/SamplePlayHandle.cpp:455`), whose destructor
  releases (`:726`). A fresh fff search of the tree confirmed both. That holds whatever path deletes the handle:
  engine removal, render-thread retire (`:749`), the control-tick reclaim (`AudioEngine.cpp:1638`) or a direct
  owner. The case without Rubber Band is unchanged: the pool holds no voices and `remove()` is never called.
- **No collateral damage.** Nothing touches save or load. No limit or check was added. The audio-thread
  `claim()` and `release()` are byte-identical. Pool destruction adds at most `VoiceCount` (2) `push_back`s on the
  control thread, and only for a voice that is still claimed. Unclaimed voices are destroyed exactly as before
  (slot `unclaimedVoicesDieWithThePool` checks that nothing leaks). Gates: `feature_check.py` EXIT 0, all PASS
  (`13-feature-check.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED (REAL, evidence above).

## Other findings

- `SampleTrack::updateClips` returns early while clip updates are suspended (`src/tracks/SampleTrack.cpp:404`).
  A clip deleted inside a `ClipUpdatesSuspension` scope therefore leaves its live engine handles in the engine,
  and they still point at the clip's sample and effects. This fix covers the Rubber Band voice part only; the
  handle's other borrowed clip state is not in scope here.
