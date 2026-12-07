FIXED

## Cluster new-p16-188 - a snapshot can wait forever after racing an in-flight MIDI event

Verdict: **REAL**, fixed at the cause in `include/RetroMidiRing.h`. Round 1 sampled the in-flight
flag after publishing; round 2 sampled `m_sequence` before publishing. The round-3 review (and the
diagnostic checkpoint) name the window round 2 still lost: a push whose write is **already published**
(`m_sequence` even again) but that has not yet cleared `m_pushInFlight` when the request is
published. The request samples an even `m_sequence`, the push then finishes without moving it, and
`writerIdle()` (in-flight clear, sequence equal to the sample, no ack) stays false until an event that
may never arrive.

### The fix (`include/RetroMidiRing.h`)

The "push finished" evidence is no longer `m_sequence` but a producer-owned completion counter,
`m_pushesFinished` (`:423`, `atomic<uint64_t>`, on the producer's `m_pushInFlight` cache line):

1. `push()` increments it (release) as its LAST step on both exits: on the drop path after the ack
   store and before the in-flight clear (`:156`), and on the write path after `m_sequence.store` and
   before `m_pushInFlight.store(false)` (`:177`).
2. `beginSnapshot()` stores `m_finishedAtRequest = m_pushesFinished.load(acquire)` (`:205`) BEFORE the
   seq_cst publish of `m_snapshotPending` (replaces `m_sequenceAtRequest`, `:416`).
3. `writerIdle()` (`:221-233`): pending (acquire); true if ack == epoch; false while
   `m_pushInFlight` (seq_cst); otherwise true iff `m_pushesFinished != m_finishedAtRequest`.

Why it closes every ordering: a push still running at the sample (anywhere, including its tail)
has not incremented the counter, so it must move it when it ends; a push that fits between the sample
and the publish moves it too; a push that starts after the publish sees the request and acknowledges.
A push that finished before the sample is over and harmless. An idle ring with no push since the
sample still waits for an ack, so the existing `!writerIdle()` assertions hold. The in-flight check
before the counter test is unchanged, so a push that is running is never reported idle (its counter
increment comes after the sample, but `writerIdle()` waits for the in-flight clear first).
Cost: one release `fetch_add` per push (single producer, uncontended); no lock, allocation or syscall.
`:177` is the only write-path addition.

### Regression test (the exact ordering named)

`tests/src/core/RetroMidiRingTest.cpp:409-443` - `SnapshotRacedByAPushInItsTail_BecomesIdleWithoutALaterEvent`.
A new `LMMS_TESTING` seam, `setPushTailTestHook` (`include/RetroMidiRing.h:312`, run at `:175`), fires
inside `push()` after `m_sequence.store(sequence + 2)` and before the in-flight clear. The test calls
`beginSnapshot()` from it, lets the push finish, then asserts: `writerIdle()` is true with no further
push; `copyOut()` returns the full 5-event window (raced event last, no refused copy); a later
`push()` is dropped (`pausedDropCount() == 1`) and acknowledged. Single-threaded, no clock or sleep.
The two earlier race tests (`SnapshotRacedByAnInFlightPush_...`, `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished`)
and `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest` are kept and stay green.
The seam and test were committed first (`a709889a29`) so that with the product change reversed
the test still builds and fails on its behaviour assertion.

### Test matrix

| path | case | test | result |
|---|---|---|---|
| normal | push/copy/order/wrap/capacity, request with running producer | existing family | pass |
| failure (finding) | request inside a push before it writes, then quiet | `SnapshotRacedByAnInFlightPush_...` | pass |
| failure (round 2) | push finishes inside the publication window | `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished` | pass |
| failure (round 3) | request published in the push's tail, then quiet | **new** `SnapshotRacedByAPushInItsTail_...` | fails without fix, passes with |
| state | sample must not leak into the next request | `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest` | pass |
| exhaustion/reconfig | retry budget, repeated begin/end | existing `ConcurrentSnapshot_...` | pass |
| MIDI thread | lock-free atomics, no allocation | `theProducerCountersAreLockFree`, `ProducerPath_DoesNotAllocate` | pass |
| platform | C++20 only, no Qt types in header | header compiles in the family build | built |

### Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-188.r3/logs`)

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target RetroMidiRingTest -j4` (seam + test, round-2 handshake) | 0 | `build-r3-red.log` |
| 2 | `ctest -R RetroMidiRing --output-on-failure` | **8**: `'ring.writerIdle()' returned FALSE` at `RetroMidiRingTest.cpp:430` | `test-r3-red.log` |
| 3 | `cmake --build build --target RetroMidiRingTest -j4` (fix) | 0 | `build-r3-green.log` |
| 4 | `ctest -R RetroMidiRingTest --output-on-failure` | 0 | `test-r3-green.log` |
| 5 | `git diff -- include/RetroMidiRing.h > .../fix.patch` (sha256 `31d2026ae70eccc8e2d50b05927af3ea83f95a15fc2d6620bb62a3b8632a5940`) | 0 | `fix.patch` |
| 6 | `git apply -R .../fix.patch` | 0 | - |
| 7 | rebuild `RetroMidiRingTest`, then `ctest -R RetroMidiRingTest --output-on-failure` (fix reverted) | build 0; ctest **8**, 1 failed (`:430`), 20 passed | `build-r3-red2.log`, `test-r3-red2.log` |
| 8 | `git apply .../fix.patch` (re-diff sha256 identical) | 0 | - |
| 9 | rebuild + `ctest -R RetroMidiRingTest` (restored) | 0 / 0 | `build-r3-restored.log`, `test-r3-restored.log` |
| 10 | build `zene` + 6 sibling targets, `ctest -R "RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroAudioCaptureTest\|MidiClockTest\|MidiAlsaRawShutdownTest\|RecordingPassTest"` | 0 / 0 (7/7) | `build-r3-family.log`, `test-r3-family.log` |
| 11 | `feature_check.py <worktree>` (after labelling the new `#endif // LMMS_TESTING`, which the first run failed with check-namespace exit 1) | 0, `RESULT: PASS` | `gates.log` |
| 12 | final rebuild of the same targets + ctest on the committed tree (comment-only delta after #10) | build finished all targets; ctest 100% passed, 7/7 (exit code reported by the delegate: see its report in this session) | `build-r3-final.log`, `test-r3-final.log` |

Gates table (last run):

```
PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
PASS  no-tautology / doc-figures / complexity (no new item) / file-length (no new item)
RESULT: PASS
```

`include/RetroMidiRing.h` was already registered in `tests/fork-sources.txt` and
`tests/upstream-modifications.txt`; no file was added. `docs/MIDI-RETRO-CAPTURE.md` section 3.5 was
updated to the counter handshake.

## Self-check

- **Test fails with the product change reversed and passes with it.** Row 7: ctest exit 8 at
  `RetroMidiRingTest.cpp:430` with only the product header reverted (seam and test kept, so the build
  succeeds, exit 0); rows 8-9: restored, exit 0. Row 2 shows the same failure on the committed
  baseline before the fix existed.
- **Deterministic.** Single thread; the request is published from a seam inside `push()`; no clock,
  sleep, or race.
- **Fix at the cause, siblings checked.** The cause is that completion was inferred from the write
  sequence, which a push that has already published its write cannot move. Consumers of the API:
  only the ring tests and `MidiRetroCaptureTest.cpp` (`src/` has none); all pass (row 10).
  The drop path also counts, so both exits of `push()` are covered. Sibling
  `include/RetroAudioRing.h` carries the same handshake pattern; not touched (see Other findings).
- **No collateral damage.** Runtime capture state only; no save/load, command, undo or validation
  change. A push that sees the request still drops and acknowledges; an idle ring still waits for the ack.
- **Realtime.** `push()` gains one release `fetch_add` on a lock-free `uint64_t` (the
  `static_assert` on lock-free producer atomics still holds and the build passes); no lock,
  allocation, syscall or log. `ProducerPath_DoesNotAllocate` passes. TSan does not run on this box:
  the ordering argument above is by design reasoning only.
- **Undo/commands.** None added or changed.
- **ALREADY-FIXED/FALSE-POSITIVE.** Not applicable; the verdict is FIXED, shown by the red run (row 2/7).

## Other findings

- `include/RetroAudioRing.h` `beginSnapshot()`/`writerIdle()` carry the same handshake pattern, with a
  live consumer (`src/core/RetroAudioCapture.cpp`, quiesce spin). It deserves its own cluster and
  seam; deliberately not changed here.

Delegation: Haiku ran the red build/test, the green/revert/restore/family sequence and the final
rebuild-and-test; I read its logs and diffs and made all code, doc and commit decisions.
