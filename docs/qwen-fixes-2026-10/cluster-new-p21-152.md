FIXED

# Cluster new-p21-152

`~EnvelopeAndLfoParameters()` freed the published snapshot and every retired
one without honouring its own reader count, so a reader that still held one -
the audio path in `fillLevel()`/`fillLfoLevel()`, or the `holdAudioState()`
seam - was left on freed memory. Round 1 added a wait for the readers but left
three defects that the review of round 1 named; round 2 replaces the claim
protocol and the teardown order and adds deterministic regressions for all
three.

## Verdict: REAL

The class states the invariant itself:

- `include/EnvelopeAndLfoParameters.h:315-318` - "How many readers hold a
  published snapshot (the audio thread, and the test seam above). A snapshot is
  freed only when this is zero."
- The writer path honours it: `reclaimRetiredAudioStates()`
  (`src/core/EnvelopeAndLfoParameters.cpp:686-695`) frees a retired snapshot only
  when no reader is counted.
- The reader path claims before it reads and releases after
  (`acquireAudioState()`, `:762-792`; `releaseAudioState()`, `:795-798`), and
  `fillLevel()` holds the claim across `fillLfoLevel()` and the envelope loop
  (`:372`, `:424`).
- Before round 1 the destructor was the one path that ignored the count:
  `delete m_audioState.exchange(nullptr);` plus a `delete` per retired snapshot.
  That is the use-after-free the finding describes; the regression reproduces
  it (`logs/test-1-red-seam.log`, `logs/test-3-red-after-reverse.log`).

Reachability, stated precisely: a track deletion destroys its instrument and
therefore these parameters on the control thread while the engine exists
(`TrackContainerView::deleteTrackView()`, `src/gui/editors/TrackContainerView.cpp:462-464`),
and that path holds the engine change lock that parks the render period
(`AudioEngine::renderNextPeriod()`, `src/core/AudioEngine.cpp:1224`; the mutex
is a `std::recursive_mutex`, `include/AudioEngine.h:994`). The class itself
requires neither the lock nor a drained count, so it cannot rely on that; the
teardown now makes its own invariant true.

## Round 1 defects that the review named, and what round 2 does about them

1. **A null snapshot leaked a claim, and the wait then hung.** Round 1 raised
   the count and only then loaded the pointer, so an accessor that saw null
   returned without giving the claim back (`PAHD_Frames()`, `releaseFrames()`,
   `getLfo*Frames()`, `getLfoUserWave()`, `holdAudioState()`, and the null
   branch of `fillLevel()`); the destructor's wait could never finish.
   Round 2: `acquireAudioState()` raises the count only while the snapshot is
   open, and gives the claim back itself when the load finds none
   (`src/core/EnvelopeAndLfoParameters.cpp:762-792`). Every caller now sees
   null *with no claim held*, and `fillLevel()`'s null branch no longer releases
   anything (`:379-388`). The count is one value: a high `ClosedBit` marks a
   closed snapshot and the low bits count readers
   (`include/EnvelopeAndLfoParameters.h:348-352`).
2. **The destructor freed the LFO shape cache before it drained.**
   `fillLfoLevel()` reads and rebuilds `m_lfoShapeData` (`:340-360`) while it
   holds a snapshot, so round 1 freed an array a live reader was using.
   Round 2 reorders the teardown: close, exchange to null, wait, free the
   snapshots, then (after the disconnects) free the cache
   (`src/core/EnvelopeAndLfoParameters.cpp:189-225`). Nothing a reader touches
   is freed before the wait.
3. **The holder's release was not the last touch of the object, and the test
   did not prove the wait.** `releaseHeldAudioState()` decremented first and
   then wrote `m_heldAudioState`, so a teardown that saw zero could free the
   object before that write. Round 2 clears the field first and releases last
   (`:814-822`). The regression now asserts that the teardown reached the wait,
   that nothing was freed before it, and that destruction has not completed
   while the claim is still held (see the test matrix).

## The fix

`src/core/EnvelopeAndLfoParameters.cpp:189-225` (destructor):

```cpp
closeAudioState();
AudioState * const published = m_audioState.exchange( nullptr );
drainAudioStateReaders();
delete published;
for (AudioState* state : m_retiredAudioStates) { delete state; }
m_retiredAudioStates.clear();
if (g_teardownHook) { g_teardownHook(TeardownStage::SnapshotsFreed); }
// ... model disconnects ...
delete[] m_lfoShapeData;
if (g_teardownHook) { g_teardownHook(TeardownStage::CacheFreed); }
```

- `closeAudioState()` (`:714-717`) sets the closed bit, so no reader can take a
  new claim while the teardown waits. Without it a claim taken after the wait
  saw zero would let the free happen underneath that reader.
- `drainAudioStateReaders()` (`:727-737`) reports `WaitingForReaders` and waits
  for the count part to reach zero. A claim is out for one `fillLevel()` call
  at most, so the wait is bounded by that call; it runs on the destroying
  thread, never on the audio path, and allocates, locks and logs nothing.
- The claim protocol (`:762-792`) is a lock-free compare-exchange loop that
  retries only against another claim, never against the publisher, and never
  allocates.
- The audio path gained one null function-pointer test
  (`if (s_lfoCacheProbe != nullptr) { s_lfoCacheProbe(); }`, `:340`), the same
  pattern `TempoMap` uses for its probes. Nothing else on the audio path
  changed: `fillLfoLevel()`, `fillLevel()`, `acquireAudioState()` and
  `releaseAudioState()` still do not allocate, lock, wait or log.

Seam declarations: `TeardownStage` and `setTeardownHook()`
(`include/EnvelopeAndLfoParameters.h:223-235`), `setLfoCacheProbe()`
(`:241`), `audioStateReaders()` now masks the closed bit (`:246-249`).

Sibling check: `reclaimRetiredAudioStates()` still tests the raw count. It is
only reached from `publishAudioState()`, which the destructor never calls after
`closeAudioState()`, so on every reachable state the raw value and the count
part agree there; it was left untouched to keep the diff to the teardown and
the claim.

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal | the existing slots (claim/publication/`fillLevel`, shape cache, user wave, LFO phase, `theAudioPathDoesNotWaitForAPublisher`) plus the warm `fillLevel()` of the cache slot |
| Failure (the bug) | `theDestructorWaitsForTheReaderThatHoldsASnapshot`: a claim is held (the held snapshot is retired by a publication), the parameters are destroyed on another thread; the teardown must report the wait, must not have freed a snapshot or the cache, and must not have completed while the claim is held |
| Exhaustion / null snapshot | `aReaderThatFindsNoSnapshotLeavesNoClaimBehind`: with the snapshot detached, every accessor answers and leaves the count at 0, then the object is destroyed on another thread and joined - a leaked claim would hang here |
| Reconfiguration | the same failure slot publishes with `updateSampleVars()` while the claim is out, so the destructor must free the retired snapshot too, and only after the wait |
| In-flight audio reader and the cache | `theDestructorKeepsTheLfoCacheForAReaderThatIsInsideFillLevel`: the probe pins `fillLfoLevel()` before it uses the cache, the teardown starts while that reader holds its claim, and the test asserts the wait came first, that the cache was not freed, and that the reader finishes normally once it is let go |
| Audio-thread constraints | the claim is a lock-free CAS loop, the probe is one null-pointer test, the teardown runs on the destroying thread; `feature_check` complexity/file-length/tautology gates PASS |
| Supported platforms | no platform-specific code (`std::atomic<int>`, `std::this_thread::yield`, `std::function` are C++20 and Qt-version independent); the header change rebuilt `zene` and five test targets. Only Linux was run - see Self-check |

## Exact commands and exit codes

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-152`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-152.r2/logs`. The
seam (staged teardown hook, audio-path probe) is committed first
(`b377404d9c test-seam(new-p21-152)`) so that the reverse-patch run is a
behavioural failure and not a build failure.

| Phase | Exact command | Exit |
| --- | --- | ---: |
| RED build (seam + tests, no fix) | `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > .../logs/build-1-seam.log 2>&1; echo EXIT=$?` | 0 |
| RED run | `cd build/tests && ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > .../logs/test-1-red-seam.log 2>&1; echo EXIT=$?` | 8 |
| GREEN build | `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` | 0 |
| Save product patch | `git diff -- src/core/EnvelopeAndLfoParameters.cpp include/EnvelopeAndLfoParameters.h > .../logs/fix.patch; echo SAVE_EXIT=$?` | 0 |
| Reverse patch | `git apply -R .../logs/fix.patch; echo REVERSE_EXIT=$?` | 0 |
| RED build after reverse | `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > .../logs/build-3-red-after-reverse.log 2>&1; echo EXIT=$?` | 0 |
| RED run after reverse | `ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > .../logs/test-3-red-after-reverse.log 2>&1; echo EXIT=$?` | 8 |
| Reapply patch | `git apply .../logs/fix.patch; echo REAPPLY_EXIT=$?` | 0 |
| GREEN build after reapply | `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > .../logs/build-4-green-reapply.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run after reapply | `ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > .../logs/test-4-green-reapply.log 2>&1; echo EXIT=$?` | 0 |
| App + family build (header) | `cmake --build build --target zene LfoControllerUserWaveTest ModulationLayerTest ModulationRateTest SamplerEnvelopeTest -j4 > .../logs/build-5-zene-family.log 2>&1; echo EXIT=$?` | 0 |
| Family tests | `cd build/tests && ctest -R '^(EnvelopeAndLfoParametersTest\|LfoControllerUserWaveTest\|ModulationLayerTest\|ModulationRateTest\|SamplerEnvelopeTest)$' --output-on-failure > .../logs/test-5-family.log 2>&1; echo EXIT=$?` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 |

The RED output is the same in both failing runs
(`test-1-red-seam.log`, `test-3-red-after-reverse.log`):

```
FAIL!  : ...::theDestructorWaitsForTheReaderThatHoldsASnapshot() '!freedBeforeWait...' returned FALSE.
FAIL!  : ...::aReaderThatFindsNoSnapshotLeavesNoClaimBehind() Compared values are not the same
FAIL!  : ...::theDestructorKeepsTheLfoCacheForAReaderThatIsInsideFillLevel() 'cacheKept' returned FALSE.
0% tests passed, 1 tests failed out of 1
```

GREEN runs report `100% tests passed out of 1`; the family reports
`100% tests passed out of 5`.

## Gates

`feature_check.py` printed `RESULT: PASS` with exit 0
(`logs/feature-check-1.log`):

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

Registration: `tests/upstream-modifications.txt` names both changed header and
source for this cluster (the round-2 lines are the last two entries for these
files); the test file is fork-new and is in `tests/fork-sources.txt:2829`.

## Self-check

- **The regression fails with the product change reverted and passes with it.**
  Reverting the round-2 product diff (`fix.patch`) and rebuilding gave `ctest`
  EXIT=8 with the three `FAIL!` lines above
  (`test-3-red-after-reverse.log`); reapplying it and rebuilding gave
  `100% tests passed` with EXIT=0 (`test-4-green-reapply.log`). The first RED,
  before the fix existed, was the same failure with EXIT=8
  (`test-1-red-seam.log`). The reversal is not "the hook is no longer called":
  the hook still fires (the wait is still reported), and the failures are the
  order of the frees, the leaked claim, and the cache freed under a live
  reader.
- **The test is deterministic: no wall clock, no sleeps, no race.** The claim is
  held by the seam `holdAudioState()`, the reader is pinned inside
  `fillLfoLevel()` by the `setLfoCacheProbe()` probe and released by a plain
  atomic handshake, and the order of the teardown is reported by
  `setTeardownHook()` stages. The wait loops end on a flag the destructor
  itself sets, and on a destructor without the wait the object is gone, which
  ends the loop too - no deadline is needed in either direction. The last claim
  is released with `releaseHeldAudioState()`, whose write now happens before
  the decrement (`src/core/EnvelopeAndLfoParameters.cpp:814-822`), so the
  teardown cannot free the object under the holder's last write.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause is the free without a drained count, on a snapshot a reader may
  hold. Every accessor of the snapshot was audited to leave no claim behind on
  a null return: `fillLevel()` (`:372-388`), `holdAudioState()` (`:803-810`),
  `PAHD_Frames()` (`:845-852`), `releaseFrames()` (`:857-864`),
  `getLfoPredelayFrames()`, `getLfoAttackFrames()`,
  `getLfoOscillationFrames()`, `getLfoUserWave()` - all of them now get null
  only when no claim was taken, because `acquireAudioState()` balances it.
  Nothing else frees a snapshot or the cache: `reclaimRetiredAudioStates()`
  (writer side, checks the count), `detachAudioState()` (test seam, documented
  as not waiting), and the destructor (now ordered close, wait, free).
- **No collateral damage.** No save/load path, model default, validator, limit
  or command changed, so old projects load exactly as before. The count carries
  the closed bit only during destruction, and `audioStateReaders()` masks it, so
  the seam and the publication path keep their meaning. The destructor takes no
  new lock, so it cannot deadlock against the teardown paths that already hold
  the engine change lock (`TrackContainerView.cpp:462-464`), and the wait is
  bounded by one render period.
- **Nothing new on the audio thread.** The audio path gained one null
  function-pointer test; the claim loop is lock-free and bounded. No command was
  added, so the ControlCommandsSnapshot canary is untouched, and no undo path
  changed.
- **If the verdict were ALREADY-FIXED or FALSE-POSITIVE:** it is FIXED, so this
  item does not apply; the evidence is the "Verdict: REAL" section with the
  invariant (`include/EnvelopeAndLfoParameters.h:315-318`) and the code that
  broke it.
- **Registration and gates** pass as quoted above.
- **Platforms.** The box is Linux only, so macOS and Windows were not run; the
  change uses no platform API, only `std::atomic<int>`,
  `std::this_thread::yield` and `std::function`, which are C++20 standard and
  already used in this file and in `TempoMap`. This is stated as unverified for
  those platforms rather than claimed.
- **Local TSan does not run on this box**, so the ordering is argued from the
  code: every access to the count is `seq_cst`, the claim is a
  compare-exchange that sees the closed bit, and the wait only ends when the
  count part is zero with the closed bit set, after which no claim can be
  taken. A reader that arrives after the close loads null, takes no claim and
  touches no snapshot.

## Other findings

- `detachAudioState()` still frees the snapshot without waiting; it is a test
  seam used only where no claim is out, and its comment now says so.
- `reclaimRetiredAudioStates()` keeps the raw count test; reachable only from
  the writer side, which never runs after `closeAudioState()`.
