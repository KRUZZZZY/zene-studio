FIXED

# Cluster new-p16-199 — Invalid head-trim frame is converted before being rejected

Finding: `src/core/SampleFrameEdits.cpp` (Luna patrol, "BUG 4", historical line 218).

All logs named below are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-199.r1/logs` (referred to as `LOGS`).

## Verdict and evidence

**REAL, and FIXED.**

The defect is a floating-point-to-integer conversion of a value the call is about to reject. `headPlace`
converts the frame-derived double tick into `tick_t` and is called by `trimHeadToFrame` before that function
looks at the frame at all:

- `src/core/SampleFrameEdits.cpp:46-52` — `tickOfFrame` returns `origin + (frame - sourceIn + lead) / clipFramesPerTick()`
  as a `double`; every quantity in it comes from the caller's `f_cnt_t frame`.
- `src/core/SampleFrameEdits.cpp:63-78` (before the fix: 61-71) — `headPlace` did
  `HeadPlace place{static_cast<tick_t>(std::floor(at + TickEpsilon)), 0}` with no bound on `at`.
- `include/LmmsTypes.h:35` (`using tick_t = std::int32_t;`) and `:43` (`using f_cnt_t = std::uint64_t;`). The frame
  domain is 2^32 times wider than the tick domain, so ordinary frames of a long source are enough: at ~114.8
  frames per tick (44.1 kHz, 120 BPM, 192 ticks per beat) any frame above ~2.4e11 puts `at` past `INT32_MAX`,
  and `f_cnt_t` allows 1.8e19.
- Before the fix `trimHeadToFrame` (`src/core/SampleFrameEdits.cpp:229`, old 215-230) placed the head first and
  only then ran `if (frame >= clip->sampleWindow().sourceOut || head.tick < 0 || head.tick >= end)`. Converting
  an out-of-range double to an integer is undefined behaviour, so the conversion happened for exactly the input
  the very next line refuses.

Witness that the conversion really ran, on the built product code of this branch (not a copy):
`LOGS/test-1-red.log`, test binary built from an unmodified `src/core/SampleFrameEdits.cpp`:

```
FAIL!  : ArrangingCatchUpTest::aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced() 'invalidExceptions == 0' returned FALSE. (the refused frame's tick was converted before the range check)
   Loc: [../../tests/src/core/ArrangingCatchUpTest.cpp(283)]
Totals: 12 passed, 3 failed, 1 skipped, 0 blacklisted, 564ms
```

`FE_INVALID` is raised by the x86-64 `cvttsd2si` the compiler emits for that cast, and by nothing else in the
call (the rest of `tickOfFrame` divides and floors). After the fix the same call raises no flag.

Reachability, for the record: on x86-64 the undefined conversion yields `INT_MIN`, which the old `head.tick < 0`
test then refused, so no wrong clip was written on this platform before the fix — the defect is the undefined
conversion on the way to the refusal. Elsewhere the value is whatever the target produces (a saturating
conversion yields `INT32_MAX`), and a compiler is entitled to assume the conversion is in range. The entry point
is public library API (`LMMS_EXPORT`, `include/SampleFrameEdits.h:79`), which is what the finding exercises; the
control command cannot reach it because `frameFor` clamps through `frameAtTimeline`
(`src/core/SampleFrameEdits.cpp:197`), which is why this is an API-level defect rather than a user-visible one.

## The fix (smallest change at the cause)

`src/core/SampleFrameEdits.cpp`:

1. `trimHeadToFrame` (line 229) now checks the permitted source range **before** the head is placed:

   ```cpp
   const tick_t end = clip->endPosition().getTicks();
   // The source range is checked before the head is placed: a frame past the clip's audio sounds at a
   // tick outside tick_t, and converting that tick is undefined for a start this call refuses anyway.
   if (frame >= clip->sampleWindow().sourceOut) { sayHead(why, frame, end); return false; }
   const HeadPlace head = headPlace(*clip, frame);
   if (head.tick < 0 || head.tick >= end) { sayHead(why, frame, end); return false; }
   ```

   The two refusal tests are the old disjunction split in two (same predicate, same order of truth), and
   `sayHead` (line 117, anonymous namespace) carries the old message text verbatim, so no refusal message
   changes.

2. `headPlace` (lines 69-72) range-checks the conversion itself, as the finding asks: a `double` outside
   `tick_t` returns the nearest end of the tick range instead of being converted. Both ends are refused by the
   callers (`head.tick < 0`, `head.tick >= end`), and the NaN case falls into the same guard. The in-range path
   is untouched, including `TickEpsilon` and the round-up onto the next tick at line 75.

No header changed, so no declaration/definition pair moved; `zene` was rebuilt as well because it links the
same `lmmsobjs` objects.

## Regression test

`tests/src/core/ArrangingCatchUpTest.cpp` (the existing file for frame-exact cuts and trims):

- `aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced()` (line 260) calls
  `arrangement::trimHeadToFrame(clip, std::numeric_limits<f_cnt_t>::max(), &why)` and asserts, in one
  deterministic call: the call refuses, `why` is set, the clip's window/position/lead are untouched, and — on
  Linux x86-64, where an out-of-range conversion is observable — that no `FE_INVALID` was raised (line 283).
- `aHeadTrimInsideTheSourceStillMovesTheStart()` (line 290) is the no-collateral-damage half: the first frame
  past the window is still refused with its reason, and a frame inside the audio still moves the start
  (`source_in == frame`, `source_out` unchanged, the sub-tick remainder in the lead).

Test matrix (step 3):

| Path | Covered by |
| --- | --- |
| normal path | `aHeadTrimInsideTheSourceStillMovesTheStart`: `checkOnly` writes nothing, then the real trim moves the start to frame 50 and keeps the end frame |
| failure / refusal | `aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced`: the largest `f_cnt_t`, clip unchanged, `why` non-empty; plus the `frame == sourceOut` boundary in the second test |
| exhaustion | `std::numeric_limits<f_cnt_t>::max()` — the widest value the parameter type holds |
| reconfiguration | not applicable: `trimHeadToFrame` reads no mode or setting; `arrangement::modes()` is not consulted here (`src/core/SampleFrameEdits.cpp:263` and `:273` are the only mode readers) |
| audio-thread constraints | `trimHeadToFrame` is UI-thread library code (`include/SampleFrameEdits.h:50`); the change adds no allocation, lock, wait or log, and no control command. The FP-flag probe is per-thread and lives in the test only |
| supported-platform build | the `FE_INVALID` witness is guarded `#if defined(__linux__) && defined(__x86_64__)`, the same guard `tests/src/core/ControlNoteScaleVerbsTest.cpp:793-803` uses; the refusal and state assertions are unconditional, so the MSVC/Qt5 legs compile and still assert the contract |

## Commands and EXIT codes (copied from this session's logs)

Build and tests were run from the worktree and from `build/tests`; `QT_QPA_PLATFORM=offscreen` is set in the
environment.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target ArrangingCatchUpTest -j4` | 0 | `LOGS/build-1-red.log` |
| RED run | `ctest -R ArrangingCatchUpTest --output-on-failure` | 8 | `LOGS/test-1-red.log` (`FAIL!` at test line 283) |
| GREEN build | `cmake --build build --target ArrangingCatchUpTest zene -j4` | 0 | `LOGS/build-2-green.log` |
| GREEN run | `ctest -R ArrangingCatchUpTest --output-on-failure` | 8 | `LOGS/test-2-green.log` (both new tests PASS; the two failures below are pre-existing, see next row) |
| GREEN, my two tests alone | `ZENE_CONTROL_CHECK_RESULTS=1 ./ArrangingCatchUpTest aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced aHeadTrimInsideTheSourceStillMovesTheStart` | 0 | `LOGS/test-8-green-direct.log` (`Totals: 4 passed, 0 failed`) |

`ctest -R ArrangingCatchUpTest` stays at exit 8 after the fix because two tests in that binary fail for
reasons outside this cluster. Both are shown to fail without my tests running, i.e. they are not collateral
damage:

| Isolation run | Command | EXIT | Log |
| --- | --- | --- | --- |
| both failures reproduced alone | `./ArrangingCatchUpTest newDocumentsCarryTheirTypesTemplate queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` | 2 | `LOGS/test-3-isolation.log` |

- `newDocumentsCarryTheirTypesTemplate`: `the mastering template could not be written to
  /home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt` — that directory does not exist
  and is not created in this sandbox (`ls -ld` reports `No such file or directory`).
- `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie`: `plugin-scan: 0 file(s)` and
  `the plugin "tripleoscillator" wasn't found or could not be loaded!`, the same environment gap that makes
  `copyDevicesNamesExactlyOneSource` skip itself in this binary.

Neither function calls the frame-edit code (`git diff` touches only the two new test slots and the includes).

`ctest -R Arranging` family: `ArrangingSpacerReferenceTest` **Passed** (`LOGS/test-7-restored.log`,
exit 8 for the binary above only; `LOGS/test-5-family.log` shows the same after `ArrangingSpacerReferenceTest`
was built, `LOGS/build-3-spacer.log` exit 0).

### Step 4b — the reversed fix (negative control)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| write the product patch | `git diff -- src/core/SampleFrameEdits.cpp > LOGS/fix.patch` | 0 | — |
| revert the fix | `git apply -R LOGS/fix.patch` | 0 | — |
| rebuild without it | `cmake --build build --target ArrangingCatchUpTest -j4` | 0 | `LOGS/build-6-red-direct.log` |
| run the test without it | `ZENE_CONTROL_CHECK_RESULTS=1 ./ArrangingCatchUpTest aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced aHeadTrimInsideTheSourceStillMovesTheStart` | **1** | `LOGS/test-9-red-direct.log` — `FAIL! … 'invalidExceptions == 0' returned FALSE`, line 283 |
| restore the fix | `git apply LOGS/fix.patch` | 0 | — |
| rebuild with it | `cmake --build build --target ArrangingCatchUpTest zene -j4` | 0 | `LOGS/build-7-final.log` |
| run the test with it | same command as above | **0** | `LOGS/test-10-green-final.log` |

The reversed run also exits 8 under `ctest -R ArrangingCatchUpTest` (`LOGS/test-6-negative.log`), where the
same assertion is the only difference from the fixed run.

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — **EXIT 0**
(`LOGS/gates-1.log`):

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

## Files committed

- `src/core/SampleFrameEdits.cpp`
- `tests/src/core/ArrangingCatchUpTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p16-199.md`

No new files, so neither `tests/fork-sources.txt` nor `tests/upstream-modifications.txt` changes (the gates
above agree). No control command added, so the ControlCommandsSnapshot canary is untouched.

## Other findings (not fixed here)

- `tailTick` (`src/core/SampleFrameEdits.cpp:81-84`) has the same unbounded `static_cast<tick_t>` shape. It is
  safe today only because both callers bound the frame first: `trimTailToFrame` clamps with
  `std::min(frame, sample().sampleSize())` at line 249 before calling it, and `splitAtFrame` (line 218) runs
  only after `canSplitAtFrame` has placed the frame strictly inside the window and the clip's ticks (line 213,
  `splitFits` at 124-146). Left as it is: changing it would alter nothing observable and this cluster is the
  head path.
- `frameFor` in `src/core/ControlCommandsClipFrames.cpp:57-63` converts the `position`/`start`/`end` JSON
  doubles with `static_cast<tick_t>` without a range check, which is the same class of undefined conversion on
  a different input. It belongs to control-argument validation, not to this finding.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Same command both ways, only the product file reverted:
  `ZENE_CONTROL_CHECK_RESULTS=1 ./ArrangingCatchUpTest aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced aHeadTrimInsideTheSourceStillMovesTheStart`
  → EXIT **1** without the fix (`LOGS/test-9-red-direct.log`, `FAIL! … 'invalidExceptions == 0'`, line 283) and
  EXIT **0** with it (`LOGS/test-10-green-final.log`, `Totals: 4 passed, 0 failed`). The earlier ctest pair
  agrees: `LOGS/test-1-red.log` (exit 8, my test fails) and `LOGS/test-2-green.log` (exit 8, my tests pass, the
  two unrelated environment failures remain).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** The test injects the two values it needs instead of waiting for anything: the frame
  `std::numeric_limits<f_cnt_t>::max()` and the frame `window.sourceIn + 50` on a clip made from a fixed
  2-second 440 Hz tone (`taketest::writeToneWav`, `tests/src/core/TakeLaneTestSupport.h:62`). The UB witness is
  the standard FP exception flag around one synchronous call — `std::feclearexcept(FE_ALL_EXCEPT)` at line 269,
  `std::fetestexcept(FE_INVALID)` at line 273, environment saved and restored with `fegetenv`/`fesetenv` — the
  established idiom of `ControlNoteScaleVerbsTest.cpp:793-803` and `ArrangerTimelineTestParts2.h:64-69`. FP
  flags are per-thread, so the audio thread cannot disturb the reading, and the test touches no timer, thread or
  event loop.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** `trimHeadToFrame` has three callers: `src/core/ControlCommandsClipFrames.cpp:93` (the
  `checkOnly` gate) and `:158` (the write), both fed by `frameFor` → `frameAtTimeline`, which clamps to
  `[0, sampleSize]` (`src/core/SampleFrameEdits.cpp:197`), and `snapEdgeToZeroCrossing`
  (`src/core/SampleFrameEdits.cpp:276`), which takes its frame from the same clamp. So the early source-range
  test refuses nothing these callers can send; it only stops the conversion that used to happen first. `headPlace`
  has two callers: `trimHeadToFrame` (line 236, now behind the frame check) and `splitAtFrame` (line 217, behind
  `canSplitAtFrame` at line 213), so the clamp added at 69-72 is a guard for inputs both callers reject, not a
  behaviour change. The sibling `tailTick` and the reason it needs no change is under "Other findings". No
  declaration changed, so `include/SampleFrameEdits.h` is untouched and only the tested targets were rebuilt —
  `zene` included (`LOGS/build-7-final.log`, exit 0).
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** Nothing on the save/load path is touched: no
  `saveState`/`loadSettings`, no attribute, no journal or undo code changed, and this file's only writes are
  `applyHead`/`applyTail`/`authorWindow`, unchanged. The added limit is exactly the predicate that was already
  there (`frame >= sampleWindow().sourceOut`), moved one statement earlier, and the tick guard only fires for a
  `double` outside `tick_t` — a value no accepted call can produce, since an accepted head start must be
  strictly inside the clip's ticks (`head.tick < end`, line 238) and inside the source (line 235). The second
  test proves the acceptance side: a frame inside the audio still moves the start, keeps the end frame and lands
  the sub-tick remainder in the lead. Undo is unchanged (one `clip.trim` step, `src/core/ControlCommandsClipFrames.cpp:156-159`);
  nothing new runs on the audio thread: the file's own contract says UI thread
  (`include/SampleFrameEdits.h:50`) and the diff adds one comparison, two `double` bounds and a helper that
  formats the pre-existing message.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** Not applicable — the verdict is FIXED, and the RED and reversed-fix runs above show the defect on
  this branch before the change.
