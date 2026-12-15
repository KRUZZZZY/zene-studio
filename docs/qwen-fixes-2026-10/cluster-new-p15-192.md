FIXED

# Cluster new-p15-192: a zero-tick take is settled at nothing, not left ambiguous

**Verdict:** FIXED. The cause the finding names is real: `m_target == 0` carried two meanings - "the
take's length is not known yet" and "the take is zero frames long" - and every completion check tested
`m_target > 0`, so a take the stop had settled at nothing was treated as a take whose length is still
unknown. What that produced on this branch is **not** "Finishing forever": the stop's own decision
(`src/core/SessionAudioRecorder.cpp:157`) is `m_taken >= m_target ? Done : Finishing`, which for a
settled zero target is `Done` at once, and a take that is `Done` can always be landed or dropped. What
it did produce is the take's **contents** being wrong: `finishedTake()` cut a take to its span only
when `m_target > 0` (`:92` before this fix), so a cell that started and stopped on the same tick
delivered the frames a rendered period had already handed the take before the stop - 256 frames in the
regression test - although the span it was recorded for is zero. That contradicts the class contract
("exactly as long as the span it was recorded for", `include/SessionAudioRecorder.h:52-56`) and the
landing path, which describes exactly this case as "the take holds no audio (the cell stopped on the
line it started on)" (`src/core/ControlCommandsSessionAudioRecord.cpp:302-305`). The fix represents a
settled length separately from an unknown one, so a zero-length take holds nothing, is `Done`, and frees
the recorder for the next take.

**Product change:** `include/SessionAudioRecorder.h` (one member and its class comment) and
`src/core/SessionAudioRecorder.cpp` (the four places that tested `m_target > 0`, and the cut). Both are
fork-new files already listed in `tests/fork-sources.txt` (lines 1392 and 2241), so no registration line
changed. The regression test extends `tests/src/core/SessionAudioRecorderTest.cpp`, which is listed in
`tests/all-sources.txt` (line 3280). `docs/SESSION-AUDIO-RECORD.md` states the zero-tick rule.

## Evidence

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | The described hang does not occur: a settled zero target is `Done` at the stop | `src/core/SessionAudioRecorder.cpp:157` | `setState(m_taken >= m_target ? State::Done : State::Finishing)`; a zero target makes `m_taken >= m_target` true, so `Finishing` is never entered. The `push()` completion check the finding cites (`:176`, `m_target > 0` before this fix) is reachable only from `Finishing`. |
| E2 | The ambiguity is real, and it is observable in the take | `src/core/SessionAudioRecorder.cpp:92-97` (pre-fix `m_target > 0`); `include/SessionAudioRecorder.h:52-56`; `src/core/ControlCommandsSessionAudioRecord.cpp:302-305` | A same-tick stop left `m_target == 0`, so the cut was skipped and the take delivered the pre-stop input (256 frames in the test). The contract says a take is exactly its span; the landing path already words this case as "no audio". |
| E3 | The fix: one settled-length flag, used by every check that tested `> 0` | `include/SessionAudioRecorder.h:146-147`; `src/core/SessionAudioRecorder.cpp:136`, `:155`, `:92`, `:176`, `:182` | `m_targetKnown` is set where the length is decided (a fixed length at the start, always at the stop), and the cut, the completion check and the clamp use it. A settled zero target takes nothing, completes at once, and cuts to no take at all (`:92-97`). |
| E4 | The stop is the only place that can settle a zero length, and its callers are unchanged | `src/core/SessionFollow.cpp:207`, `:233`, `:246`, `:459` | The scheduler passes the slot's stop line (`pendingTick` for a fixed length, the stopping line for a stop/takeover/reset); the fixed-length path passes `slot.state.startedTick + length`. No caller changed. |
| E5 | An empty take is already handled by the landing path | `src/core/ControlCommandsSessionAudioRecord.cpp:303-305` | `writeAndLand()` refuses a null/empty take and calls `takeFinished()`, so the recorder goes back to `Idle` and the next take arms. The test proves that path's precondition. |
| E6 | The audio-thread contract is unchanged | `tests/src/core/SessionAudioRecorderTest.cpp::theAudioThreadPathDoesNotAllocate` | The probe still passes (0 allocations across `push()`, `slotStarted()`, `slotStopped()` in every state). The new flag is a plain member written and read in the functions that already read `m_target`; no allocation, lock, wait or log was added. |

## Test matrix

| Case | Driven by | Expected / observed |
|---|---|---|
| Normal: a fixed length stopped early | existing `aFixedLengthIsGivenItsStopAndAnEarlierStopShortensIt` | `960`/`1920` frames, `Done`; unchanged and passing |
| Normal: run-on to the span, round trip skipped | existing `theTakeSkipsTheRoundTripAndRunsOnToItsSpan` | 960 frames, aligned; unchanged and passing |
| The bug: same tick, open-ended take | `aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone` | `recording` -> `done` at the stop, `targetFrames() == 0`, `finishedTake() == nullptr`, `takeFinished() == nullptr`, `idle` |
| The bug, sibling: same tick with a fixed length | same test, second half | a 1920-frame target collapses to 0 and the take is empty and `Done` |
| Failure / peek: the empty take cannot be resurrected | same test | `finishedTake()` twice returns `nullptr` (the cut is applied on every peek; the accumulator's `finish()` is a no-op after its join) |
| Reconfiguration: re-arm and cancel | same test | `arm()` after `takeFinished()` returns true; `cancel()` goes back to `idle` |
| Exhaustion: landing an empty take | `src/core/ControlCommandsSessionAudioRecord.cpp:302-305`; existing `SessionAudioRecordTest` landing cases | the refusal gives the recorder up; the family's landing tests still pass |
| Audio thread | existing `theAudioThreadPathDoesNotAllocate` | 0 allocations; still passing |
| Supported platform | this box: Linux, Qt 6.12, RelWithDebInfo, `-j4` | `zene` and the five session test binaries build; no platform-specific code touched (Qt 5 / MSVC not exercised here) |

Determinism: the test injects the launch and stop ticks itself (`slotStarted(1, 0, 96, 10.0f)`,
`slotStopped(1, 0, 96)`) and feeds fixed 256-frame blocks through `push()`. There is no sleep, no
wall-clock read and no second producer: the only thread is the accumulator's own drain thread, and the
assertions read the state machine and the delivered take after `finish()` has joined it.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-192.r1/logs`. Every build and test was
run from the worktree / `build/tests`, with the output in the named log.

```
# baseline, before the test and the fix
cmake --build build --target SessionAudioRecorderTest -j4
    > logs/build-1-baseline.log 2>&1                              EXIT=0
cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/test-1-baseline.log 2>&1                               EXIT=0

# RED: the new test against the unmodified product code
cmake --build build --target SessionAudioRecorderTest -j4
    > logs/build-2-red.log 2>&1                                   EXIT=0
cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/test-2-red.log 2>&1                                    EXIT=8
  FAIL!  : aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone()
           'recorder.finishedTake() == nullptr' returned FALSE.
     Loc: [../../tests/src/core/SessionAudioRecorderTest.cpp(149)]
  Totals: 7 passed, 1 failed
  (the `state() == Done` assertion on line 147 passed first: the take is
   done, and it wrongly holds the 256 frames a period handed it)

# GREEN: the fix
cmake --build build --target zene SessionAudioRecorderTest SessionAudioRecordTest
        SessionAudioCellPlaybackTest SessionGridRecordTest -j4
    > logs/build-3-green.log 2>&1                                 EXIT=0
cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/test-3-green.log 2>&1                                  EXIT=8
  FAIL!  : aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone()
           'recorder.arm(1, 0, 192, 48000, 0)' returned FALSE.
     Loc: [../../tests/src/core/SessionAudioRecorderTest.cpp(156)]
  (a test-side mistake, not a product failure: the test re-armed while the
   take it had just armed was still in hand. The fix was to cancel that
   take; the product assertions above it had already passed.)

# the corrected test
cmake --build build --target SessionAudioRecorderTest -j4 && cd build/tests &&
    ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/build-4-green-test-4.log 2>&1                          EXIT=0

# the family
cmake --build build --target zene SessionAudioRecorderTest SessionAudioRecordTest
        SessionAudioCellPlaybackTest SessionGridRecordTest -j4
    > logs/build-4-green.log 2>&1                                 EXIT=0
cd build/tests && ctest -R '^(SessionAudioRecorderTest|SessionAudioRecordTest|
        SessionAudioCellPlaybackTest|SessionGridRecordTest|ControlSessionRecordLandTest)$'
        --output-on-failure > logs/test-4-green-family.log 2>&1   EXIT=8
  4 passed; ControlSessionRecordLandTest "Not Run" (its binary was not built)
cmake --build build --target ControlSessionRecordLandTest -j4
    > logs/build-5-land.log 2>&1                                  EXIT=0
cd build/tests && ctest -R '<the same five>' --output-on-failure
    > logs/test-5-green-family.log 2>&1                           EXIT=0
  100% tests passed out of 5

# 4b: reverse the product-only patch and prove the test catches it
git diff -- include/SessionAudioRecorder.h src/core/SessionAudioRecorder.cpp
    > logs/fix.patch                                              EXIT=0  (logs/git-1-diff.exit)
git apply -R logs/fix.patch                                       EXIT=0  (logs/git-2-reverse.exit)
cmake --build build --target SessionAudioRecorderTest -j4
    > logs/build-6-red.log 2>&1                                   EXIT=0
cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/test-6-red.log 2>&1                                    EXIT=8
  FAIL!  : aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone()
           'recorder.finishedTake() == nullptr' returned FALSE.
     Loc: [../../tests/src/core/SessionAudioRecorderTest.cpp(149)]
  Totals: 7 passed, 1 failed
git apply logs/fix.patch                                          EXIT=0  (logs/git-3-restore.exit)
cmake --build build --target zene SessionAudioRecorderTest SessionAudioRecordTest
        SessionAudioCellPlaybackTest SessionGridRecordTest ControlSessionRecordLandTest -j4
    > logs/build-7-restored.log 2>&1                              EXIT=0
cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure
    > logs/test-7-green-restored.log 2>&1                         EXIT=0
  100% tests passed out of 1

# the family again, on the restored tree
cd build/tests && ctest -R '<the same five>' --output-on-failure
    > logs/test-8-final-family.log 2>&1                           EXIT=0
  100% tests passed out of 5

# gates
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
    > logs/gate-1.log 2>&1                                        EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression /
       check-namespace / no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

## Self-check

The pre-submit check (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
<worktree> new-p15-192`) exited **0** with `RESULT: PASS - submit` on the tree this report is committed
with (`logs/submit-1.log`, EXIT=0). Its five `ASK` items map to the answers below:
ask 1 (the test fails without the product change) -> A1, ask 2 (determinism) -> A2, ask 3 (cause and
completeness) -> A3, ask 4 (collateral damage) -> A4, ask 5 (evidence only required for an
ALREADY-FIXED/FALSE-POSITIVE verdict) -> not applicable, the verdict is FIXED; the verdict evidence is
A8. The gate table is `logs/gate-1.log` (EXIT=0, `RESULT: PASS`).

**A1. The regression test FAILS without the product change and PASSES with it (step 4b, exit codes).**
On this branch and in this session: `git diff -- include/SessionAudioRecorder.h
src/core/SessionAudioRecorder.cpp > logs/fix.patch` exited **0** and wrote 79 lines;
`git apply -R logs/fix.patch` exited **0**; the test target rebuilt (EXIT=0); CTest exited **8** on
`logs/test-6-red.log` with `aTakeThatStartsAndStopsOnTheSameTickIsEmptyAndDone` failing at
`'recorder.finishedTake() == nullptr' returned FALSE` (7 passed, 1 failed). `git apply logs/fix.patch`
exited **0**, the targets rebuilt (EXIT=0), and the same CTest command exited **0** on
`logs/test-7-green-restored.log`. The earlier rounds agree: `logs/test-2-red.log` (EXIT=8) is the same
test against the untouched product code, and `logs/build-4-green-test-4.log` (EXIT=0) is the corrected
test with the fix. A run in between (`logs/test-3-green.log`, EXIT=8) failed in the test's own re-arm and
was corrected; that log is kept rather than hidden.

**A2. The test is deterministic: no wall-clock timing, sleeps or races.** The ticks are injected
(`slotStarted(1, 0, 96, 10.0f)`, `slotStopped(1, 0, 96)`), the input is a fixed 256-frame block per
`push()`, and every assertion is on the state machine or the delivered take. `SessionAudioRecorder` has
no timing seam to synchronise with; the accumulator's drain thread is joined by `finish()` before the
take is read, and the test reads the take only after `Done`. No sleep, no elapsed-time budget, no second
producer.

**A3. The fix is at the cause and complete.** The cause is one value carrying two meanings; the fix
separates them (`m_targetKnown`) and applies it to **all** the places that tested `m_target > 0`:
`finishedTake()`'s cut (`src/core/SessionAudioRecorder.cpp:92`), `push()`'s completion
(`:176`) and `take()`'s clamp (`:182`), plus the two places the length is decided (`:136`, `:155`).
`targetFrames()` still reports 0 for both a settled zero and an unknown length, so nothing that reads
that reading changes meaning. The stop is the only caller that can settle a zero target, and its callers
(`src/core/SessionFollow.cpp:207,246,459`, `:233` for the start) are unchanged. `cancel()` and `arm()`
are unchanged: `slotStarted()` always writes both the length and the flag, so no stale flag can survive
into a new take.

**A4. No collateral damage.** For every take with a positive target the flag is true exactly where the
old `m_target > 0` was true at `slotStarted()`, so the cut, the clamp and the completion check behave
identically; for an open-ended take before its stop the flag is false exactly as before, so the take
still grows unclamped until the stop names its span. Only a take the stop settles at **zero** frames
changes: it now takes nothing more, is `Done` at the stop (as before), and delivers no frames (previously
it delivered the pre-stop input). Nothing is serialised, so saved projects load as before; the family's
save/reload and landing tests pass (`logs/test-8-final-family.log`, 5/5). No limit or check was added that
another caller could trip.

**A5. Realtime, undo and commands.** The audio-thread path gains one bool write in `slotStarted()` /
`slotStopped()` and one bool read in `push()` / `take()`, in the same functions that already read
`m_target`; no allocation, free, lock, wait or log is added, and the allocation probe
(`theAudioThreadPathDoesNotAllocate`) still reports 0 allocations. Undo is untouched: the landing's one
undo step (`ControlCommandsSessionAudioRecord.cpp:317-319`) is unchanged, and no control command was
added, so `ControlCommandsSnapshot` is not moved by this fix.

**A6. Registration and gates.** `include/SessionAudioRecorder.h` (line 1392) and
`src/core/SessionAudioRecorder.cpp` (line 2241) are already in `tests/fork-sources.txt`;
`tests/src/core/SessionAudioRecorderTest.cpp` is in `tests/all-sources.txt` (line 3280). No list file was
edited. `feature_check.py` exited **0** with `RESULT: PASS` on all eight rows
(`logs/gate-1.log`), including `complexity` and `file-length` ("no new item in your files").

**A7. The header and its definition moved together, and every dependent target was rebuilt.** The
declaration change is one member (`include/SessionAudioRecorder.h:146-147`); the definitions that use it
are in `src/core/SessionAudioRecorder.cpp`. After the header change, `zene`, `SessionAudioRecorderTest`,
`SessionAudioRecordTest`, `SessionAudioCellPlaybackTest`, `SessionGridRecordTest` and
`ControlSessionRecordLandTest` were rebuilt (`logs/build-3-green.log`, `logs/build-4-green.log`,
`logs/build-5-land.log`, `logs/build-7-restored.log`, all EXIT=0).

**A8. Verdict evidence.** The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE: the ambiguity the
finding names is present in the pre-fix code (`logs/fix.patch` reverses it out of
`src/core/SessionAudioRecorder.cpp` and the header) and is observable in the delivered take
(`logs/test-6-red.log`). The finding's *symptom* wording is not reproducible on this branch and the
report says so: `slotStopped()` settles a zero target as `Done` (`src/core/SessionAudioRecorder.cpp:157`),
which the RED run confirms - the `state() == Done` assertion executed before the failing one.

## Other findings

- The finding's "Finishing forever" symptom cannot be produced by this class: `Finishing` is set only by
  `slotStopped()`, and only when `m_taken < m_target`. Any future state that does enter `Finishing` with a
  settled zero target now completes on the next `push()` (`src/core/SessionAudioRecorder.cpp:176`), so the
  pattern the finding describes is closed off even if a caller changes.
- A take whose span is shorter than the recording round trip (`m_skip`) still needs input to arrive after
  the stop to reach its target; if the capture stream stops delivering periods entirely, the take stays
  `Finishing`. That is a device-capture question, not the zero-target one, and is untouched here.
- `framesRecorded()` still reports the frames the take was handed before a zero-length stop cut them away
  (256 in the test), while `finishedTake()` reports none. The reading is documented as "frames handed to
  the take so far", so it is left as it is; a UI showing `frames` for a take that will land nothing is a
  cosmetic follow-up, not a state or data defect.
