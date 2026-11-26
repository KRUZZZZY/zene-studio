FIXED

# Cluster new-p21-152

`~EnvelopeAndLfoParameters()` deleted the published snapshot and every retired
one without ever asking the reader count, so a reader that still held one - the
audio path inside `fillLevel()`, or the `holdAudioState()` test seam - was left
with a freed snapshot. The destructor now takes the published snapshot away
(so a reader that arrives afterwards finds none) and waits until the claims
that are still out have come back before it frees anything.

## Verdict: REAL

The class states the invariant itself:

- `include/EnvelopeAndLfoParameters.h:298-299` - "How many readers hold a
  published snapshot (the audio thread, and the test seam above). A snapshot is
  freed only when this is zero."
- The writer path honours it: `reclaimRetiredAudioStates()`
  (`src/core/EnvelopeAndLfoParameters.cpp:665-672`) frees a retired snapshot
  only when `m_audioStateReaders` is 0.
- The reader path is built around it: `acquireAudioState()` raises the count
  before it loads the pointer (`src/core/EnvelopeAndLfoParameters.cpp:740`),
  `releaseAudioState()` lowers it after the read (`:749`). `fillLevel()` claims
  at `:362` and gives the claim back on both of its exits (`:374`, `:405`);
  the seam claims in `holdAudioState()` (`:755-761`).

Before the fix the destructor was the one path that ignored the count
(`src/core/EnvelopeAndLfoParameters.cpp:205-212`, the code the finding points
at):

```cpp
// The published snapshots: the current one and the retired ones a reader
// may still hold. The object is going away, so no reader may hold them.
delete m_audioState.exchange(nullptr);
for (AudioState* state : m_retiredAudioStates)
{
    delete state;
}
```

That is a use-after-free for a reader that claimed a snapshot before the free:
`fillLevel()` then reads `state->pahdEnv` / `state->rEnv` / `state->sustainLevel`
out of freed memory (`:380-405`), and the seam's documentation says exactly
what must not happen - "while a snapshot is held, the parameters it carries
must not be freed underneath the holder"
(`include/EnvelopeAndLfoParameters.h:192-199`).

Reachability, stated precisely:

- Deleting a track destroys its instrument and therefore these parameters on
  the control thread while the engine exists:
  `TrackContainerView::deleteTrackView()` (`src/gui/editors/TrackContainerView.cpp:462-464`)
  runs `requestChangeInModel(); delete t; doneChangeInModel();`.
- That lock is what parks the render period: `AudioEngine::renderNextPeriod()`
  takes the same `m_changeMutex` for the whole period
  (`src/core/AudioEngine.cpp:1224`; the mutex is a `std::recursive_mutex`,
  `include/AudioEngine.h:994`), and freeing render-visible memory under it is
  the documented rule at `src/core/AudioEngine.cpp:725`.
- So on *that* path the audio thread is parked when the frees happen. But the
  class neither requires that lock nor checks it, and the destructor itself
  took neither the lock nor the reader count: a caller that destroys the
  parameters without the engine lock, and any holder of the seam, gets a freed
  snapshot. The destructor is the only place that breaks the invariant it
  documents, and the wait added here is what makes the invariant true for
  every caller.

The regression proves the violation without a race: while the seam holds a
snapshot, the destruction of the parameters completes instead of waiting, so
the snapshot is freed underneath its holder (RED: `test-1-red.log`, and again
after the product change was reverted: `test-3-red-after-reverse.log`).

## The fix

`src/core/EnvelopeAndLfoParameters.cpp:205-215` (and the helper at `:693-707`):

```cpp
AudioState * const published = m_audioState.exchange(nullptr);
drainAudioStateReaders();
delete published;
for (AudioState* state : m_retiredAudioStates)
{
    delete state;
}
m_retiredAudioStates.clear();
```

```cpp
void EnvelopeAndLfoParameters::drainAudioStateReaders()
{
    if( g_teardownHook ) { g_teardownHook(); }
    while( m_audioStateReaders.load(std::memory_order_seq_cst) != 0 )
    {
        std::this_thread::yield();
    }
}
```

- The exchange first, so a reader that arrives during the teardown loads null
  and gives its claim back at once; this is the same order the class already
  used and the same one the `fillLevel()` null branch was written for
  (`src/core/EnvelopeAndLfoParameters.cpp:368-375`).
- Then the wait. A claim is out for the length of one `fillLevel()` call, so
  the wait is bounded by that claim, not by the writer. It runs on the thread
  that destroys the parameters, never on the audio path; it allocates, locks
  and logs nothing.
- The test seam `setTeardownHook()` (`include/EnvelopeAndLfoParameters.h:219-224`,
  definition `src/core/EnvelopeAndLfoParameters.cpp:639-642`) reports the wait
  before it starts, so the regression decides on the order of events instead
  of on a clock. Empty in production.
- The seam comment of `detachAudioState()` was corrected: it takes the
  snapshots away the way the destructor does, but - unlike the destructor - it
  does not wait, and its tests call it where no claim is out
  (`src/core/EnvelopeAndLfoParameters.cpp:778-791`).

No audio-thread code changed. `acquireAudioState()`, `releaseAudioState()`,
`fillLevel()`, `publishAudioState()` and `reclaimRetiredAudioStates()` are
untouched, so nothing on the audio path allocates, frees, locks, waits or logs
because of this change.

## Test matrix

| Path | Covered by |
| --- | --- |
| Normal | `EnvelopeAndLfoParametersTest` existing slots (claim/publication/`fillLevel`, shape cache, user wave, LFO phase) plus the new slot, which drives claim, publication and teardown in that order |
| Failure (the bug) | `theDestructorWaitsForTheReaderThatHoldsASnapshot`: a claim is held, the parameters are destroyed on another thread; without the wait the destructor reports nothing and completes while the claim is out |
| Exhaustion | no claim out: the drain loop is left immediately - every other `EnvelopeAndLfoParameters` destruction in the suite (and the app) takes that path; no spin, no delay |
| Reconfiguration | the same slot publishes with `updateSampleVars()` while the claim is out, so the held snapshot is *retired* and the destructor has to free both the published and the retired one after the wait |
| Audio-thread constraints | the destructor and the helper run on the destroying thread only; the audio path is unchanged; `feature_check` complexity/file-length/tautology gates PASS |
| Supported platforms | no platform-specific API (`std::this_thread::yield` is C++11, C++20 here); the header change rebuilt `zene` and five test targets |

## Exact commands and exit codes

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-152`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-152.r1/logs`. The
seam was committed first (`fd5c55fba7 test-seam(new-p21-152)`) so that the
reverse-patch run is a behavioural failure and not a build failure.

| Phase | Exact command | Exit |
| --- | --- | ---: |
| RED build (seam only) | `cmake --build build --target EnvelopeAndLfoParametersTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$?` | 0 |
| RED run | `cd build/tests && ctest -R '^EnvelopeAndLfoParametersTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 |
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

RED output (`test-1-red.log`, and the same line in
`test-3-red-after-reverse.log`):

```
FAIL!  : EnvelopeAndLfoParametersTest::theDestructorWaitsForTheReaderThatHoldsASnapshot() 'waiting' returned FALSE. (the destructor freed the published snapshot while a reader still held it)
0% tests passed, 1 tests failed out of 1
```

GREEN output (`test-2-green.log`, `test-4-green-reapply.log`):
`100% tests passed out of 1`. Family output (`test-5-family.log`):
`100% tests passed out of 5` (`EnvelopeAndLfoParametersTest`,
`LfoControllerUserWaveTest`, `ModulationLayerTest`, `ModulationRateTest`,
`SamplerEnvelopeTest`).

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

Registration: `tests/upstream-modifications.txt` lines 6157-6158 name
`include/EnvelopeAndLfoParameters.h` and `src/core/EnvelopeAndLfoParameters.cpp`
for this cluster with the regression slot; the test file is fork-new and is
already in `tests/fork-sources.txt:2829`.

## Self-check

- **The regression fails with the product change reverted and passes with it.**
  Reverting only the product diff (`fix.patch`, the destructor change) and
  rebuilding gave `ctest` EXIT=8 with the `FAIL!` line quoted above
  (`test-3-red-after-reverse.log`); reapplying it and rebuilding gave
  `100% tests passed` with EXIT=0 (`test-4-green-reapply.log`). The first RED,
  before the fix existed, was the same failure with EXIT=8
  (`test-1-red.log`).
- **The test is deterministic.** It uses the seam `holdAudioState()` to stand in
  for the audio path, destroys the parameters on a second thread, and learns
  from `setTeardownHook()` that the destructor reached the wait; the wait is
  then over because the claim is given back. There is no sleep, no clock, no
  deadline: without the wait the destructor reports nothing and completes, which
  ends the same loop, and the assertion fails. `fillLevel()` is never called on
  a freed snapshot in the failing run: the slot returns before it touches the
  holder again.
- **The fix is at the cause and complete.** The cause is the destructor freeing
  under a live claim. Every other free of a snapshot goes through
  `reclaimRetiredAudioStates()` (`:665-672`), which already checks the count, and
  `detachAudioState()` (`:783-791`) is a test seam documented as not waiting. All
  readers are covered by the one count: `fillLevel()` (`:362`-`:400`), the seam
  (`:755-761`), and the frame accessors `PAHD_Frames()` / `releaseFrames()` /
  `getLfo*Frames()` / `getLfoUserWave()`, which all claim and release around a
  single read. Nothing else in the class frees a snapshot.
- **No collateral damage.** No save/load path, model default, validator, limit
  or command changed; old projects load exactly as before (the DOM attribute
  code is untouched). The drain runs only in the destructor and returns at once
  when the count is zero, which is the state of every destruction in the app
  when the engine is parked by the change lock. The destructor does not take a
  new lock, so it cannot deadlock against teardown paths that already hold the
  engine's change lock (`TrackContainerView.cpp:462-464`).
- **Nothing new on the audio thread.** The destructor and
  `drainAudioStateReaders()` are control-thread only; the audio path's
  `acquireAudioState()`/`releaseAudioState()`/`fillLevel()` are byte-for-byte
  unchanged. No command was added, so the ControlCommandsSnapshot canary is
  untouched.
- **Registration and gates** pass as quoted above.
- **If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or the intended
  contract that shows it.** The verdict is FIXED, so this item does not apply;
  the REAL evidence is under "Verdict: REAL" - the documented invariant at
  `include/EnvelopeAndLfoParameters.h:298-299`, the writer path that honours it
  at `src/core/EnvelopeAndLfoParameters.cpp:665-672`, the reader protocol at
  `:740` and `:749`, and the destructor that broke it at `:205-212` before this
  change.
- **Local TSan does not run on this box**, so the ordering is argued from the
  code: every reader count access is `seq_cst`, the claim is raised before the
  pointer load and lowered after the read, and the destructor's wait is
  therefore a deadlock-free quiescence wait for claims that a bounded
  `fillLevel()` call gives back on its own. A reader that *starts* after the
  destructor's exchange loads null and dereferences nothing; a reader that
  starts after the destructor's last check is the object-lifetime problem every
  teardown of a live model has, which the engine's change lock
  (`AudioEngine.cpp:1224`) and the caller (`TrackContainerView.cpp:462-464`)
  own - not this class.

## Other findings

- `EnvelopeAndLfoParametersTest.cpp` has no case for the destructor's retired
  list growing past one entry while several claims are out; the new slot covers
  one claim over one publication, which is the shape of the bug.
- `detachAudioState()` still frees without waiting; it is a test seam and every
  caller uses it with no claim out, so it was left as it is and documented.
