FIXED

# cluster testfix-NoteEditingCommandsTest — the test trusted the transport to rewind on Stop

## Verdict: REAL (a defect in the test), fixed at the cause

`NoteEditingCommandsTest::aMutedNoteIsKeptButNotPlayed` pressed Play a second time and assumed the
transport had rewound on the `song->stop()` before it. The train branch no longer rewinds:

- `include/Timeline.h:157` on this branch: `StopBehaviour m_stopBehaviour = StopBehaviour::BackToStart;` —
  and `src/core/Song.cpp:1291` makes `Song::stop()` send the play head back to where playback began.
- The train spends that default: `include/Timeline.h` in `c3ad2945a7` (050/m0-train-57) adds
  `static constexpr StopBehaviour DefaultStopBehaviour = StopBehaviour::KeepPosition;` and
  `src/core/Timeline.cpp` makes a `<timeline>` without `stopbehaviour` load that same value. `Song::stop()`
  then hits `case Timeline::StopBehaviour::KeepPosition: break;` (`src/core/Song.cpp:1301`) and leaves the
  head where the pass halted.

With the head kept, the second pass starts where the muted pass stopped — past the end of the fixture's
96-tick clip — so `InstrumentTrack::play()` finds no clip in range (`src/tracks/InstrumentTrack.cpp:1005`,
`clips.size() == 0`), no note starts, and the case fails on `QVERIFY2(played, "the unmuted note never started")`.
The note at the clip's start is correct; the test's assumption about `stop()` was not. This is the same
product change the train already repaired other tests for ("Seek to the start of the automation ramp in
EngineRenderBenchmarkTest after stopping the transport, which now retains its position", `f70c3e4a29`).

## Evidence that this is the reported failure

The patrol's artefact is still on disk, and it fails deterministically today (4 of 4 runs):

```
$ cd <log folder> && QT_QPA_PLATFORM=offscreen \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/zene-cachyos/build/tests/NoteEditingCommandsTest
FAIL!  : NoteEditingCommandsTest::aMutedNoteIsKeptButNotPlayed() 'played' returned FALSE. (the unmuted note never started)
   Loc: [.../zene-cachyos/tests/src/core/NoteEditingCommandsTest.cpp(310)]
Totals: 19 passed, 1 failed, 0 skipped, 0 blacklisted, 907ms
EXIT=1
```

That binary is the train tree's, linked 2026-11-30 08:39, while that tree was on `050/m0-train-57`
(`git -C zene-cachyos reflog --date=iso`):

```
34b5e30a24 HEAD@{2026-11-30 09:01:28 +0000}: checkout: moving from 050/m0-train-57 to 34b5e30a245fd42db92770b54f8079204dad0a45
c3ad2945a7 HEAD@{2026-11-30 08:29:47 +0000}: cherry-pick: fix(train-repair): ... (the train-57 tip)
```

The same test, rebuilt from this branch's source (`34b5e30a24`, the commit the train was rolled back to),
passes — including with the `tripleoscillator` module built so the fixture's instrument really loads:

```
$ cd build/tests && ctest -R '^NoteEditingCommandsTest$' --output-on-failure
1/1 Test #339: NoteEditingCommandsTest ..........   Passed    4.01 sec
100% tests passed out of 1
EXIT=0
```

`git diff --stat 34b5e30a24 c3ad2945a7 -- include/Timeline.h src/core/Timeline.cpp` is the transport change;
`git diff --stat 050/m0-train-55 050/m0-train-56 -- src/tracks/ include/Note.h src/core/NotePlayHandle.cpp
src/core/AudioEngine.cpp` is empty, so this is not a note-code regression on the train line — it is the test's
assumption breaking on the new transport default.

## The fix

`tests/src/core/NoteEditingCommandsTest.cpp` only — no product file changed, so nothing on the audio thread,
no new control command, and undo is untouched.

- New `playFromClipStart()`: `setPlayPos(clip start, Song::PlayMode::Song)` then `playSong()`. The pass no
  longer depends on what `stop()` does with the head. The seek names the `Song` timeline because the transport
  keeps one position per play mode and a stopped song is in `None`.
- `aMutedNoteIsKeptButNotPlayed` uses it for both passes, and between them it sets the head to tick 240 — past
  the fixture note's end at 96, i.e. where a KeepPosition stop leaves it — so the case now pins the contract:
  the pass starts where the test says, not where the last one halted.
- `thePlayLoopSendsAControllerWhenItChanges` starts its pass through it too.
- The two inline period loops became `rendersANote(periods)` (period by period, no wall clock, no sleep, and
  it now holds the play-handle scan that `anyNotePlaying()` used to; that helper had no other caller and is
  gone). Every assertion is unchanged.
- The file is a fork source at the file-length gate's limit (`tests/file-length-gate.sh`: 500 code lines), so
  the change is also net -1 code line (500 → 499). The gate is untouched.

Test matrix (deterministic — period counts, no sleeps, no wall clock):

| Path | Case | Expected |
| --- | --- | --- |
| normal | pass from the clip's start, note audible | note starts (both halves of `aMutedNoteIsKeptButNotPlayed`, `thePlayLoopSendsAControllerWhenItChanges`) |
| failure (the report) | head set past the clip's end, where a KeepPosition stop leaves it, then play | the seek puts the pass at the clip start and the note starts; without the seek the case FAILS (test-22) |
| exhaustion | a pass that never reaches the note | bounded at 32 periods, then the case fails — no unbounded wait |
| reconfiguration | any `stopbehaviour` the project carries (`BackToZero`, `BackToStart`, `KeepPosition`) | same result: the test seeks, `stop()` no longer decides |
| audio thread | test-only change | no product code touched; the loops drive `renderNextPeriod()` from the test thread as before |
| platforms | C++20, Qt 5 and Qt 6 | existing public API only (`Song::setPlayPos`, `Song::getPlayPos`, `Song::PlayMode`); no Qt-6-only call; `-Werror` build clean |

## Commands and EXIT codes (logs in `.../testfix-NoteEditingCommandsTest.r1/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build (pre-change) | `cmake --build build --target zene NoteEditingCommandsTest -j4` | 0 | build-1.log |
| run (pre-change) | `ctest -R '^NoteEditingCommandsTest$' --output-on-failure` (cwd `build/tests`) | 0 | test-1.log |
| the train's artefact | `QT_QPA_PLATFORM=offscreen <zene-cachyos>/build/tests/NoteEditingCommandsTest` | 1 | test-6-train-binary.log, test-9-train-binary-run1..3.log |
| the same, one case only | `… NoteEditingCommandsTest aMutedNoteIsKeptButNotPlayed` | 1 | test-10-train-single.log |
| file-length gate after the change | `bash tests/file-length-gate.sh --check` | 0 | file-length-check-2.log (first attempt at the old size: file-length-check-1.log, EXIT 1) |
| GREEN | build, then `ctest -R '^NoteEditingCommandsTest$'` | build 0 / ctest 0 | build-11-green.log, test-21-green.log |
| 4b reverse | `git apply -R logs/fix.patch` (exit 0) → build → `ctest -R '^NoteEditingCommandsTest$'` | build 0 / ctest 8 | build-12-4b-red.log, test-22-4b-red.log |
| 4b forward | `git apply logs/fix.patch` (exit 0) → build → `ctest -R '^NoteEditingCommandsTest$'` | build 0 / ctest 0 | build-13-4b-green.log, test-23-4b-green.log |
| family | `ctest -R '^(NoteEditingCommandsTest\|NoteEditRangeTest\|NoteShapeValidationTest\|NoteNoOpEditUndoStepTest\|TrackKeyNamesLoadTest)$'` | 0 (5/5) | test-24-family.log; the targets were built in build-8-family.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | gates-2.log |

`fix.patch` is the red→green diff of the one file this fix changes — the seek line in `playFromClipStart()`
(one line, `logs/note-editing-red.cpp` vs `logs/note-editing-green.cpp`). It is a test-only fix, so the
`git diff -- <product files>` of the procedure is empty by construction; the patch, both apply commands and
their EXIT codes are the record above.

The reverse apply reproduces the reported failure exactly (`test-22-4b-red.log`, EXIT 8, the same message the
train's binary prints):

```
FAIL!  : NoteEditingCommandsTest::aMutedNoteIsKeptButNotPlayed() 'played' returned FALSE. (the unmuted note never started)
Totals: 19 passed, 1 failed, 0 skipped, 0 blacklisted, 589ms
```

An earlier attempt at this proof did not fail, and that is worth recording: with the seek removed but the
`stop()` left inside the helper, `Song::stop()` rewound on this branch and hid the injected head
(`build-10-4b-red.log` / `test-20-4b-red.log`, EXIT 0). The fix moved the stop out of the helper, which is why
the proof below is honest.

## Self-check

Answers to the submit check's five ASK items, in its order:

1. **The regression test fails with the change reverted and passes with it.** The change is test-only (no
   product file), so "reverted" means `git apply -R logs/fix.patch`, which removes the one seek line:
   `ctest -R '^NoteEditingCommandsTest$'` then exits **8** (`test-22-4b-red.log`, failure
   `aMutedNoteIsKeptButNotPlayed`: "the unmuted note never started"), and after `git apply logs/fix.patch`
   it exits **0** (`test-23-4b-green.log`). Build both times: EXIT 0 (`build-12-4b-red.log`,
   `build-13-4b-green.log`). Before that cycle the same pair held with the fix in place (`test-21-green.log`,
   EXIT 0).
2. **Deterministic, no clock, no sleeps, no races.** The wait is a count of render periods
   (`rendersANote(32)`), never a duration; the state the case depends on is injected with
   `Song::setPlayPos(240, Song::PlayMode::Song)` — the head a KeepPosition stop leaves, past the fixture
   note's end at 96 — and the pass is driven from the test thread by `renderNextPeriod()` after
   `initTestCase` called `audioDev()->stopProcessing()`, so no audio thread runs during the case.
3. **At the cause and complete.** Both render-based cases in the file now start their pass through the one
   helper `playFromClipStart()`; the two inline period loops and `anyNotePlaying()` (whose only caller was
   that loop) are folded into `rendersANote()`, so no second path is left that still trusts `stop()`. The
   sibling note tests pass: `NoteEditRangeTest`, `NoteShapeValidationTest`, `NoteNoOpEditUndoStepTest`,
   `TrackKeyNamesLoadTest`, 5/5, EXIT 0 (`test-24-family.log`).
4. **No collateral damage.** No product file changed at all, so project loading, saved files, limits and the
   command layer are untouched and the `ControlCommandsSnapshot` canary cannot move. The one limit in reach —
   the file-length ratchet — does not reject this file: it measures 499 code lines against the 500 limit
   (`bash tests/file-length-gate.sh --check`, EXIT 0, `file-length-check-2.log`; the first attempt measured
   519 and was trimmed rather than re-anchored, `file-length-check-1.log` EXIT 1).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is `FIXED`. The behaviour that made the
   train's binary fail is a real product change (`gui-1129`, `include/Timeline.h` in `c3ad2945a7`:
   `DefaultStopBehaviour = KeepPosition`; `Song::stop()` then `break`s at `src/core/Song.cpp:1301`), and the
   test now passes under it instead of depending on the old default (`include/Timeline.h:157` here:
   `BackToStart`).

- `REAL` — the failing artefact is the train's own binary, built from `c3ad2945a7` where
  `Timeline::DefaultStopBehaviour` is `KeepPosition`; it fails 4/4 today, both as a whole run and as a
  single-case run.
- No skip, no `QEXPECT_FAIL`, no assertion removed or weakened — the mute case only gained the injected head
  and the seek.
- Registration: the file is already a fork source (`tests/fork-sources.txt:2980`), so no list changed.
- Gates: `feature_check.py` prints `RESULT: PASS` (gates-2.log) — every row, complexity and file-length
  included.

## Other findings (not fixed here)

- `./NoteEditingCommandsTest -repeat 2` fails `theClipboardCopiesCutsPastesAndDuplicates` at
  `tests/src/core/NoteEditingCommandsTest.cpp:502`: the note clipboard is documented process-lifetime state
  (`src/core/ControlCommandsNoteClipboard.cpp:39`), so the second pass finds `note.paste` succeeding where the
  case expects `NotFound` (EXIT 1, `test-25-repeat-final.log`, and the same defect before this fix in
  `test-18-repeat-after-fix.log`). Test-isolation defect, not the reported failure (ctest runs the binary once,
  and the registration is a single `add_test`); closing it needs a product seam to clear the clipboard.
- `include/Timeline.h` on this branch still defaults a fresh timeline to `BackToStart` while the train's
  `gui-1129` makes it `KeepPosition`; any other test that stops and plays again without seeking will need the
  same treatment when that lands. This file no longer does.
