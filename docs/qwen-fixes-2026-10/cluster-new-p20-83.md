FIXED

# cluster new-p20-83 — Tick-zero stream points can arrive a period late

## Finding

`src/core/MpeExpressionStreamPlayback.cpp:294-295` (pre-fix) built the period's
window in TICKS:

```
const tick_t startTick = mpeStreamTick( startFrame );
const tick_t endTick = mpeStreamTick( startFrame + framesThisPeriod );
```

and `mpeStreamTick()` truncates (`:134`, pre-fix `:122`):
`static_cast<tick_t>( frameWithinNote / framesPerTick )`.

## Decision: REAL

- Both bounds are the same tick whenever `framesPerTick > framesThisPeriod`, so
  the half-open window `[startTick, endTick)` is empty and the scheduling loop
  (`:275-294` post-fix) sends nothing that period. A point at tick 0 is
  therefore absent from the note's FIRST period.
- Measured this session at 44.1 kHz / 192 ticks-per-bar / 10 bpm
  (`framesPerTick = 5512.5`, period 256 frames): the tick-zero point reached
  the instrument only when a later period's truncated end tick moved past 0.
  `test-8-red-final.log` shows the state the finding describes - value 0, count
  0 for all three axes after the note's first period.
- A note shorter than one tick (1024 frames here) ends before that, so the same
  window sends nothing for the whole note. In the RED log the slot stops at the
  first-phase assertion, so that phase did not run there; its premise is the
  same empty window, measured in `test-8-red-final.log` for the first period.
- The finding's own line (`:235` historically) is the loop's boundary test; the
  cause is the tick window at `:294-295`, not the loop body.

## Fix (at the cause, smallest change)

A point is assigned to a period by the FRAME its tick rounds to, and by the
period's own frame bounds `[startFrame, startFrame + framesThisPeriod)` - the
same frame `mpeStreamPointOffset()` sends it at:

- `src/core/MpeExpressionStreamPlayback.cpp:106-114` - new
  `mpeStreamPointFrame( tick, framesPerTick )`: the single definition of the
  tick-to-frame mapping (`std::llround`, 64-bit).
- `src/core/MpeExpressionStreamPlayback.cpp:213-233` - `mpeStreamPointOffset()`
  uses that helper (same signature, same math, existing 64-bit regression in
  `MpeNoteStorageTest::streamPointOffsetsStay64BitPast2ToThe31Frames` still passes).
- `src/core/MpeExpressionStreamPlayback.cpp:238-295` -
  `scheduleMpeStreamAxis()` no longer takes an `endTick`: it breaks when the
  point's frame reaches the window's end, skips a point whose frame belongs to
  an earlier period, and sends the rest at `mpeStreamPointOffset()`'s offset
  (no second copy of the arithmetic).
- `src/core/MpeExpressionStreamPlayback.cpp:321-332` - the caller computes only
  the seek bound (`mpeStreamTick( startFrame )`) and passes the frame window.
- `include/NotePlayHandle.h:434-440` - declaration follows (the `endTick`
  parameter is gone). Header and definition changed together; `zene` and the
  test targets that include it were rebuilt (`build-7-*`, `build-8-*`).

Why the window is exact: a point is placed by comparing its own frame with the
same bounds the offset is derived from, so the windows partition every point's
frame - no double send, no loss, independent of rounding. The seek bound stays
`std::lower_bound` on the truncated tick of `startFrame`, which is at or before
the first point the window contains, so it never skips one and the
`new-p20-84` no-history-walk property is kept (measured below: 311 examined
points over 97 periods against the 512 budget).

## Callers and siblings checked

- `scheduleMpeStreamAxis()` has exactly one caller, `scheduleMpeExpressionStream()`
  (three axis call sites, `:327-332`), all updated.
- `mpeStreamTick()` is kept: it is the seek bound here, and the tick a frame
  sits at for the axis VALUE lookups `effectiveMpePitchCents/Pressure/Timbre`
  (`:140-` and `MpeExpressionStream::valueAt`). Those answer "the value
  effective at this tick", a different contract, and are unchanged.
- Other readers of a stream: `MpeExpressionStream::valueAt()` (upper_bound) and
  the snapshot/capture paths - untouched.
- No serialization, project-loading or command-surface change; no new control
  command, no undo step.
- Realtime: the loop adds integer/double comparisons and one `llround`; no
  allocation, no lock, no I/O, no Qt logging. The new helper is DECLARED in the
  audio-path scope (`tests/rt-safety-scope.txt`, the line after
  `NotePlayHandle::scheduleMpeStreamAxis`, which still resolves: `--list-scope`
  prints it `ok`), so the sweep measures it rather than leaving it outside
  scope. `python3 tests/rt-safety-sweep.py --check` passes
  (`rt-safety-sweep-2.log`, EXIT=0).

## Regression test

`tests/src/core/MpePlaybackTest.cpp:745-881`
`tickZeroStreamPointArrivesInTheFirstPeriod()`, deterministic (no clock, no
sleep): it sets the tempo to `MinTempo` (10 bpm, the engine's own floor,
`include/Song.h:78`), asserts the premise (`framesPerTick > 2 * period`), and
drives real `NotePlayHandle::play()` periods through the in-tree MPE consumer
fixture, reading its probe (value, frame offset, event count).

- phase 1 - a tick-zero pitch/pressure/timbre point must reach the instrument
  in the note's FIRST period at offset 0, exactly once;
- phase 2 - with points at tick 0 and tick 1, the tick-1 point must arrive in
  the period that contains `llround(1 * framesPerTick)` (period 21, offset 137
  here) and only there (count 1 before it, 2 after);
- phase 3 - a note shorter than one tick (1024 frames) must still send its
  tick-zero point once.

## Proof the test catches the bug (exact commands, EXIT codes as seen)

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-83.r1/logs`
(written from the worktree root unless a command says otherwise).

```
cmake --build build --target MpePlaybackTest -j4 > $LOGS/build-1-baseline.log 2>&1
# EXIT=0 (baseline: the target builds)
cd build/tests && ctest -R MpePlaybackTest --output-on-failure > $LOGS/test-1-baseline.log 2>&1
# EXIT=0

# RED: test added, product unchanged
cmake --build build --target MpePlaybackTest -j4 > $LOGS/build-2-red.log 2>&1
# EXIT=0
cd build/tests && ctest -R MpePlaybackTest --output-on-failure > $LOGS/test-2-red.log 2>&1
# EXIT=8  FAIL! ... (the tick-zero pitch point did not reach the instrument in the note's
#         first period at frame 0, exactly once: value=0 (wanted 1200) offset=0 count=0)

# GREEN: the fix
cmake --build build --target zene MpePlaybackTest -j4 > $LOGS/build-3-green.log 2>&1
# EXIT=0
cd build/tests && ctest -R MpePlaybackTest --output-on-failure > $LOGS/test-3-green.log 2>&1
# EXIT=0
cd build/tests && ./MpePlaybackTest tickZeroStreamPointArrivesInTheFirstPeriod > $LOGS/test-3b-green-slot.log 2>&1
# EXIT=0
#   MPE_EVIDENCE new-p20-83 first period fpt=5512.500 period=256: pitch=1200@0/1
#   MPE_EVIDENCE new-p20-83 first period fpt=5512.500 period=256: pressure=64@0/1
#   MPE_EVIDENCE new-p20-83 first period fpt=5512.500 period=256: timbre=32@0/1
#   MPE_EVIDENCE new-p20-83 boundary before: tick 1 frame=5513 period=21 offset=137; pressure=64@0 count=1
#   MPE_EVIDENCE new-p20-83 boundary after: pressure=100@137 count=2
#   MPE_EVIDENCE new-p20-83 short note 1024 frames: pressure=90@0 count=1
cd build/tests && ./MpePlaybackTest > $LOGS/test-3c-green-full.log 2>&1
# EXIT=0   (MPE_EVIDENCE stream scan periods=97 points=256 examined=311 budget=512)
```

Step 4b, the round trip, against the FINAL product code (patch regenerated
after the last comment edit):

```
git diff -- include/NotePlayHandle.h src/core/MpeExpressionStreamPlayback.cpp > $LOGS/fix.patch
# EXIT=0   (173 lines)
git apply -R $LOGS/fix.patch
# EXIT=0
cmake --build build --target zene MpePlaybackTest -j4 > $LOGS/build-7-red-final.log 2>&1
# EXIT=0
cd build/tests && ctest -R MpePlaybackTest --output-on-failure > $LOGS/test-8-red-final.log 2>&1
# EXIT=8  FAIL! ... value=0 (wanted 1200) offset=0 count=0
git apply $LOGS/fix.patch
# EXIT=0
cmake --build build --target zene MpePlaybackTest -j4 > $LOGS/build-8-green-final.log 2>&1
# EXIT=0
cd build/tests && ctest -R MpePlaybackTest --output-on-failure > $LOGS/test-9-green-final.log 2>&1
# EXIT=0  100% tests passed out of 1
```

The same round trip was run once before that comment edit and showed the same
verdicts (`test-5-red-revert.log` EXIT=8, `test-6-green-restored.log` EXIT=0).

## Affected family

```
cmake --build build --target MpeExpressionTest MpeInputPathTest MpeNoteStorageTest \
  MpeStreamSnapshotTest MpeSynthExpressionTest MpeInputActionTest -j4 > $LOGS/build-4-family.log 2>&1
# EXIT=0
cd build/tests && ctest -R "Mpe" --output-on-failure > $LOGS/test-10-family-final.log 2>&1
# EXIT=0  100% tests passed out of 7
```

A previous run of the same command (`test-4-family.log`, `test-7-family-restored.log`)
also passed 7/7. `NotePlayHandle.h` is included by many targets; `zene` and the
seven MPE targets above were rebuilt, the rest of the tree is unaffected (the
only declaration removed, `endTick`, had no other caller - `multi_grep` over the
tree found the parameter only in this file's declaration and definition).

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >> $LOGS/feature-check-3.log 2>&1
# EXIT=0
```

```
feature-check kads-new-p20-83 (base 3436a808b, 7 changed files; logs in .../build/feature-check)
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

(An earlier run of the same command, before this report and the two doc
edits existed, printed the same table for 4 changed files:
`feature-check-2.log`, EXIT=0.)

```
python3 tests/rt-safety-sweep.py --check > $LOGS/rt-safety-sweep-2.log 2>&1
# EXIT=0   PASS: every hit on a declared audio-thread path is allowlisted
python3 tests/rt-safety-sweep.py --list-scope
# src/core/MpeExpressionStreamPlayback.cpp  NotePlayHandle::scheduleMpeStreamAxis  ok
# src/core/MpeExpressionStreamPlayback.cpp  mpeStreamPointFrame                     ok
```

(An earlier run before the scope line was added: `rt-safety-sweep.log`, EXIT=0.)

Registration: no new file. `src/core/MpeExpressionStreamPlayback.cpp` was
already in `tests/fork-sources.txt` (`:2149`); `include/NotePlayHandle.h` was
already in `tests/upstream-modifications.txt` and gained one line for this
cluster's change to it (`:6157`); `tests/rt-safety-scope.txt` gained the
`mpeStreamPointFrame` path line described above.

## Other findings

- `mpeStreamTick()` truncates where the scheduler now rounds, so the axis VALUE
  lookups (`effectiveMpePitchCents/Pressure/Timbre`) can lead the scheduled bend
  by less than one tick. Pre-existing, consistent with Q050-016's "a streamed
  pitch curve retunes the built-in synthesisers from the next period's update"
  contract, and untouched here.
- `docs/050-features/Q050-016.md:34-35` described playback as emitting "the
  points whose tick falls in the current period". Updated in this commit to say
  the frame the tick rounds to, because that is now the contract.

## Self-check

**The regression test fails with the product change reverted and passes with it
(exit codes).** `test-8-red-final.log`: `git apply -R $LOGS/fix.patch`
(EXIT=0), rebuild `build-7-red-final.log` (EXIT=0), `ctest -R MpePlaybackTest`
→ **EXIT=8**, `Totals: 12 passed, 1 failed`, the failure naming
`tickZeroStreamPointArrivesInTheFirstPeriod` and
`value=0 (wanted 1200) offset=0 count=0`. Then `git apply $LOGS/fix.patch`
(EXIT=0), rebuild `build-8-green-final.log` (EXIT=0), `ctest -R MpePlaybackTest`
→ **EXIT=0**, `100% tests passed out of 1` (`test-9-green-final.log`). The
first RED run, before the fix existed, is `test-2-red.log` (EXIT=8).

**Deterministic: no wall-clock timing, sleeps or races.** The test injects its
own tempo and play position: it sets `Engine::getSong()->tempoModel()` to
`MinTempo` and calls `Engine::updateFramesPerTick()`, asserts the premise
(`framesPerTick > 2 * m_frames`), then renders explicit `NotePlayHandle::play()`
periods itself - no audio device, no thread, no timer (`Engine::audioEngine()->
audioDev()->stopProcessing()` in `initTestCase`). Every expected frame is
computed from `std::llround( framesPerTick )` and the period size in the test;
every observation comes from the fixture's probe (`value`, `lastOffset`,
`eventCount`), which is plain per-channel arrays written by
`handleMidiEvent`. No sleeps, no `QTest::qWait`, no wall-clock read.

**The fix is at the cause and complete.** Cause: the period window was built
from truncated ticks (`src/core/MpeExpressionStreamPlayback.cpp:294-295`
pre-fix), so it was empty whenever a period was shorter than a tick. The fix
assigns points by frame against the period's own frame bounds (`:255-294`
post-fix). Callers and siblings: `scheduleMpeStreamAxis()`'s only caller is
`scheduleMpeExpressionStream()` (three sites, `:327-332`, updated); the
declaration moved with the definition (`include/NotePlayHandle.h:434-440`);
`mpeStreamPointOffset()` keeps its signature and is still the only offset
implementation (`:213-233`); `mpeStreamTick()` keeps its other users (the value
lookups) unchanged; `MpeExpressionStream::valueAt()` and the snapshot/capture
paths are untouched; no other caller of the removed `endTick` parameter exists
(tree-wide `multi_grep`). The `new-p20-84` seek survives: `examined=311` over
97 periods against the 512 budget (`test-3c-green-full.log`).

**No collateral damage.** No serialization, file-format, command or undo
change: the diff touches scheduling math, one declaration, two documents, the
registration ledger and the audio-path scope line. A stream that carries points
at later ticks still sends exactly those points exactly once - phase 2 of the
test pins the tick-1 point to its own period and offset (count 1, then 2), and
the pre-existing `scheduledExpressionStreamReachesTheInstrumentAtItsOffsets`
slot (offsets 55/110/166 at tempo 999) still passes, as do the other six MPE
test binaries (`test-10-family-final.log`, EXIT=0, 7/7). There is no new limit
or check that another caller could exceed; `mpeStreamPointOffset()`'s clamps
are unchanged, so `MpeNoteStorageTest`'s clamp and 64-bit cases still pass.

**ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
FIXED, and the RED runs above (`test-2-red.log`, `test-8-red-final.log`) show
the defect present on this branch at
`src/core/MpeExpressionStreamPlayback.cpp:294-295` before the change.
