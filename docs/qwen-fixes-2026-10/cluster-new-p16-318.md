FIXED

# cluster new-p16-318: an unknown follow mode silently enabled chord following

## Verdict

FIXED. REAL. The finding's historical line `src/core/ChordTrack.cpp:448` reads, before
this fix, `ChordFollowMode mode = ChordFollowMode::Chord;  // an unknown mode follows the
chord, the default`, followed by `followModeFromName(child.attribute(kFollowMode), &mode);`
with the returned bool discarded. A project carrying `<follow track="1" mode="scal"/>`
therefore stored a Chord follower for track 1: the track followed chords instead of the
element being refused.

## Evidence (file:line)

* `include/ChordTrack.h:224-225` - the parser's contract: "The mode @a name spells;
  false - @a mode untouched - for any other text." The loader ignored that failure.
* `src/core/ChordTrack.cpp:349-352` - the writer only ever emits
  `followModeName()`, i.e. `off` | `chord` | `scale`; no other text is a mode this build
  writes, so a different text in a file is not a mode it can read.
* `src/core/ControlCommandsChordEdit.cpp:207-211` - the sibling path into the same enum,
  `chord.follow_set`, already applies the rule the fix adopts: an ABSENT `mode` keeps the
  default (`Chord`), a PRESENT one that does not resolve is refused (`InvalidArgs`).
* `src/core/ChordTrack.cpp:450-455` in `HEAD~1` (the finding's historical `:448` for the
  default above it) - the loader already SKIPPED a `<follow>` whose `track` number does not
  parse rather than defaulting it to 0, so skipping an unreadable value is the local rule,
  not a new one.

## Cause and fix

* `src/core/ChordTrack.cpp:426-439` - new file-local helper `followFromElement()` reads one
  `<follow>` element: a `track` number that does not parse is refused (unchanged rule); an
  ABSENT `mode` keeps the pointer's value (`Chord`, primed by the caller - exactly the
  behaviour old files had); a PRESENT `mode` goes through `followModeFromName()` and the
  element is refused when the name does not resolve.
* `src/core/ChordTrack.cpp:460-470` - `loadSettings()` adds the follower only when the whole
  element is readable. The old comment ("an unknown mode follows the chord, the default")
  is gone.

Why split the helper out: it keeps `loadSettings()` below the complexity ratchet by putting
the two value checks in one place, the same shape `eventFromElement()` already has for
`<chord>` children.

Callers and siblings checked, all consistent:

* `ChordTrack::followModeFromName` is called from three places: the loader (fixed here),
  `chord.follow_set` (`src/core/ControlCommandsChordEdit.cpp:208`, already refuses an
  unknown present mode - unchanged) and `ChordTrackTest`. No other code reads a `mode`
  attribute (`kFollowMode` appears only in `src/core/ChordTrack.cpp`).
* Writers unchanged: `toElement()`/`saveSettings()`/`toXml()` (`src/core/ChordTrack.cpp:347-353`)
  still emit `off`/`chord`/`scale` only, so every saved project round-trips as before.
* `ChordTrack::followedKey()` and `include/ChordFollow.h` (the audio-thread read) are not
  touched; `setFollow()` and the `MaxFollowers` bound are not touched.
* No control command, no undo record and no save-format change: `chord.follow_set` still
  records its own one action checkpoint, and this fix only changes what the loader accepts.
* `docs/qwen-fixes-2026-10/cluster-new-p16-317.md` fixed `fromXml()` in the same file;
  that path delegates to `loadSettings()` and therefore inherits this rule (its snapshot is
  written by `toXml()`, which never emits an unknown mode).

## Test matrix

| path | inputs | assertion |
|---|---|---|
| normal | `<follow track="3" mode="scale"/>` and `<follow track="5" mode="chord"/>` | Scale / Chord followers |
| failure | `<follow track="1" mode="scal"/>` | `followers()` empty and `followOf(1) == Off` |
| failure with neighbours | `scale`(3), `loud`(1), `chord?`(3), `chord`(5) | two followers; track 3 keeps Scale (a skipped element does not overwrite it); track 1 absent |
| absent attribute (legacy) | `<follow track="9"/>` | one follower, mode Chord - the documented default, unchanged |
| exhaustion | `MaxFollowers` is enforced by `setFollow()`; a skipped element is never passed to it | no new bound; the existing bound is untouched |
| audio thread | `followedKey()`/play path not modified; the helper runs on the loader thread only | no allocation, lock, wait or log added |
| platforms | plain C++20 and the Qt Core classes already used in this file (QDom, QString) | no new API, nothing Qt-6-only |

## Regression test

`tests/src/core/ChordTrackTest.cpp:395-432`, `unknownFollowerModesAreSkipped()` (slot starts
at line 401). It uses literal XML strings only: no clock, sleep, thread, file or engine
state. The pre-fix failure is the first assertion, `tests/src/core/ChordTrackTest.cpp:408`.

## Commands and exit codes

Every log is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-318.r1/logs`. The branch is
`bugs/qwen-new-p16-318`; the fix commit is `0758593226` (product, test and this report), followed
by `beed42014d` (a line-reference correction in this report only).

| step | command | exit | log |
|---|---|---|---|
| harness sanity build, no test yet | `cmake --build build --target ChordTrackTest --parallel 4` | 0 | `build-0-pretest.log` |
| harness sanity run, no test yet | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | 0 | `test-0-baseline.log` |
| RED build, test added, product unfixed | `cmake --build build --target ChordTrackTest --parallel 4` | 0 | `build-1-red.log` |
| RED run, product unfixed | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **8** (1/1 failed) | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene ChordTrackTest --parallel 4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **0** (1/1 passed) | `test-2-green.log` |
| new slot run directly | `cd build/tests && ./ChordTrackTest unknownFollowerModesAreSkipped` | **0** (3 passed) | `test-4-newtest-slot.log` |
| family build | `cmake --build build --target ChordDetectTest ChordProgressionTest ControlChordCommandsTest ControlChordWriteTest --parallel 4` | 0 | `build-3-family.log` |
| family run | `cd build/tests && ctest -R '^(ChordTrackTest\|ChordDetectTest\|ChordProgressionTest\|ControlChordCommandsTest\|ControlChordWriteTest)$' --output-on-failure` | **0** (5/5 passed) | `test-3-family.log` |
| 4b patch generated | `git diff -- src/core/ChordTrack.cpp > $LOGS/fix.patch` | 0 | `fix.patch` |
| 4b product change reverted | `git apply -R $LOGS/fix.patch` | 0 | - |
| 4b RED build | `cmake --build build --target zene ChordTrackTest --parallel 4` | 0 | `build-4-4b-red.log` |
| 4b RED run, fix reverted | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **8** (1/1 failed) | `test-5-4b-red.log` |
| 4b patch restored | `git apply $LOGS/fix.patch` | 0 | - |
| 4b GREEN build | `cmake --build build --target zene ChordTrackTest --parallel 4` | 0 | `build-5-4b-green.log` |
| 4b GREEN run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **0** (1/1 passed) | `test-6-4b-green.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (8/8 rows PASS) | `feature-1.log` |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-318` | **0** (RESULT: PASS) | `submit-1.log`, re-run on the committed state in `submit-2.log` (also exit 0) |

The RED assertion was the bug itself:

```
FAIL!  : ChordTrackTest::unknownFollowerModesAreSkipped() 'track.followers().empty()' returned FALSE. (an unknown follower mode became the default and made the track follow)
   Loc: [../../tests/src/core/ChordTrackTest.cpp(408)]
Totals: 18 passed, 1 failed, 0 skipped, 0 blacklisted, 496ms
```

`fix.patch` is byte-identical to the committed product hunk (`git diff -- src/core/ChordTrack.cpp`,
checked with `cmp`). `build-4-4b-red.log` shows `core/ChordTrack.cpp.o` recompiled for
`lmmsobjs` in the reverted state, and `ChordTrackTest` links `lmmsobjs`, so the RED run really
ran the unfixed code.

## Round 2 (send-back: the proof manifest's hash)

The product code, the test and this report are unchanged in behaviour: round 2 re-ran the whole
RED/GREEN proof on top of commit `0758593226` and rewrote the proof manifest in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-318.r2/logs/proof.json`.

Cause of the send-back: the round-1 manifest's log artifact for `test-2-green.log` carried the
sha256 `...d23ee009` while the file hashes to
`21d4601211e027ae255feca406cb0945a704c12039eed72f2fbdcd75323ee009` (five characters of the hex
were dropped when the value was typed by hand). Every hash in the round-2 manifest was produced
by `sha256sum` from the file itself, not retyped, and only artifacts that exist are listed.

Round-2 commands, all logged in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-318.r2/logs`
(the fix is now committed, so `fix.patch` is generated from the commit that introduced it):

| step | command | exit | log |
|---|---|---|---|
| 4b patch generated | `git diff 0758593226^ 0758593226 -- src/core/ChordTrack.cpp > $LOGS/fix.patch` | 0 | `fix.patch` |
| 4b revert-apply check | `git apply -R --check $LOGS/fix.patch` | 0 | - |
| 4b product change reverted | `git apply -R $LOGS/fix.patch` (`git diff --stat`: 8 insertions, 22 deletions) | 0 | - |
| 4b RED build | `cmake --build build --target zene ChordTrackTest --parallel 4` | 0 | `build-1-red.log` |
| 4b RED run, fix reverted | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **8** (1/1 failed) | `test-1-red.log` |
| 4b patch restored | `git apply $LOGS/fix.patch` (`git status --short`: empty) | 0 | - |
| 4b GREEN build | `cmake --build build --target zene ChordTrackTest --parallel 4` | 0 | `build-2-green.log` |
| 4b GREEN run | `cd build/tests && ctest -R '^ChordTrackTest$' --output-on-failure` | **0** (1/1 passed) | `test-2-green.log` |
| affected family | `cd build/tests && ctest -R '^(ChordTrackTest\|ChordDetectTest\|ChordProgressionTest\|ControlChordCommandsTest\|ControlChordWriteTest)$' --output-on-failure` | **0** (5/5 passed) | `test-3-family.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** (8/8 rows PASS) | `feature-1.log` |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-318` | **0** (RESULT: PASS) | `submit-1.log` |

Round-2 RED assertion, identical to round 1:

```
FAIL!  : ChordTrackTest::unknownFollowerModesAreSkipped() 'track.followers().empty()' returned FALSE. (an unknown follower mode became the default and made the track follow)
   Loc: [../../tests/src/core/ChordTrackTest.cpp(408)]
Totals: 18 passed, 1 failed, 0 skipped, 0 blacklisted, 516ms
```

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it.**
  4b reverted: `build-4-4b-red.log` exit 0, `test-5-4b-red.log` exit **8** with the
  assertion above. 4b restored: `build-5-4b-green.log` exit 0, `test-6-4b-green.log` exit
  **0**. The same pair without the 4b revert dance is `test-1-red.log` exit **8** and
  `test-2-green.log` exit **0**.
* **The test is deterministic: no wall-clock timing, sleeps or races.** Its only inputs are
  three literal XML strings fed to `ChordTrack::loadSettings()`; the object under test is a
  plain value with no engine, timer or thread, and `QTEST_GUILESS_MAIN` runs it without a
  GUI loop. No time, random or external state is read.
* **The fix is at the cause and complete.** The cause is the discarded
  `followModeFromName()` result in `loadSettings()`; the check now lives in
  `followFromElement()` (`src/core/ChordTrack.cpp:426-439`) and covers BOTH values of the
  element (mode and the pre-existing track-number rule, which is preserved). Callers and
  siblings: the only other caller of `followModeFromName` on the product side is
  `chord.follow_set` (`src/core/ControlCommandsChordEdit.cpp:207-211`), which already used
  the absent-default / present-refuse rule and is unchanged; the writer (`toElement()`) and
  the audio read (`followedKey()`) are untouched, so no other consumer of the mode changes.
* **No collateral damage.** An absent `mode` still yields a Chord follower (pinned by the
  third block of the new test), every `off`/`chord`/`scale` element loads exactly as before,
  and `MaxFollowers`/`setFollow()` are unchanged, so no legitimate caller that
  relies on the bound is affected. The five chord-family tests
  (`ChordTrackTest`, `ChordDetectTest`, `ChordProgressionTest`, `ControlChordCommandsTest`,
  `ControlChordWriteTest`) pass 5/5 after the fix (`test-3-family.log` exit 0), the gates are
  8/8 PASS, and `Song` save/load is untouched (the element is still written only when the
  track is non-empty). The one behaviour that changes is the reported one: a file with a
  mode this build cannot read no longer invents a Chord follower for that track.
* **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and
  the pre-fix RED runs above reproduce the reported behaviour on this branch.

## Other findings

* `docs/CHORD-TRACK.md` (§6a) documents the `<follow track="<id>" mode="chord|scale"/>`
  format but not what the loader does with a mode it cannot read. That is documentation,
  not behaviour; left alone here to keep the diff to the reported bug.
