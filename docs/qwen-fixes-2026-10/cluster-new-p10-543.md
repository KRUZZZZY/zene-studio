FIXED

# cluster new-p10-543: `keyOf()` overflows before it clamps

## Verdict

FIXED. The finding is real at `src/core/ChordVocabulary.cpp:305` (the historical
line 300 has moved by the five lines of comment above it): the key was computed
as `const int key = 12 * (octave + 1) + foldToClass(pitchClass);`, so the
octave arithmetic ran in `int` and overflowed before either range check. The
header's contract at `include/ChordVocabulary.h:150-155` is explicit - "The
absolute MIDI key of `pitchClass` in `octave` ... Clamped to 0..127" - and an
`int` sum cannot deliver that clamp for an octave near either end of `int`.

Measured on the built product, not on a model of the expression:
`ChordTrackTest::keyOfClampsAnExtremeOctave()` saw `keyOf(0, INT_MAX)` return
**0** where the contract says 127 (`test-1-red.log`, `test-5-red-after-revert.log`,
`Actual (ChordVocabulary::keyOf(0, highest)): 0`). The old expression also
returned 12..23 for `INT_MIN` (a key below the clamp) rather than 0, and signed
overflow is undefined behaviour in C++, so the "result" was not even guaranteed.
The old code was correct for every octave the vocabulary addresses
(`MinOctave` -1 .. `MaxOctave` 9); the bug is at the function's own boundary.

Reachability, stated honestly: no in-tree caller can pass such an octave today,
because each one validates it first (see "Callers and siblings" below). So this
was not a user-visible defect on any shipped path; it was a broken contract and
undefined behaviour in an exported function (`LMMS_EXPORT`, `include/ChordVocabulary.h:155`)
that the fix removes. Nothing outside the extreme values changes.

## Cause and fix

`src/core/ChordVocabulary.cpp:296-310`:

```cpp
const std::int64_t key = 12 * (static_cast<std::int64_t>(octave) + 1)
	+ foldToClass(pitchClass);
if (key < 0) { return 0; }
if (key > NumKeys - 1) { return NumKeys - 1; }
return static_cast<int>(key);
```

The sum is computed in 64 bits, which makes the two existing clamps reachable
for every `int` octave, and `#include <cstdint>` was added
(`src/core/ChordVocabulary.cpp:32`). `12 * (INT_MAX + 1)` is ~2.6e10, far below
`INT64_MAX`, so no 64-bit overflow is possible; the return type stays `int` and
the clamped value is always 0..127, so no caller's types change. `keyOf()` is a
pure integer function: no allocation, no lock, no I/O, no logging, no exception,
so it remains safe wherever a caller already uses it (control/view paths, not
the render thread). No command, no undo step and no saved format is involved.

## Callers and siblings checked

- `src/core/ChordProgression.cpp:373` (`buildSteps`) is the only arithmetic
  caller: `keyOf(rootPc, request.octave + absoluteRoot / 12)`. `validateKey`
  (`:255`) refuses `root` outside 0..11 (`:261`) and `octave` outside
  `MinOctave`..`MaxOctave` (`:266`) before the walk, and the scale's tones bound
  `absoluteRoot`, so the sum is at most a couple of octaves; it stays correct
  and needs no change. Its result feeds `baseKey + span` (`:378`), where
  `baseKey <= 127` and `span <= 21`.
- `src/core/ControlChordSupport.cpp:129` (`chordEventJson`) and `:468`
  (`eventKeys`) read `ChordEvent::octave`. A `ChordEvent` reaches them either
  from the track, whose `set()` refuses an octave outside `MinOctave`..
  `MaxOctave` (`src/core/ChordTrack.cpp:262`), or from the wire, whose schema
  pins the octave to the same pair (`ControlChordSupport.cpp:188-189`, `:203-204`, and
  the optional-argument reader at `:279`, `:344`). Both now get the clamp even
  if some future caller skips validation.
- Sibling `octaveOfKey()` (`src/core/ControlCommandsChordEdit.cpp:66-74`),
  `keyOf()`'s inverse, already clamps both ends and divides, so it cannot
  overflow; `clampKey()` (`src/core/ChordProgression.cpp:62-67`) is a pure
  clamp with no arithmetic. Neither is touched.
- The wider value never leaves the function: the return type is still `int` and
  the value is always 0..127, so `eventKeys()`'s `base + offset` and the track's
  `octave = rootKey / 12 - 1` see the same range as before.

## Regression test

`tests/src/core/ChordTrackTest.cpp:478`, `keyOfClampsAnExtremeOctave()` (the
existing chord-vocabulary test file; `#include <limits>` at `:37`):

- `keyOf(0, INT_MAX)` and `keyOf(11, INT_MAX)` must be 127;
- `keyOf(0, INT_MIN)` and `keyOf(11, INT_MIN)` must be 0;
- the documented ends of the vocabulary are pinned unchanged:
  `keyOf(11, MaxOctave)` is 127 (12 * 10 + 11 = 131) and `keyOf(0, MinOctave)`
  is 0;
- a pitch class outside 0..11 still folds: `keyOf(INT_MAX, 4)` is 67 (INT_MAX %
  12 == 7).

It has one straight-line body with eight `QCOMPARE`s, CCN 1, no timing, no
sleep, no thread and no Engine: the only inputs are the compile-time
`std::numeric_limits<int>` ends and constants, so it is deterministic.

Test matrix:

| path | what is covered |
|---|---|
| normal | `keyOf(0,4)=60`, `keyOf(7,4)=67`, `keyOf(0,5)=72` (`vocabularyCountsAreThePianoRollsOwn`, `tests/src/core/ChordTrackTest.cpp:467-469`) still pass in both runs |
| boundary | octave 9 / 11 clamps to 127, octave -1 / 0 is 0; pitch class outside 0..11 folds |
| failure / extreme | `INT_MAX` and `INT_MIN` octaves at both ends of the pitch-class list; this is the failing case |
| exhaustion / reconfiguration | none exists for this target: `keyOf()` holds no state, allocates nothing and has no reconfiguration path, so there is no exhaustion case to write |
| audio-thread | the changed code is a pure integer expression: no allocation, free, lock, wait, log, signal or I/O; no new call was added anywhere, and no render path is touched |
| platform | `std::int64_t` comes from `<cstdint>` and `static_cast` is standard C++20; nothing compiler- or Qt-version-specific, so the Qt 5.15 / MSVC / macOS builds are unaffected (no Qt API is used in the change) |

## Evidence

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-543.r1/logs`.
All commands were run from the worktree; `ctest` always from `build/tests`.

| step | command | exit | log |
|---|---|---|---|
| RED build, test added before the fix | `cmake --build build --target ChordTrackTest -j4` | 0 | `build-1.log` |
| RED run, original `keyOf()` | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **8** (1/1 failed; Actual 0, Expected 127) | `test-1-red.log` |
| GREEN build after the fix | `cmake --build build --target zene ChordTrackTest ChordDetectTest ChordProgressionTest ControlChordCommandsTest ControlChordWriteTest -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | 0 (1/1 passed) | `test-2-green.log` |
| family run (engine half) | `cd build/tests && ctest -R '^(ChordTrackTest\|ChordDetectTest\|ChordProgressionTest\|ControlChordCommandsTest\|ControlChordWriteTest)$' --output-on-failure` | 0 (5/5 passed) | `test-3-family.log` |
| family build (GUI panel) | `cmake --build build --target ChordProgressionPanelTest -j4` | 0 | `build-3-panel.log` |
| family run, every `-R Chord` test | `cd build/tests && ctest -R 'Chord' --output-on-failure` | 0 (7/7 passed) | `test-4-family-full.log` |
| 4b patch generated | `git diff -- src/core/ChordVocabulary.cpp > .../logs/fix.patch` | 0 | `fix.patch` (30 lines) |
| 4b fix reverted, test kept | `git apply -R .../logs/fix.patch` | 0 | `patch-roundtrip.log` |
| 4b RED build | `cmake --build build --target ChordTrackTest -j4` | 0 | `build-4-red.log` |
| 4b RED run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **8** (1/1 failed; Actual 0, Expected 127) | `test-5-red-after-revert.log` |
| 4b fix restored | `git apply .../logs/fix.patch` | 0 | `patch-roundtrip.log` |
| 4b GREEN build | `cmake --build build --target zene ChordTrackTest -j4` | 0 | `build-5-green-restored.log` |
| 4b GREEN run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | 0 (1/1 passed) | `test-6-green-restored.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (9 PASS, RESULT: PASS) | `feature-check.log` |

`git status --porcelain` before the commit listed exactly the two changed files
(`src/core/ChordVocabulary.cpp`, `tests/src/core/ChordTrackTest.cpp`); the
report file was added with them.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it.** Reverted: `git apply -R .../fix.patch` EXIT 0, rebuild EXIT 0
   (`build-4-red.log`), `ctest -R '^ChordTrackTest$'` **EXIT 8** with
   `Actual (ChordVocabulary::keyOf(0, highest)): 0 / Expected (127)`
   (`test-5-red-after-revert.log`). Restored: `git apply .../fix.patch` EXIT 0,
   rebuild EXIT 0 (`build-5-green-restored.log`), the same ctest **EXIT 0**
   (`test-6-green-restored.log`). The first RED, before any fix existed, is
   `test-1-red.log` EXIT 8; the GREEN with it is `test-2-green.log` EXIT 0.
2. **The test is deterministic.** Its inputs are `std::numeric_limits<int>::max()`
   and `::min()` plus the two vocabulary bounds; there is no clock, sleep,
   thread, environment variable, file or Engine. It runs under
   `QTEST_GUILESS_MAIN` in the existing self-contained binary.
3. **The fix is at the cause and complete.** The overflowing expression itself
   is now 64-bit (`src/core/ChordVocabulary.cpp:305-306`) and both clamps apply
   to the wide value; every caller and sibling was checked and is listed above
   with its line. The return type and its 0..127 range are unchanged, so no
   caller needs a matching edit; there is no header change to rebuild across.
4. **No collateral damage.** For every octave the vocabulary addresses the
   number is identical (the existing `keyOf(0,4)=60`, `keyOf(7,4)=67`,
   `keyOf(0,5)=72` assertions pass unchanged, and the new octave 9 / -1 clamps
   pin the edges). No saved format, schema, XML element, command, undo step or
   GUI path was touched, so old projects load as before; the chord family that
   reads and writes the project file passed 7/7 (`test-4-family-full.log`),
   including `ChordProgressionTest`, `ControlChordWriteTest` (the project-file
   round trip) and `ChordProgressionPanelTest`. The change adds no limit and no
   rejection, so no other caller can be newly refused: it only turns a wrapped
   value into the clamp the header already promised.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
   FIXED, and the code that shows the defect is
   `src/core/ChordVocabulary.cpp:305` at the base commit with the failing
   assertion in `test-1-red.log`.
