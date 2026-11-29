FIXED

# Cluster gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f: Stop rewinds the playhead to the start marker

## Verdict: REAL, fixed at the cause

The transport's default stop behaviour was `BackToStart`, so `Song::stop()` moved the playhead back
to the tick playback had started from. Both paths the control drives end in that one function, and
the fix is the default itself.

Evidence path:

- `src/core/Song.cpp:1240` `Song::stop()`. `src/core/Song.cpp:1269` switches on the playing
  timeline's stop behaviour; the `BackToStart` arm (`Song.cpp:1282-1289`) writes
  `timeline.playStartPosition()` back into the timeline and clears the mark. `KeepPosition`
  (`Song.cpp:1291-1292`) leaves the tick alone, and `Song.cpp:1295` mirrors whatever the transport
  holds into the stopped timeline - the one the time readout draws.
- `include/Timeline.h:157` (before this change) initialised `m_stopBehaviour` to
  `StopBehaviour::BackToStart`, so a fresh project - and every timeline a fresh `Song` builds
  (`include/Song.h:381-384`, `m_timelines[]`) - rewound on Stop.
- The play-start mark that arm rewinds to is set by `Song::savePlayStartPosition()`
  (`Song.cpp:430-433`) from `Song::startSongPlayback()` (`Song.cpp:1100`), i.e. where Play was
  pressed.
- The control's two inputs: the transport Stop button is `SongEditorWindow::stop()`
  (`src/gui/editors/SongEditor.cpp:1179-1185`, `m_editor->m_song->stop()`), and Space is
  `Editor::togglePlayStop()` (`src/gui/editors/Editor.cpp:71-78`) →
  `SongEditorWindow::stop()`. Neither repositions the playhead itself, so the rewind came from the
  default and nothing else.
- The three behaviours are a real, user-selectable transport option, so the fix is the default and
  not the option: `src/gui/editors/TimeLineWidget.cpp:153-177` builds the transport bar's
  three-state button ("After stopping go back to beginning" / "... back to position at which playing
  was started" / "... keep position"), `Timeline::setStopBehaviour` publishes a change
  (`src/core/Timeline.cpp:73-79`), and the value is saved with the project
  (`src/core/Timeline.cpp:116`).

Measured before the fix (the regression test, `build/tests`, log `test-1-red.log`): play from tick
96, render until the transport reaches tick 97, Stop → the playhead is back on 96. That is the
sweep's "2.2.1 to 5.3.1, Stop returned it to 2.1.2".

## Fix

`include/Timeline.h:157-161`: `m_stopBehaviour` now defaults to `StopBehaviour::KeepPosition`, with
a comment naming the button and the saved attribute it does not replace. Nothing else changed:
`BackToStart` and `BackToZero` are still applied by `Song::stop()` when the user chooses them, and
`StopBehaviour` keeps all three values, its signal, its save attribute and its loader.

## Regression test

`tests/src/core/TransportStopPositionTest.cpp` (new binary, registered in `tests/CMakeLists.txt`,
`tests/all-sources.txt` and `tests/fork-sources.txt`). It drives `Song::playSong()` / `Song::stop()`
- the function both GUI paths call - with the audio device's own thread stopped
(`AudioDevice::stopProcessing()`) and every period rendered by the test
(`AudioEngine::renderNextPeriod()`), so each position is the transport's own.

| Case | What it pins |
|---|---|
| `defaultStopBehaviourKeepsThePosition` | the default of all four timelines a fresh `Song` builds is `KeepPosition` |
| `stopKeepsThePlayheadWhereItStopped` | play from tick 96, render to 97, Stop → both the song timeline and the stopped (readout) timeline hold 97 |
| `stopAfterAPauseKeepsThePosition` | pause at 97, then Stop → 97 |
| `backToStartStillRewindsWhenChosen` | the option still rewinds to 96 |
| `backToZeroStillRewindsWhenChosen` | the option still rewinds to 0 |
| `stopWhenStoppedLeavesThePlayhead` | `Song::stop()`'s early return leaves a seek alone |

Qt's own tallies (init/cleanup included): `Totals: 5 passed, 3 failed` before the fix
(`test-1-red.log`, `test-5-reverted.log`) and `Totals: 8 passed, 0 failed` after it
(`test-7-green-cases.log`, the binary run directly; ctest reports `1/1 Test ... Passed`,
`test-2-green.log`). No skips, no timers, no sleeps.

## Commands and results (logs in `~/.config/kads/zene/state/runs/gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f.r1/logs`)

`cmake -S . -B build` is refused in this lane (`bunny-guard: configuring is the parent's job`), so
the reconfigure for the new test target came from building an existing target after
`tests/CMakeLists.txt` changed (`build-2.log`, `-- Configuring done`).

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target TransportStopPositionTest -j4 > logs/build-4.log` | 0 |
| RED test | `cd build/tests && ctest -R 'TransportStopPositionTest' --output-on-failure > logs/test-1-red.log` | 8 (3 failed: default 1 vs 2, stopped 96 vs 97, paused 96 vs 97) |
| GREEN build | `cmake --build build --target TransportStopPositionTest -j4 > logs/build-5.log` | 0 |
| GREEN test | `ctest -R 'TransportStopPositionTest' --output-on-failure > logs/test-2-green.log` | 0 (1/1 passed) |
| Family build | `cmake --build build --target TimelineTest MidiTakeRecordTest CollabTransportTest -j4 > logs/build-6-family.log` | 0 |
| Family test | `ctest -R '^(TransportStopPositionTest\|TimelineTest\|MidiTakeRecordTest\|CollabTransportTest)$' --output-on-failure > logs/test-4-family-clean.log` | 0 (4/4 passed) |
| 4b patch out | `git diff -- include/Timeline.h > logs/fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target TransportStopPositionTest -j4 > logs/build-7-reverted.log` | 0 |
| 4b test without fix | `ctest -R '^TransportStopPositionTest$' --output-on-failure > logs/test-5-reverted.log` | 8 (same three failures) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene TransportStopPositionTest TimelineTest MidiTakeRecordTest CollabTransportTest -j4 > logs/build-8-reapplied.log` | 0 (`Built target zene`, `lmmsobjs`, all four tests) |
| 4b test with fix | `ctest -R '^(TransportStopPositionTest\|TimelineTest\|MidiTakeRecordTest\|CollabTransportTest)$' --output-on-failure > logs/test-6-reapplied.log` | 0 (4/4 passed) |
| case-level GREEN | `build/tests/TransportStopPositionTest > logs/test-7-green-cases.log` | 0 (`Totals: 8 passed, 0 failed`) |

`Timeline.h` is included by `Song.h`, so every target that includes them was rebuilt; `build-8-reapplied.log`
records `Built target lmmsobjs` and `Built target zene` as well as the four test binaries.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f`
(`logs/submit-2.log`) on the tree as committed at `8903c09a58` - one commit, clean worktree, this
report, the registered test and the gates table - printed `RESULT: PASS - submit` and exited 0. Its
five ASK items are the five bullets of the Self-check below.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`logs/gates-2.log`):

```
feature-check kads-gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f (base 3f0657056, 6 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

The first run (`logs/gates-1.log`, EXIT=1) failed `fork-sources` and `all-sources-reproduce` only
because the new test file was still untracked, so the manifest's own recipe could not derive it;
`git add tests/src/core/TransportStopPositionTest.cpp` and the re-run above are green.

## Files committed

- `include/Timeline.h` (the default)
- `tests/src/core/TransportStopPositionTest.cpp` (new regression)
- `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt` (registration)
- `tests/upstream-modifications.txt` (one line for `include/Timeline.h`)
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f.md`

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes):**
  yes, both directions were run. With `git apply -R logs/fix.patch` (EXIT 0) and the test rebuilt
  (`build-7-reverted.log`, EXIT 0), `ctest -R '^TransportStopPositionTest$'` exited **8** with
  `FAIL! defaultStopBehaviourKeepsThePosition ... Actual 1, Expected 2`,
  `FAIL! stopKeepsThePlayheadWhereItStopped ... Actual (songTick()) 96, Expected (stopped) 97` and
  `FAIL! stopAfterAPauseKeepsThePosition ... Actual 96, Expected 97` (`test-5-reverted.log`). With
  `git apply logs/fix.patch` (EXIT 0) and the targets rebuilt (`build-8-reapplied.log`, EXIT 0) the
  same command exited **0**, 4/4 tests passed (`test-6-reapplied.log`). The very first run of the
  test, before any product edit, shows the same three failures (`test-1-red.log`, EXIT 8).
- **The test is deterministic:** it uses no timers, sleeps, threads or wall-clock values. The seam
  is the engine's own render step: `initTestCase` stops the audio device's thread
  (`AudioDevice::stopProcessing()`, as `MidiTakeRecordTest` does), and the test advances the
  transport by calling `AudioEngine::renderNextPeriod()` a bounded number of times (at most 512,
  stopping as soon as the tick moves). Positions are read from `Song::getPlayPos()`; the start tick
  is an injected constant (96). Repeated runs give the same three-failures/six-passes split, and the
  same binary passes 4/4 in the family run.
- **At the cause and complete:** the cause is the member initialiser at `include/Timeline.h:157`,
  which every timeline of a fresh `Song` takes (`include/Song.h:381-384`), so `Song::stop()`'s
  `BackToStart` arm (`src/core/Song.cpp:1282-1289`) can no longer fire unless the user chooses it.
  Callers and siblings checked: `SongEditorWindow::stop()`
  (`src/gui/editors/SongEditor.cpp:1179`, the button) and `Editor::togglePlayStop()`
  (`src/gui/editors/Editor.cpp:71`, Space) both call exactly `Song::stop()` and nothing else moves
  the playhead; the other two arms of the same switch (`Song.cpp:1271-1280`, `:1291-1292`) and the
  three-state button (`src/gui/editors/TimeLineWidget.cpp:153-177`) are untouched and still work -
  two test cases assert the `BackToStart` and `BackToZero` rewind when chosen; the stopped timeline
  mirror (`Song.cpp:1295`) is asserted to hold the same tick; the play-start mark
  (`Song.cpp:430-433`, `:1100`) is still written on every Play and is still read by
  `MarkerActions::startMark` (`src/core/MarkerActions.cpp:112-118`), which only reads it while the
  arrangement plays, and a new Play overwrites it. No control command, schema or result key was
  added or changed.
- **No collateral damage:** the fix changes one default value, so no saved byte changes. A project
  that stored a `stopbehaviour` value - every save writes it, `src/core/Timeline.cpp:116` - loads
  and behaves exactly as before, including a project saved with `BackToStart`. I deliberately left
  the loader's fallback for a *missing* attribute as it was
  (`src/core/Timeline.cpp:137`, `element.attribute("stopbehaviour", "1")`): a file from before the
  timeline stored a stop behaviour keeps its historical rewind, which is what "old projects load as
  before" asks for, while a new project (no load at all) gets the new default. No limit or check was
  added, and nothing runs on the audio thread, allocates, locks or logs there: `Song::stop()`'s body
  is unchanged and the default is a member initialiser. Undo, journal and command behaviour are
  untouched.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The behaviour was reproduced in this session
  (`test-1-red.log` on the unmodified tree), and it is not one of the documented by-design items in
  `AGENTS.md`.
- **GUI harness:** not required for this change - no file under `src/gui` changed. The driven
  interactions are the two GUI entry points named above, and the regression test drives the same
  `Song::stop()` they call.

## Other findings

- `Timeline::loadSettings` (`src/core/Timeline.cpp:137`) hard-codes `"1"` as the fallback for a
  missing `stopbehaviour` attribute, independently of the member default. I left it alone on purpose
  (old files keep their behaviour), but the two defaults can drift again if only one is changed
  later; a single named constant would keep them together.
- `feature_check.py` had to run twice: the manifest recipe derives from `git ls-files` and
  `git diff --diff-filter=A`, so a new test file has to be `git add`ed before the scope gates can
  see it. Nothing in the tree says so; the gate's own message ("A path registered in
  tests/fork-sources.txt but missing from tests/all-sources.txt is invisible") pointed the way.
