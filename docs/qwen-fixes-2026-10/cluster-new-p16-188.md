FIXED

## Cluster new-p16-188 - a snapshot can wait forever after racing an in-flight MIDI event

Verdict: **REAL**, fixed at the cause in `include/RetroMidiRing.h`. Rounds 1-3 each moved the
"push is over" evidence and each left one window just behind it (round 1: sampled the in-flight flag
after publishing; round 2: `m_sequence`, which a push whose write is already published cannot move;
round 3: `m_pushesFinished` incremented **before** the in-flight clear, so a request sampled between
the increment and the clear sampled the final value, the flag then cleared, and nothing ever moved).

### Root cause and round-4 fix

Whatever evidence a push leaves of its own completion must be written strictly **after** the last
store a request's sample can race with. The in-flight clear is that store (the sample is taken
before publishing, `writerIdle()` reads the flag after). So the counter now comes after the clear:

- `push()` write path (`include/RetroMidiRing.h:176-189`): `m_pushInFlight.store(false)` (`:176`),
  test seam `runPushEndTestHook()` (`:178`), then `m_pushesFinished.fetch_add(1, release)` (`:189`).
- `push()` drop path (`:153-156`): ack store, in-flight clear, then the increment (`:156`).
- `beginSnapshot()` (`:215`) and `writerIdle()` (`:231-243`) are unchanged in logic: the sample is
  taken before the seq_cst publish; `writerIdle()` is true on ack, false while in flight, otherwise
  true iff the counter moved since the sample.

Every position of a push that read the old pending flag, against a sample taken at that moment:

| push is at the sample | counter sample | outcome |
|---|---|---|
| before its write (pre-write window) | N | writes, clears, counts: N+1 - idle |
| in its tail (write published, flag set) | N | clears, counts: N+1 - idle (round-3 test) |
| flag cleared, increment pending | N | counts: N+1 - idle (new round-4 test) |
| fully done | N+1 | no push raced; waits for ack, as the idle-ring tests require |
| not started | N | next push sees the request and acknowledges |

Safety does not rest on the counter: `writerIdle()` still reports false while the seq_cst in-flight
flag is set, and a push starting after the publish sees the request. The only new waiting case is a
`writerIdle()` that reads the counter in the single-instruction gap between the clear and the
increment: it answers false until the running producer executes that increment - a bounded wait for
a live push, never a wait for a later event. Cost: the same one release `fetch_add` per push as
round 3 (single producer, lock-free `uint64_t`, covered by the existing lock-free `static_assert`);
no lock, allocation or syscall.

### Regression test

`tests/src/core/RetroMidiRingTest.cpp:449` -
`SnapshotRacedByAPushAfterItsInFlightClear_BecomesIdleWithoutALaterEvent`. New `LMMS_TESTING` seam
`setPushEndTestHook` (`include/RetroMidiRing.h:333`) runs inside the write path right after the
in-flight clear. The test calls `beginSnapshot()` from it, lets the push return, and asserts
`writerIdle()` is true with no further push; `copyOut()` returns the 5-event window with the raced
event last and no refused copy; a later `push()` is dropped (`pausedDropCount() == 1`) and
`writerIdle()` stays true. Single thread, no clock or sleep. The seam and test were committed first
(`d25fdbde89`), so with the product change reversed the test still builds and fails on its
behaviour assertion. The earlier tests are kept and stay green:
`SnapshotRacedByAnInFlightPush_...`, `SnapshotRacedByAPushThatFinishesWhileTheRequestIsPublished`,
`SnapshotRacedByAPushInItsTail_...`, `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest`.

### Test matrix

| path | case | test | result |
|---|---|---|---|
| normal | push/copy/order/wrap/capacity, snapshot with running producer | existing family | pass |
| failure | request before the write, in the pre-write window | `SnapshotRacedByAnInFlightPush_...`, `...FinishesWhileTheRequestIsPublished` | pass |
| failure | request in the push's tail (before the clear) | `SnapshotRacedByAPushInItsTail_...` | pass |
| failure (round 4) | request right after the in-flight clear | **new** `SnapshotRacedByAPushAfterItsInFlightClear_...` | fails without fix, passes with |
| state | sample must not leak into the next request; idle ring still waits for ack | `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest`, `Snapshot_PausesTheProducer...` | pass |
| exhaustion/reconfig | retry budget, repeated begin/end | `ConcurrentSnapshot_...` | pass |
| MIDI thread | lock-free atomics, no allocation | `theProducerCountersAreLockFree`, `ProducerPath_DoesNotAllocate` | pass |
| platform | C++20 only, no Qt types in the header | family build | built |

### Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-188.r4/logs`)

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target RetroMidiRingTest -j4` (seam + test, round-3 handshake) | 0 | `build-r4-red.log` |
| 2 | `ctest -R RetroMidiRingTest --output-on-failure` | **8**: `'ring.writerIdle()' returned FALSE` at `RetroMidiRingTest.cpp:470`; 21 passed, 1 failed | `test-r4-red.log` |
| 3 | `cmake --build build --target RetroMidiRingTest -j4` (fix) | 0 | `build-r4-green.log` |
| 4 | `ctest -R RetroMidiRingTest --output-on-failure` | 0 | `test-r4-green.log` |
| 5 | `git diff -- include/RetroMidiRing.h > .../fix.patch` (sha256 `c9b4f1ab86ed3a6381c5a4724da472527739527f4d2dd4a874b003da8f184311`) | 0 | `fix.patch` |
| 6 | `git apply -R .../fix.patch`, rebuild `RetroMidiRingTest`, `ctest -R RetroMidiRingTest --output-on-failure` | build 0; ctest **8**: same failure at `:470`, 21 passed, 1 failed | `build-r4-red2.log`, `test-r4-red2.log` |
| 7 | `git apply .../fix.patch` (re-diff sha256 identical), rebuild, `ctest -R RetroMidiRingTest` | 0 / 0 | `build-r4-restored.log`, `test-r4-restored.log` |
| 8 | build `zene` + 6 sibling targets; `ctest -R "RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroAudioCaptureTest\|MidiClockTest\|MidiAlsaRawShutdownTest\|RecordingPassTest"` | 0 / 0 (7/7) | `build-r4-family.log`, `test-r4-family.log` |
| 9 | `feature_check.py <worktree>`: first run failed `check-namespace` (exit 1) on the unlabelled `#endif` of the test-hook storage; after labelling it `// LMMS_TESTING` (comment-only) | 0, `RESULT: PASS` | `gates.log` |
| 10 | final rebuild of the row-8 targets + same ctest on the committed tree (after the comment-only label) | 0 / 0 (7/7) | `build-r4-final.log`, `test-r4-final.log` |

Gates (last run): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures PASS; complexity and file-length "no new item"; `RESULT: PASS`.
`include/RetroMidiRing.h` was already registered; no file was added. `docs/MIDI-RETRO-CAPTURE.md`
section 3.5 now describes the count-after-clear order.

## Self-check

- **Test fails with the product change reverted, passes with it.** Row 6: reverted header, build 0,
  ctest exit 8 at `RetroMidiRingTest.cpp:470`; row 7: restored, exit 0. Row 2 shows the same failure
  on the committed baseline before the fix existed.
- **Deterministic.** Single thread; the request is published from an `LMMS_TESTING` seam inside
  `push()` (`setPushEndTestHook`); no clock, sleep or race.
- **Fix at the cause, siblings checked.** The cause is the ordering of completion evidence against
  the in-flight clear; both exits of `push()` were reordered consistently (`:153-156`, `:176-189`).
  Consumers of the API are the ring tests and `MidiRetroCaptureTest.cpp` (`src/` has none); all pass
  (row 8). Sibling `include/RetroAudioRing.h` carries the same handshake pattern; not changed (see
  Other findings).
- **No collateral damage.** Runtime capture state only; no save/load, command, undo or validation
  change. A push that sees the request still drops and acknowledges; an idle ring (no push racing)
  still waits for the ack (existing assertions pass); a raced push keeps its event.
- **Realtime.** `push()` still has exactly one added release `fetch_add` versus the original; no lock,
  allocation, syscall or log; lock-free `static_assert` still compiles. TSan does not run on this box:
  the ordering argument above is by design reasoning only.
- **Undo/commands.** None added or changed.
- **ALREADY-FIXED/FALSE-POSITIVE.** Not applicable; verdict FIXED, shown by the red runs (rows 2, 6).

## Other findings

- `include/RetroAudioRing.h` `beginSnapshot()`/`writerIdle()` carry the same handshake pattern with a
  live consumer (`src/core/RetroAudioCapture.cpp` quiesce spin); it deserves its own cluster and
  seam. Not changed here.
- An untracked `Testing/` directory existed before this work and was left untouched.

Delegation: Haiku ran the red build/test, the green / revert / restore / family sequence and the final
rebuild-and-test; I read its logs and diffs and made all code, doc and commit decisions.
