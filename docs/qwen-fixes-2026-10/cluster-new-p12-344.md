FIXED

# Cluster new-p12-344 - slice grouping overflowed on widely separated signed positions

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-344`
(branch `bugs/qwen-new-p12-344`, base `34b5e30a2`). Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-344.r1/logs/`.

## Decision: REAL

At the branch tip the grouping comparison was a signed `tick_t` (int32) subtraction
(`git show HEAD:src/core/ChordDetect.cpp`):

```
82      while (next < ordered.size() && ordered[next]->pos().getTicks() - out->pos <= window)
...
93      out->length = end - out->pos;
```

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`) and `TimePos` stores it without
clamping (`include/TimePos.h:96`, `getTicks`), so the first note's position
can be `INT32_MIN` and a later one `INT32_MAX`. Their difference, 4294967295, does not
fit `tick_t`: the subtraction wraps to -1 (and is signed-overflow UB in the standard),
so `-1 <= window` holds for every legal window and the later note is taken into the
first slice. The same wrap in the span (`:93`) produced a non-positive `length`.

Reproduced on the unfixed tree before touching product code (`test-1-red.log`,
EXIT=8):

```
FAIL!  : ChordDetectTest::widelySeparatedPositionsAreSeparateSlices() 'noChord.empty()'
         returned FALSE. (notes 4294967295 ticks apart were grouped into one chord)
FAIL!  : ChordDetectTest::aWindowIsComparedOnTheWholeDistance() Compared values are not the same
   Actual   (static_cast<int>(apart.size())): 1
   Expected (2)                             : 2
```

### Reachability, checked rather than assumed

`ChordDetect::detectChords` has exactly two product callers, and both go through the
same function, so both are fixed by this change:
`src/core/ControlCommandsChord.cpp:199` (`chord.detect`) and
`src/core/ControlCommandsChordEdit.cpp:270` (`chord.detect_to_track`). Through the
socket the extremes are not reachable: `note.add` accepts `position` 0..`MaxSongLength`
(`src/core/ControlCommandsNotes.cpp:77-78`, `MaxSongLength = 9999 * DefaultTicksPerBar`,
`include/Song.h:81`) and `window_ticks` is read as 0..`DefaultTicksPerBar`
(`src/core/ControlChordSupport.cpp:308-309`). The defect is therefore latent from the
command surface but real in the exported API `include/ChordDetect.h:92`: the header
places no bound on note positions, only on the window, so any `NoteVector` a library
caller builds - and any future caller that stores positions it did not create through
`note.add` - hits undefined behaviour and a wrong slice. That is the contract the fix
restores, and the verdict is REAL (a wrong grouping and UB, not a style complaint).

## The fix (at the cause)

`src/core/ChordDetect.cpp:70-107` now computes the grouping difference and the slice
span in 64 bits:

```
84  std::size_t collectSlice(const std::vector<const Note*>& ordered, std::size_t from,
85      tick_t window, Slice* out)
86  {
87      out->pos = ordered[from]->pos().getTicks();
88      std::int64_t end = out->pos;
...
91      while (next < ordered.size()
92          && static_cast<std::int64_t>(ordered[next]->pos().getTicks()) - out->pos
93              <= static_cast<std::int64_t>(window))
...
98          const std::int64_t noteEnd = static_cast<std::int64_t>(note->pos().getTicks())
99              + std::max<tick_t>(1, note->length().getTicks());
...
104     out->length = static_cast<tick_t>(std::min<std::int64_t>(end - out->pos,
105         std::numeric_limits<tick_t>::max()));
```

Why the span moved too: the finding's own case puts a note at `INT32_MAX`, so
`pos + length` in the old `tick_t noteEnd` (`:87-88` pre-fix) overflowed as well and
reported a wrapped `length` (0 in the reproduced run). Both expressions are the same
value flowing out of the same loop, so both are 64-bit now; the reported span is
pinned at `tick_t`'s maximum instead of wrapping. That pin is the only behaviour
change and it only affects spans above 2147483647 ticks, which the old code computed
as UB. Every in-range input (any two notes less than `INT32_MAX` apart, i.e. the whole
song-length range and every negative position a project can hold) produces exactly the
values it produced before: the difference of two int32 values that does not overflow is
identical in int64, and `std::min` leaves an in-range span untouched.

Siblings checked, all unchanged and consistent:

* `noteOrder` (`src/core/ChordDetect.cpp:46-53`) only compares ticks with `<`; no
  difference, no overflow.
* `detectKey` (`:158-189`) reads positions only through `noteOrder`; no arithmetic.
* `src/core/ControlCommandsChordEdit.cpp:239` `writeDetectedMatch` copies
  `match.length` into a chord-track event, so a wrapped negative length used to be
  handed to `ChordTrack::isWritable`; with the pin it can no longer be negative.
* The `DetectOptions` header needs no change: `windowTicks` stays `tick_t`, which is
  already wider than any window the caller can ask for relative to an int64 difference.

Realtime: `collectSlice` is a pure function over a `NoteVector`, called from control
commands (`chord.detect`, `chord.detect_to_track`) on the control thread. Nothing was
added to any audio path; the change adds no allocation, lock, wait, log or I/O, and
`std::min`/`std::max` on 64-bit integers are arithmetic. Undo is untouched (no command
and no journal entry changed), so no `ControlCommandsSnapshot` canary moves.

## Tests

Two cases in `tests/src/core/ChordDetectTest.cpp`, both deterministic: they build the
notes with injected tick values, no engine, no clock, no sleep, no thread.

* `widelySeparatedPositionsAreSeparateSlices` (`:216`): notes at `INT32_MIN` and
  `INT32_MAX`, zero window. Default minimum: no chord at all (they do not sound
  together). With `minPitchClasses = 1`: exactly two slices, each at its own position,
  one note each, `length == 96` - the span of its own note, not the wrapped one.
* `aWindowIsComparedOnTheWholeDistance` (`:253`): the other direction. A 96-tick window
  still groups `INT32_MIN` and `INT32_MIN + 96` into one slice, so the fix is not
  "refuse the extremes"; and the widest window a caller can set (`INT32_MAX`) still
  keeps `INT32_MIN` and `INT32_MAX` apart, because 4294967295 > 2147483647.

## Commands and exit codes (all from this session's logs)

RED, before any product change:

```
cmake --build build --target ChordDetectTest -j4 > logs/build-1.log 2>&1   EXIT=0
cd build/tests && ctest -R ChordDetectTest --output-on-failure > logs/test-1-red.log 2>&1
                                                                           EXIT=8  (2 failed)
```

GREEN, after the fix:

```
cmake --build build --target ChordDetectTest zene -j4 > logs/build-2.log 2>&1  EXIT=0
cd build/tests && ctest -R "ChordDetectTest|ChordProgressionTest|ChordTrackTest|ControlChord" \
    --output-on-failure > logs/test-2-green.log 2>&1                        EXIT=8
```

That EXIT=8 was not a regression: four of the six binaries had not been built yet in
this tree (`Unable to find executable .../ChordTrackTest`, "Not Run"). Built them and
reran:

```
cmake --build build --target ChordTrackTest ChordProgressionTest ControlChordCommandsTest \
    ControlChordWriteTest -j4 > logs/build-3.log 2>&1                      EXIT=0
cd build/tests && ctest -R "ChordDetectTest|ChordProgressionTest|ChordTrackTest|ControlChord" \
    --output-on-failure > logs/test-3-green.log 2>&1                        EXIT=0  (6/6 Passed)
```

The two new slots by name (`logs/test-4-green-named.log`, EXIT=0):

```
cd build/tests && ./ChordDetectTest widelySeparatedPositionsAreSeparateSlices \
    aWindowIsComparedOnTheWholeDistance                                     EXIT=0
PASS   : ChordDetectTest::widelySeparatedPositionsAreSeparateSlices()
PASS   : ChordDetectTest::aWindowIsComparedOnTheWholeDistance()
```

Step 4b, the product hunk reverted and restored (`fix.patch` is the
`src/core/ChordDetect.cpp` diff only; the test file was never reverted):

```
git diff -- src/core/ChordDetect.cpp > logs/fix.patch                      EXIT=0
git apply -R logs/fix.patch                                                EXIT=0
cmake --build build --target ChordDetectTest -j4 > logs/build-4-reverted.log 2>&1  EXIT=0
cd build/tests && ctest -R ChordDetectTest --output-on-failure \
    > logs/test-5-reverted-red.log 2>&1                                     EXIT=8
   FAIL!: widelySeparatedPositionsAreSeparateSlices ('noChord.empty()' returned FALSE)
   FAIL!: aWindowIsComparedOnTheWholeDistance (apart.size() 1, expected 2)
git apply logs/fix.patch                                                    EXIT=0
cmake --build build --target ChordDetectTest zene -j4 > logs/build-5-reapplied.log 2>&1  EXIT=0
cd build/tests && ctest -R "ChordDetectTest|ChordProgressionTest|ChordTrackTest|ControlChord" \
    --output-on-failure > logs/test-6-final-green.log 2>&1                  EXIT=0  (6/6 Passed)
```

The changed file compiled with no warning in `build-5-reapplied.log` (38 lines, the only
line about `ChordDetect.cpp` is `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ChordDetect.cpp.o`).

The wider family, every test whose name contains "Chord" (including the GUI panel):

```
cmake --build build --target ChordProgressionPanelTest -j4 > logs/build-6-panel.log 2>&1  EXIT=0
cd build/tests && ctest -R Chord --output-on-failure > logs/test-7-chord-family.log 2>&1   EXIT=0
   7/7 ChordTrackTest, ChordDetectTest, ChordProgressionTest, ControlChordCommandsTest,
       ControlChordWriteTest, ChordProgressionPanelTest, ControlChordProgression - all Passed
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
    > logs/gates-1.log 2>&1                                                 EXIT=0
feature-check kads-new-p12-344 (base 34b5e30a2, 2 changed files; logs in build/feature-check)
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

## Registration

No file is new: `src/core/ChordDetect.cpp` is already listed as a fork file
(`tests/fork-sources.txt:1711`) and `include/ChordDetect.h` at `:1090`;
`tests/src/core/ChordDetectTest.cpp` is registered in `tests/CMakeLists.txt:270`. The
header was not changed (declaration and definition stay in step), so only
`ChordDetect.cpp` and its test are rebuilt, plus `zene`, which links `lmmsobjs`.

## Means to detect this class elsewhere (test matrix used)

| Path | Case | Where |
| --- | --- | --- |
| normal | C major triad at tick 0, name/root/length unchanged | `ChordDetectTest::aCMajorTriadIsNamedExactly` (still passes) |
| window grouping | 96-tick window still groups notes 96 ticks apart at the negative extreme | `aWindowIsComparedOnTheWholeDistance` |
| failure (the bug) | `INT32_MIN` and `INT32_MAX`, zero window: two slices | `widelySeparatedPositionsAreSeparateSlices` |
| exhaustion | widest legal window (`tick_t` max) cannot join a 4294967295-tick gap | `aWindowIsComparedOnTheWholeDistance` |
| reconfiguration | `minPitchClasses = 1` makes each extreme its own reportable slice with its own span | `widelySeparatedPositionsAreSeparateSlices` |
| audio thread | not on any audio path: pure function called from control commands | no allocation/lock/log added |
| platform | `std::int64_t`, `std::numeric_limits`, no Qt API, no `windows.h` names | builds with the same two standard headers |

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** `git apply -R fix.patch` + rebuild + `ctest -R ChordDetectTest`:
  EXIT=8 with both new slots failing (`logs/test-5-reverted-red.log`). `git apply
  fix.patch` + rebuild + the same ctest family: EXIT=0, 6/6 passed
  (`logs/test-6-final-green.log`). The pre-fix RED run before the fix existed is
  `logs/test-1-red.log`, also EXIT=8.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The notes are
  constructed with injected ticks (`chordtest::notes({{60, INT32_MIN, 96}, ...})`,
  `tests/src/core/ChordTestSupport.h:193-204`); the two options values are set
  literally (`windowTicks` 96 and `INT32_MAX`, `minPitchClasses` 1). No engine, no
  thread, no clock: the whole target runs in 2 ms and repeats identically
  (`detectionIsRepeatable` covers the purity).
* **The fix is at the cause and complete: every caller and sibling checked.** The
  difference and the span are computed in `collectSlice` itself
  (`src/core/ChordDetect.cpp:84-107`), so both callers - `chord.detect`
  (`ControlCommandsChord.cpp:198`) and `chord.detect_to_track`
  (`ControlCommandsChordEdit.cpp:270`) - and the pure API take the fixed path. The
  consumers of `ChordMatch::length` (`ControlCommandsChordEdit.cpp:239`
  `writeDetectedMatch`, the `chord.detect` JSON) receive a span that can no longer be
  negative. `detectKey` and `noteOrder` do no position arithmetic and are unchanged.
* **No collateral damage.** For every in-range input the arithmetic is value-identical
  (int32 subtraction that does not overflow equals the int64 one; `std::min` leaves an
  in-range span alone), so existing detections return exactly what they returned before
  and note positions are not rewritten. No save, load or schema code is touched - the
  diff is `src/core/ChordDetect.cpp` and its test - and the round-trip that does cover
  the data this feeds (`ChordTrackTest` `fromXml(track.toXml())`,
  `tests/src/core/ChordTrackTest.cpp:236`) passes. I did not run a project-load test in
  this session; the evidence for untouched persistence is the two-file diff plus that
  round-trip. No limit was added to any caller: the window stays `tick_t` and no
  position is refused; the only pin is the report field's own type (`INT32_MAX` ticks),
  which the command surface cannot reach because `window_ticks` <= `DefaultTicksPerBar`.
* **ALREADY-FIXED / FALSE-POSITIVE evidence requirement.** Not applicable to this
  verdict; the code that shows the defect is `src/core/ChordDetect.cpp:82-93` at
  `HEAD` before this commit, quoted above.

## Other findings

* `ChordMatch::length` is a `tick_t`, so a slice genuinely spanning more than
  `INT32_MAX` ticks cannot be reported exactly; this change pins the number instead of
  wrapping it. Widening that field would be an API change (JSON schema, chord-track
  events) and is out of scope for this finding.
* The command surface narrows `window_ticks` to `DefaultTicksPerBar`
  (`src/core/ControlChordSupport.cpp:308`), so `chord.detect` cannot ask for the wide
  windows this test uses through the socket. That is a deliberate limit, not a defect,
  and was left alone.
