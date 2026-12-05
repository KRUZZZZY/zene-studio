FIXED

## Cluster new-p16-188 - a snapshot can wait forever after racing an in-flight MIDI event

Verdict: **REAL**, fixed at the cause in `include/RetroMidiRing.h`. A snapshot request that lands
while a `push()` is already under way is now either acknowledged by that push or waited out by
`writerIdle()`; it no longer needs a later MIDI event that may never arrive.

### Evidence that it was real (code as found, base `8e48d6bd35`)

- `include/RetroMidiRing.h:140-165` - `push()` read `m_snapshotPending` **once** at `:142`; when it
  was clear, the write path (`:150-164`) never touched `m_writerAck`.
- `include/RetroMidiRing.h:170-174` - `beginSnapshot()` bumped `m_snapshotEpoch` and set
  `m_snapshotPending`, nothing else.
- `include/RetroMidiRing.h:177-182` - `writerIdle()` was true only when
  `m_writerAck == m_snapshotEpoch`.
- Consequence: a request published between the `:142` load and the first slot write is never
  acknowledged, and `writerIdle()` stays false although the producer is idle and the ring is
  stable. The header's own comment (`:167-169`) and `docs/MIDI-RETRO-CAPTURE.md:302-315` state the
  contract a caller waits on; the audio sibling's production consumer does exactly that wait
  (`src/core/RetroAudioCapture.cpp:201-208`: `while (!ring.writerIdle() && timer.elapsed() <
  QuiesceTimeoutMs)`), where the same race costs a whole timeout and a refused window.
- Reproduced deterministically: `tests/src/core/RetroMidiRingTest.cpp:255-294` fails at `:286`
  (`'ring.writerIdle()' returned FALSE`) with the fix reverted - `test-5-red.log`, exit 8.

### The fix (3 hunks in `include/RetroMidiRing.h`)

1. `push()` (`:141-178`): publishes `m_pushInFlight = true` (seq_cst) **before** reading the request
   (`:148`), clears it (release) on both exits (`:154`, `:171`), and reads the request seq_cst
   (`:149`).
2. `beginSnapshot()` (`:184-196`): publishes the request (seq_cst, `:193`) and then records whether
   a push was already under way (`:194-195`, `m_pushInFlightAtRequest`).
3. `writerIdle()` (`:201-212`): true when the producer acknowledged this epoch (`:205`), **or** when
   the request found a push in flight and that push is over (`:210-211`). A push that begins after
   the request always observes the pending flag, drops and acknowledges, so the second way cannot
   be reached while a future writer could still write.
4. State: consumer-owned `m_pushInFlightAtRequest` joins the handshake line; producer-owned
   `m_pushInFlight` gets its own cache line (`:347-357`).

Why sequential consistency is required: the consumer does (publish request, read in-flight) and the
producer does (publish in-flight, read request). With acquire/release the two store-load pairs can
both miss each other (x86 reorders a store followed by a load), leaving the original stall. Both
pairs are seq_cst, so they are in one total order: a request that reads the flag clear is one the
producer's check is guaranteed to see, and the producer then acknowledges. **Local TSan does not run
on this box** - this is a design argument plus the deterministic interleaving test, not a TSan
result.

Realtime: `push()` runs on the MIDI input thread (`tests/rt-safety-scope.txt:114`). The change adds
one seq_cst store, one seq_cst load, one release store and one relaxed epoch load - no allocation,
no lock, no wait, no syscall, no logging. The static_assert at `:367-369` still refuses a target
that would serve any producer-path atomic with a lock, and the rt-safety sweep passes
(`gate-rtsafety.log`).

### The test seam

`include/RetroMidiRing.h:258-270` (public) and `:318-327` (private runner) - a `#ifdef LMMS_TESTING`
hook called by `push()` after its snapshot check answered "go" and before the first slot write. It
is compiled out of product builds (the pattern already in the tree: `include/RetroAudioCapture.h:142-153`).
The seam is the commit *before* the fix, so the reverse patch in step 4b leaves it in place and the
reverted tree still compiles the test; only the handshake hunks go away.

### Test matrix

| path | case | test | result |
|---|---|---|---|
| normal | push/push, order, wrap, capacity | existing `Full_Kee..., WrapArou..., CopyOut_IsClamped...` | pass (`test-4.log`) |
| normal | request, drop + ack, copy | existing `Snapshot_PausesTheProducerAndCountsWhatItDropped` | pass |
| normal | request with a continuously running producer | existing `Snapshot_ThenCopyIsTakenWithoutRefusalWhileTheProducerRuns` | pass |
| failure (the bug) | request races an already-started push, input goes quiet | **new** `SnapshotRacedByAnInFlightPush_ReportsTheWriterIdleWithoutALaterEvent` (`:255-294`) | fails before the fix (`:286`), passes after |
| failure (state) | the "push was in flight" record must not leak into the next request | **new** `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest` (`:299-327`) | fails before the fix (`:318`), passes after |
| exhaustion | copy retry budget, overwrite accounting, allocation probe | existing `ConcurrentSnapshot_...`, `ProducerPath_DoesNotAllocate`, `SnapshotPath_DoesNotAllocate` | pass |
| reconfiguration | repeated begin/end, snapshot while running | existing `ConcurrentSnapshot_...`, `SnapshotPath_DoesNotAllocate` | pass |
| MIDI-thread constraints | lock-free producer atomics, no allocation | existing `theProducerCountersAreLockFree`, `ProducerPath_DoesNotAllocate`; rt-safety sweep | pass |
| platform build | MSVC/Qt 5: no Qt types, no Qt-6-only API, C++20 `inline static` only | header compiles in this build; no new dependency | built (`build-2.log`, `build-3.log`) |

### Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-188.r1/logs`)

| # | command | exit | log |
|---|---|---|---|
| 1 | `cmake --build build --target RetroMidiRingTest -j4` (seam + test, no fix) | 0 | `build-1.log` |
| 2 | `ctest -R "RetroMidiRingTest" --output-on-failure` (from `build/tests`) | failed: `0% tests passed, 1 tests failed out of 1`, both new tests `FAIL!` at `:286`/`:318` | `test-1.log` |
| 3 | `cmake --build build --target RetroMidiRingTest -j4` (with the fix) | 0 | `build-2.log` |
| 4 | `ctest -R "RetroMidiRingTest" --output-on-failure` | 0 | `test-2.log` |
| 5 | `cmake --build build --target zene MidiRetroCaptureTest RetroMidiCaptureCommandsTest RetroAudioCaptureTest MidiClockTest MidiAlsaRawShutdownTest RecordingPassTest -j4` | 0 | `build-3.log` |
| 6 | `ctest -R "RetroMidiRingTest\|MidiRetroCaptureTest\|RetroMidiCaptureCommandsTest\|RetroAudioCaptureTest\|MidiClockTest\|MidiAlsaRawShutdownTest\|RecordingPassTest" --output-on-failure` | 0 (7/7 passed) | `test-4.log` |
| 7 | `git diff -- include/RetroMidiRing.h > .../fix.patch` | 0; sha256 `0f44351c1e5971e04610ec10f27955b80b97b12eb77a8bef8d9a31a4b499971d` | `fix.patch` |
| 8 | `git apply -R .../fix.patch` | 0 | - |
| 9 | `cmake --build build --target RetroMidiRingTest -j4` (fix reverted) | 0 | `build-4-red.log` |
| 10 | `ctest -R "RetroMidiRingTest" --output-on-failure` (fix reverted) | **8** - `SnapshotRacedBy...` at `:286`, `SnapshotRacedRecord_...` at `:318`, `'ring.writerIdle()' returned FALSE` | `test-5-red.log` |
| 11 | `git apply .../fix.patch` | 0 (the patch round-trips byte-identically: `cmp` exit 0 against a fresh `git diff`) | - |
| 12 | `cmake --build build --target RetroMidiRingTest -j4` (restored) | 0 | `build-5-green.log` |
| 13 | `ctest -R "RetroMidiRingTest" --output-on-failure` (restored) | 0 | `test-6-green.log` |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`, 8 rows) | `gates.log` |
| 15 | `python3 tests/rt-safety-sweep.py` | 0 (`PASS: every hit ... allowlisted`) | `gate-rtsafety.log` |
| 16 | `cmake --build build --target zene -j4` (final relink after the 4b cycle) | 0 | `build-6-zene.log` |

`test-3.log` (exit 8) is the first family run, before the family test binaries existed in this
build tree: six tests reported `Not Run` / `Unable to find executable`. That is a missing-binary
artifact, not a regression; step 5 built them and step 6 passed 7/7.

### Gates (`feature_check.py`, exit 0)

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

`include/RetroMidiRing.h` was already registered in `tests/fork-sources.txt:1409` and
`tests/upstream-modifications.txt:99`; no registration file changed because no file was added.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R fix.patch` exit 0, rebuild exit 0 (`build-4-red.log`), `ctest` **exit 8**
  with both new tests failing on `'ring.writerIdle()' returned FALSE` (`test-5-red.log`). Restored:
  `git apply fix.patch` exit 0, rebuild exit 0 (`build-5-green.log`), `ctest` **exit 0**
  (`test-6-green.log`). The test file is byte-identical in both runs (only the header hunks move).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The interleaving is *driven*
  on one thread: the `LMMS_TESTING` pre-write seam (`include/RetroMidiRing.h:258-270`) calls
  `beginSnapshot()` from inside `push()`, exactly between the producer's check and its first slot
  write. No second thread, no sleep, no deadline, no `QTRY_*`.
- **The fix is at the cause and complete: every caller and sibling checked.**
  - Callers of the changed functions: `src/` has no caller of `beginSnapshot()`, `writerIdle()` or
    `endSnapshot()` (fff grep over `src/ include/`); the consumer API is exercised by
    `tests/src/core/RetroMidiRingTest.cpp` and `tests/src/core/MidiRetroCaptureTest.cpp:242-253`.
    Both were re-run and pass (`test-4.log`). `copyOut()` is unchanged and still sequence-guarded.
  - Sibling: `include/RetroAudioRing.h:151-176` carries the identical `push()`/`beginSnapshot()`/
    `writerIdle()` handshake, and its consumer `src/core/RetroAudioCapture.cpp:201-208` waits on it.
    It has the same stall; it is **not** changed here - out of this finding's file and scope, and a
    correct fix there needs its own deterministic pre-write seam (the audio ring has none) and
    changes `takeWindow()`'s `quiesced` flag in that race, whose no-acknowledgement timeout path is
    asserted by `tests/src/core/RetroAudioCaptureTest.cpp:566-573`. Reported under Other findings as
    its own defect rather than half-fixed. `RetroAudioCaptureTest` still passes unchanged
    (`test-4.log`).
  - The docs sentence that stated the old handshake (`docs/MIDI-RETRO-CAPTURE.md` section 3.5) is
    updated to the shipped one so the design record and the code agree.
- **No collateral damage.** The ring holds no project state: it is runtime capture state
  (`include/RetroMidiCapture.h:44-52`), the diff touches no save/load path, no command, no undo
  transaction, and no limit or validation was added, so no other caller can be newly rejected.
  Behaviour outside the raced request is unchanged: a push that sees the request still drops and
  acknowledges exactly as before; a request published with the producer idle still waits for the
  acknowledgement (existing `Snapshot_PausesTheProducerAndCountsWhatItDropped` and the new
  `SnapshotRacedRecord_DoesNotLeakIntoTheNextRequest` pin this); a push that races a request still
  keeps its event (`:290`). `RetroAudioCaptureTest`, `MidiRetroCaptureTest`,
  `RetroMidiCaptureCommandsTest`, `MidiClockTest`, `MidiAlsaRawShutdownTest` and `RecordingPassTest`
  all pass (`test-4.log`).
- **Realtime.** `RetroMidiRing::push` is the MIDI-thread writer declared at
  `tests/rt-safety-scope.txt:114`. The added work is atomics only; the rt-safety sweep reports
  `PASS` with no new hit (`gate-rtsafety.log`), the allocation probe test passes, and the
  lock-free static_assert still gates the build. Nothing new runs on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE evidence (ASK, not applicable to this verdict).** The verdict is
  FIXED: the defect was present on this branch and is shown by the code as found
  (`include/RetroMidiRing.h:140-182` before the change) and by the intended contract
  (`docs/MIDI-RETRO-CAPTURE.md:302-315`, `include/RetroMidiRing.h:167-169`), and the regression
  test fails with the fix reverted (`test-5-red.log`).
- **Undo and commands.** No control command, transaction or undo step was added or changed
  (`git diff --stat`: docs, header, test only).

## Other findings

- `include/RetroAudioRing.h:151-176` (`push()`, `beginSnapshot()`, `writerIdle()`) has the same
  race with a live production consumer, `src/core/RetroAudioCapture.cpp:201-208`: a period that
  read `snapshotInFlight()` as false just before `beginSnapshot()`, followed by a stopped engine,
  spends the whole `QuiesceTimeoutMs` in the quiesce spin and can return `quiesced == false`. It
  deserves its own cluster with its own seam; deliberately not changed here (see Self-check).
- `docs/MIDI-RETRO-CAPTURE.md` section 3.5 previously described `m_writerIdle = true` and a
  one-relaxed-load writer, which the header had not implemented that way; corrected as part of this
  fix.
- No other problems were observed in the files this job touched.
