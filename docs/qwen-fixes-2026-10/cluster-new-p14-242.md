FIXED

# cluster new-p14-242 - the audio overrun count was published after the frame snapshot

Finding (Luna patrol, BUG 6): "The ring publishes an even sequence value before incrementing
`m_overwritten`. A reader can therefore accept the new frames while observing the old overrun count."
Where: `include/RetroAudioRing.h:113` (historical). When: "The producer is paused after publishing
the even sequence but before updating `m_overwritten`; a snapshot times out and reads
`overwrittenCount()` during that gap, underreporting frames overwritten for the copied window."
Suggested fix: "Update the overrun counter before publishing the even sequence, so both are covered
by the same snapshot boundary."

## Verdict: REAL - fixed in two steps; the second answers the round-2 review

- **Round 1** (the finding as written): `push()` published the even sequence at
  `include/RetroAudioRing.h:134` (base commit) and incremented `m_overwritten` at `:141`, outside
  the boundary the sequence defines. Reproduced, fixed, red/green in round 1's logs.
- **Round 2** (the review of round 1, and a real gap): the capture read the count and copied the
  frames in two separate steps - `src/core/RetroAudioCapture.cpp:212` then `:215` on the round-1
  tree - while `include/RetroAudioRing.h:115` lets a producer that already passed the snapshot
  check continue through publication. On a timed-out snapshot nothing holds that producer back, so
  the copy could include a period whose loss the count did not. Round 1 fixed the order inside one
  `push()`; it did not make the count and the frames one observation. That is fixed here.

### Round 1: the order inside `push()`

`copyOut()` (`:199-230` then) accepts a copy when the even sequence it read before the copy is still
the value it reads afterwards; `overwrittenCount()` was not covered by that sequence, so the count a
reader got could belong to the previous period. The loss is now counted before the even sequence is
published (`include/RetroAudioRing.h:133-147`: counter at `:142`, even store at `:144`), so the
release store of the sequence publishes head, slots and count as one boundary. The file already did
this for the other counter: `push()`'s paused branch (`:115-121`) increments `m_pausedDrops` before
it stores `m_writerAck`, and `dropPeriod()` (`:244-252`) does the same.

Round-1 evidence (logs in `.../new-p14-242.r1/logs`): red `test-1-red-seam.log` **EXIT 8**
(`probe.overwritten 0` vs 64, `window.overwritten 0` vs 1024, 17 others passed); green
`test-7-green-unit.log` **EXIT 0** (19 passed); step 4b `test-3-red-reverted.log` **EXIT 8** and
`test-4-green-restored.log` **EXIT 0**.

### Round 2: the count and the frames are one validated copy

`takeWindow()` no longer reads the counter at all. `copyOut()` gained an out-parameter
(`include/RetroAudioRing.h:199-252`):

```cpp
std::size_t copyOut(SampleFrame* dst, std::size_t maxFrames,
                    std::uint64_t* overwrittenOut = nullptr) noexcept
```

and the counter is read **inside** the validated attempt - after the odd-sequence check and before
the head read (`:219-228`):

```cpp
const auto sequence = m_sequence.load(std::memory_order_acquire);
if ((sequence & 1u) != 0u) { continue; }  // the producer is writing
const auto overwritten = m_overwritten.load(std::memory_order_relaxed);
if (overwrittenOut != nullptr) { *overwrittenOut = overwritten; }
```

The capture takes the count from that copy: `copyTagValidated()` passes `&overwritten` on every
attempt (`src/core/RetroAudioCapture.cpp:85-111`, the pass at `:104`) and `takeWindow()`
(`:196-248`) uses the value of the accepted attempt (`:216-222`) instead of reading the ring
separately.

Why the pairing is exact, not merely closer:

- On acceptance the attempt's first and last sequence reads are equal, so **no push overlapped the
  region** - not even one that started and was paused, which would have left the sequence odd.
- A push that *completed* before the first sequence read happens-before it (acquire load against the
  release even store), and since round 1 its counter increment is sequenced before that same release
  store, so the counter read inside the region sees it. Both the head and the counter are published
  by the same store now; a counter/head disagreement would require the frames and the head to
  disagree, which the pre-existing protocol already excludes.
- A period that publishes *after* the accepted read can only affect a later window: its stores are
  not covered by that attempt's sequence value, and the attempt was already accepted on a value that
  predates it.
- The rate-tag loop in `copyTagValidated()` re-takes both count and frames on a retry, so the window
  that is finally labelled with a rate also carries the count of that same copy.

The two regressions also reverse round 1's direction: round 1 drove the consumer from inside the
producer's publication, round 2 drives the producer's publication from inside the consumer's copy -
between its count read and its frame reads - which is the ordering the review asked for.

The blocked window is gone: `takeWindow` has no separate counter read left (`window.overwritten` at
`:222` comes from the copy), so nothing can slip between a count read and a frame read. On a refused
window (no consistent copy) the field carries the last attempt's observation; frames are cleared and
the take is refused, so nothing is paired with it.

### Two commits, so the red build reaches an assertion

- `4902178edd` **test(ring)**: the copy seam and the `overwritten` out-parameter, with the count
  still read before the loop - i.e. the round-1 *behaviour*, moved from `takeWindow` into
  `copyOut` so the caller can be handed one value. Behaviour of the product path is unchanged by it.
- `5fed9749dc` **fix(new-p14-242)**: the counter read moves inside the validated attempt.

Step 4b reverses only the second, so the reverted build compiles and the tests fail on their
assertions rather than on a missing symbol.

## The fix (final tree)

| File | Change |
| --- | --- |
| `include/RetroAudioRing.h:133-147` | the loss is counted (`:142`) before the even sequence is published (`:144`) - round 1 |
| `include/RetroAudioRing.h:199-252` | `copyOut()` reports the count of the window it returns, read inside the validated attempt (`:219-228`) - round 2 |
| `include/RetroAudioRing.h:320-328` | `overwrittenCount()`'s contract states the ordering |
| `include/RetroAudioRing.h:151-166`, `:254-268`, `:357-375`, `:408-416` | the two test seams (`setPublishTestHook`, `setCopyTestHook`), `#ifdef LMMS_TESTING` only |
| `src/core/RetroAudioCapture.cpp:85-111`, `:196-248` | the take's count comes out of the same copy as its frames |
| `tests/src/core/RetroAudioCaptureTest.cpp:443-471`, `:478-509` | round-2 regressions (ring level, capture level) |
| `tests/src/core/RetroAudioCaptureTest.cpp:369-437` | round-1 regressions, unchanged and still passing |

## Test matrix

- **Normal path** - `theOverwriteCountIsPublishedWithTheWindowItDescribes`
  (`tests/src/core/RetroAudioCaptureTest.cpp:369-404`): a 64-frame ring, a first push that lost
  nothing (count 0 at publication) and a second that must publish its chunk together with a count of
  64; all 64 copied frames are compared with the pusher's values.
- **Failure path (round 1)** - the same test's second push: before the round-1 fix the frames were
  the new ones while the count read 0.
- **Failure path (round 2, the review)** - `theCopiedWindowCarriesTheCountOfTheSameSnapshot`
  (`:443-471`): the copy seam publishes a 64-frame period exactly between the count read and the
  frame reads, and the count the copy returns must be that period's (64), not the pre-copy 0.
  `aTimedOutSnapshotPairsTheCountWithTheFramesItCopied` (`:478-509`) does the same through the real
  consumer: a 1 Mi-frame capture filled to capacity, `takeWindow()` with `quiesced == false`
  (the quiesce wait cannot be acknowledged while the seam holds the copy), a period published
  between count and frames, and `window.overwritten == before + 1024` with the newest frame from
  that period.
- **Exhaustion** - both capture-level tests fill the ring to `capacity()` first, so the period that
  publishes mid-copy is one that pushes frames out of a full window; expectations are computed from
  the ring (`before`, `capacity()`, `chunk.size()`), not hardcoded to the default capacity.
- **Reconfiguration** - the rate-transition path (`discardRetained()` on a rate change, counters
  untouched by design) stays covered by `aRateTransitionKeepsTheCumulativeCounters`
  (`:841-849`) and by `aTakeLabelsOneSampleRateEvenAfterAnEngineRateChange`, both in the same
  binary; `copyTagValidated()` re-takes count and frames together on its own retries.
- **Audio-thread constraints** - the copy seam is on the consumer side (nothing new runs on the
  audio thread); the producer path is unchanged by round 2 except that `copyOut` is not a producer
  function at all. `python3 tests/rt-safety-sweep.py --check` **EXIT 0**, "3 hit(s) in 2 key(s) ...
  0 key(s) fresh" over the declared audio-thread paths (`gate-rt-safety.log`), and
  `theProducerPathDoesNotAllocate` still reports 0 allocations (in the 21 passing tests).
- **Supported platforms** - only `std::atomic` and C++17 `static inline` members; no Qt and no
  platform API in the added lines; the consumer-side seam uses the same atomics pattern as the
  existing publish seam. `zene` and seven test targets were rebuilt with the changed header
  (`build-2`, `build-4`, `build-5`).

## Commands and EXIT codes

Logs, round 2: `L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-242.r2/logs`.
Logs, round 1: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-242.r1/logs`.
`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-242`.

Round 2 RED first (seam commit in the tree, fix not written):

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-1-red.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | **8** | `test-1-red.log` - 19 passed, 2 failed (`overwritten 0` vs 64; `window.overwritten 0` vs 1024) |

Round 2 GREEN:

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-2-green.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | 0 | `test-2-green.log` |
| `cd $W/build/tests && ./RetroAudioCaptureTest` | 0 | `test-3-green-unit.log` - 21 passed, 0 failed, 0 skipped |

Round 2 step 4b (the seam commit is excluded, so the reverted tree builds):

| Command | EXIT | Log |
| --- | --- | --- |
| `git diff 4902178edd 5fed9749dc -- include/RetroAudioRing.h > $L/fix.patch` | 0 (`DIFF_EXIT=0`) | `step4b-red.log` (`fix.patch`, 50 lines) |
| `git apply -R $L/fix.patch` | 0 (`APPLY_REVERSE_EXIT=0`) | `step4b-red.log` |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-3-red-reverted.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | **8** (`CTEST_EXIT=8`) | `test-4-red-reverted.log` - 19 passed, 2 failed (0 vs 64; 0 vs 1024) |
| `git apply $L/fix.patch` | 0 (`APPLY_FORWARD_EXIT=0`) | `step4b-green.log` |
| `cmake --build $W/build --target zene RetroAudioCaptureTest -- -j4` | 0 | `build-4-green-restored.log` |
| `cd $W/build/tests && ctest -R '^RetroAudioCaptureTest$' --output-on-failure` | 0 (`CTEST_EXIT=0`) | `test-5-green-restored.log` |

Family (ring/capture/retro plus the realtime sweep's positive control), after rebuilding the six
family targets that include the changed header:

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build $W/build --target RetroTakeDefaultPathTest MidiRetroCaptureTest RetroMidiCaptureCommandsTest RecordingInputPathTest RetroMidiRingTest SessionAudioRecordTest -- -j4` | 0 | `build-5-family.log` |
| `cd $W/build/tests && ctest -R '^(RetroAudioCaptureTest\|RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroTakeDefaultPathTest\|SessionAudioRecordTest\|RecordingInputPathTest\|RtSafetySelfTest)$'` | 0 | `test-6-family.log` - 100% tests passed out of 8 |

Gates:

| Command | EXIT | Log |
| --- | --- | --- |
| `python3 tests/rt-safety-sweep.py --check` | 0 | `gate-rt-safety.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` | 0 | `gates-1.log` (table below) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W new-p14-242` | 0 | `submit-1.log`, `submit-2.log` - `RESULT: PASS - submit` |

`gates-1.log` (unpiped exit 0):

```
feature-check kads-new-p14-242 (base 8e48d6bd3, 5 changed files; logs in .../build/feature-check)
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

Round 1's commands and codes are in `.../new-p14-242.r1/logs` and in this report's first version
(the same report file, previous revision): red EXIT 8, green EXIT 0, step 4b 8 / 0, family 8/8.

## Registration

`include/RetroAudioRing.h` is already fork-NEW (`tests/fork-sources.txt:1405`),
`src/core/RetroAudioCapture.cpp` and `tests/src/core/RetroAudioCaptureTest.cpp` are already in the
manifests, so changing them needs no manifest edit. The report itself is registered in
`tests/fork-sources.txt` (kept from round 1, list ends with a newline). No inherited upstream file
was touched, so `tests/upstream-modifications.txt` is unchanged.

## Self-check

**The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Round 2, reversed (`git apply -R $L/fix.patch`, `APPLY_REVERSE_EXIT=0`): build `build-3-red-reverted.log`
**EXIT 0**, `ctest -R '^RetroAudioCaptureTest$'` **EXIT 8** with
`theCopiedWindowCarriesTheCountOfTheSameSnapshot` (`Actual (overwritten): 0`,
`Expected 64`) and `aTimedOutSnapshotPairsTheCountWithTheFramesItCopied`
(`Actual (window.overwritten): 0`, `Expected before + 1024`). Restored (`APPLY_FORWARD_EXIT=0`):
build **EXIT 0**, ctest **EXIT 0**, unit binary **EXIT 0** with 21 passed. Both red runs are
assertion failures, not build failures: the seam commit is a separate commit, so reverting the fix
leaves every symbol the tests use in place. Round 1's pair (`test-1-red-seam.log` **EXIT 8**,
`test-2-green.log` **EXIT 0**) is unchanged and still in the tree.

**The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
it uses).** Both round-2 tests are single-threaded and driven by the ring's copy seam
(`RetroAudioRing::setCopyTestHook`, `include/RetroAudioRing.h:254-268`), which is called inside
`copyOut()` between the count read and the head read (`:229-231`). The probe publishes one period
from that exact point; for the capture-level test it releases the snapshot flag for that one push
(the period models a producer that read the flag *before* the consumer armed its snapshot, which is
the interleaving the review described), then re-arms it - still no thread, no sleep, no timer. The
injected values are frame counts (64-frame ring and pushes; the capture's `capacity()`, a
1024-frame period, `before` read from the ring). The hooks are cleared by RAII guards
(`PublishSeam`, `CopySeam`) so a failing assertion cannot leave a hook pointing at a destroyed
probe. Round 1's capture-level test does pass through `takeWindow()`'s bounded quiesce wait, but its
outcome cannot vary: the producer is parked inside `push()` and cannot store the acknowledgement.

**The fix is at the cause and complete: every caller and sibling of what you changed was checked and
stays consistent.** Cause 1 (round 1): the order of two stores in `push()`; the counter is now
published with the frames. Cause 2 (round 2): the count and the frames were two observations; they
are now one validated copy, and `takeWindow()` has no separate counter read left. Callers of the
counter: `RetroAudioCapture::takeWindow()` (now via the copy, `src/core/RetroAudioCapture.cpp:216-222`),
the capture status (`src/core/ControlCommandsRecordingRetro.cpp:115-116`, a cumulative live read
with no frames to pair, unchanged), the take's `overwritten_frames` (`:216-217`, from
`Window::overwritten`, now exact), and `copyOut()`'s other callers, which keep the two-argument form
(defaulted out-parameter) - `tests/src/core/RetroAudioCaptureTest.cpp:107`, `:272`. Siblings inside
the ring: `m_pausedDrops` is published before `m_writerAck` in `push()` (`:115-121`) and
`dropPeriod()` (`:244-252`), so they need no move; `discardRetained()` (`:262-271`) leaves counters
alone by documented design; `reset()` (`:305`) runs with neither side live. The one sibling that
shares round 1's pattern is the MIDI ring (`include/RetroMidiRing.h:158-163`), reported under
`## Other findings` rather than smuggled into this diff; its consumer does not pair a copy with the
counter inside a handshake today.

**No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers that legitimately exceed it.** No project, save, serialisation or
command schema is touched: the diff is three source files and one test
(`git diff --stat 8e48d6bd3..HEAD`). No limit and no new check was added. The counter arithmetic is
untouched (only when it is read changed), so counts after a push returns are exactly what they were;
`copyOut()`'s two-argument form behaves as before. The 19 pre-existing tests in the binary, including
`theWindowIsTheMostRecentFramesAndCountsWhatFellOut` (36 after a 100-frame push into a 64-frame
ring), `theWindowCarriesTheOverwriteCountItWasCopiedWith` and
`aRateTransitionKeepsTheCumulativeCounters`, pass unchanged in every run above.

**If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract
that shows it.** Not applicable - the verdict is FIXED, and both defects were reproduced
(`test-1-red-seam.log` in round 1, `test-1-red.log` / `test-4-red-reverted.log` in round 2).

## Other findings

- **The MIDI ring has round 1's pattern** (`include/RetroMidiRing.h:156-163`): `push()` stores the
  even sequence at `:158` and then does `m_overwritten.fetch_add(1)` at `:162`. No current caller
  pairs that counter with a copied window inside a handshake - the MIDI status and take reads
  (`src/core/ControlCommandsMidi.cpp:269`, `:484`) read it on its own - so it is latent. Proposed
  follow-up (separate unit): move the increment before the even store and add the matching seam and
  assertion in `tests/src/core/RetroMidiRingTest.cpp`.
- `tests/src/core/RetroAudioCaptureTest.cpp` is now 940 lines, well over the 500-line guideline. The
  file-length gate passes (no new item in my files: the file was already over the line), but a later
  unit should split the ring-level cases into their own registered test file.
- The worktree was clean at the start of round 2 (`git status --porcelain` empty); the two untracked
  `Testing/Temporary` files the round-1 review preserved are no longer present, so nothing was lost
  or committed from them.
