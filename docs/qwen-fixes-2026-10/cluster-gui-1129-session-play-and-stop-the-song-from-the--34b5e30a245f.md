FIXED

# Cluster gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f: Stop rewinds the playhead to the start marker

## Verdict: REAL, fixed at the cause

Round 1 changed the default a fresh `Song` starts with. The review was right that this did not reach
the path a person actually takes: File ▸ New loads the shipped factory template, and the template's
`<timeline>` stores no `stopbehaviour`, which `Timeline::loadSettings` turned into `BackToStart`.
Round 2 fixes that loader fallback, so a new GUI project keeps the stopped position while a stored
setting is still honoured.

Evidence path (line numbers as the tree stands now):

- `src/core/Song.cpp:1918-1937` `Song::createNewProject()`: the user's `default.mpt` if it exists,
  else `factoryProjectsDir() + "templates/default.mpt"`; `Song::createNewProjectFromTemplate()`
  (`Song.cpp:1987-1993`) loads it through `Song::loadProject()`.
- `data/projects/templates/default.mpt:64`: `<timeline lp1pos="192" lp0pos="0" lpstate="0"/>` - the
  shipped template stores no stop behaviour at all.
- `src/core/Song.cpp:2241`: the load walk asks `restoreNamedSection()` and then
  `restoreGuiSection()`; `Song::restoreGuiSection()` (`Song.cpp:3015-3046`) answers false when
  `gui::getGUI()` is null and restores the timeline at `Song.cpp:3042-3046`
  (`getTimeline(PlayMode::Song).restoreState(element)`). **This is why the core regression could
  not see the defect: without a GUI the element is never restored, so the timeline keeps its member
  default.**
- `src/core/Timeline.cpp:130-143` `Timeline::loadSettings()`: `element.attribute("stopbehaviour",
  "1")` before this round - a missing attribute meant `BackToStart`.
- `src/core/Song.cpp:1240` `Song::stop()`, switch at `:1269-1293`: the `BackToStart` arm
  (`:1282-1289`) writes the play-start mark back into the timeline, `KeepPosition` (`:1291-1292`)
  leaves it alone, and `:1295` mirrors the tick into the stopped timeline the time readout draws.
- The two inputs the sweep drove: `SongEditorWindow::stop()` (`src/gui/editors/SongEditor.cpp:1179`)
  and Space through `Editor::togglePlayStop()` (`src/gui/editors/Editor.cpp:71-78`); File ▸ New and
  the toolbar's New dispatch `project.new` (`src/gui/MainWindow.cpp:983-990`), whose handler calls
  `Song::createNewProject()` (`src/core/ControlCommandsProjectLifecycle.cpp:280-283`).

Reproduced before the fix, through the GUI path the review named: a new project from the shipped
template came back as `BackToStart` and Stop put the playhead back on the tick playback started from
(`test-3-reverted.log`: `Actual 1, Expected 2` and `songTick() 96, stopped 97`).

## Fix

One default, in one place, used by both readers of it:

- `include/Timeline.h:48-53`: `static constexpr StopBehaviour DefaultStopBehaviour = StopBehaviour::KeepPosition;`
  - the behaviour of a timeline that has never stored one.
- `include/Timeline.h:168`: `m_stopBehaviour = DefaultStopBehaviour` (round 1 set the value here;
  it now names the shared constant).
- `src/core/Timeline.cpp:137-143`: `loadSettings()` falls back to `DefaultStopBehaviour` instead of
  the hard-coded `"1"`, so a template or project whose `<timeline>` stores no `stopbehaviour` gets
  the product default, while `BackToStart` / `BackToZero` / `KeepPosition` a save wrote are honoured
  exactly as before. `saveSettings()` (`Timeline.cpp:116`) still writes the value, so this build's
  own files stay explicit.

Nothing else changed: `Song::stop()`'s switch, the play-start mark, the stopped-timeline mirror, the
transport bar's three-state button (`src/gui/editors/TimeLineWidget.cpp:153-177`), the save format
and every control command are untouched. The shipped templates are untouched too - the loader is the
single place that decides a missing value, which also covers a user's own old `default.mpt`.

## Regression tests

**Core** - `tests/src/core/TransportStopPositionTest.cpp` (round 1, unchanged): six cases driving
`Song::playSong()` / `Song::stop()` with the device thread stopped, including the two opt-in rewind
behaviours and a stop on a stopped transport.

**GUI** - `tests/src/gui/NewProjectStopBehaviourTest.cpp` (new this round): builds the real
application over a throwaway home (`guitest::startGui`), so `Song::restoreGuiSection()` claims the
template's `<timeline>` the way the product does, and drives the arranger's own Play action and Stop
button (`Editor` names the toolbar widget `stopButton`).

| Case | What it pins |
|---|---|
| `aNewProjectFromTheShippedTemplateKeepsTheStoppedPosition` | File ▸ New (`project.new`) loads the shipped template (its loop end 192 is the template's), the restored transport is `KeepPosition`, and Play→Stop from tick 96 keeps 97 in both timelines |
| `aSavedStopBehaviourIsHonoured` | a template whose `<timeline>` says `stopbehaviour="1"` restores `BackToStart` and Stop still rewinds to the play start |
| `aUserTemplateWithoutTheAttributeKeepsThePosition` | a user `default.mpt` with no attribute (`createNewProject()`'s first choice) takes the default and keeps the stopped position; the file is removed again |

Determinism: no timers, sleeps or threads. The device's thread is stopped in `initTestCase` and the
test renders each period itself (`AudioEngine::renderNextPeriod()`), so every position is the
transport's own; the start tick (96) is injected and the render loop is bounded to 512 periods.
`QTemporaryDir` is the home, config and working dir, so no user state is read or written.

## Commands and results (logs in `~/.config/kads/zene/state/runs/gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f.r2/logs`)

| Step | Command | EXIT |
|---|---|---|
| rebuild after the header change | `cmake --build build --target zene -j4 > logs/build-1.log` | 0 (`Built target zene`) |
| test build (first try) | `cmake --build build --target NewProjectStopBehaviourTest TransportStopPositionTest TimelineTest MidiTakeRecordTest CollabTransportTest -j4 > logs/build-2.log` | 2 (one compile error in the new test: `MainWindow` included only forward; fixed with `#include "MainWindow.h"`) |
| test build | `cmake --build build --target NewProjectStopBehaviourTest … -j4 > logs/build-3.log` | 0 |
| GREEN, both binaries | `cd build/tests && ctest -R '^(NewProjectStopBehaviourTest\|TransportStopPositionTest)$' --output-on-failure > logs/test-1-green.log` | 0 (2/2 passed) |
| GREEN, case level | `build/tests/NewProjectStopBehaviourTest > logs/test-2-green-cases.log` | 0 (`Totals: 5 passed, 0 failed`) |
| 4b patch out | `git diff 3f0657056d -- include/Timeline.h src/core/Timeline.cpp > logs/fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | 0 (the diff against base is then empty) |
| 4b build | `cmake --build build --target NewProjectStopBehaviourTest TransportStopPositionTest -j4 > logs/build-4-reverted.log` | 0 |
| 4b test without the fix | `ctest -R '^(NewProjectStopBehaviourTest\|TransportStopPositionTest)$' --output-on-failure > logs/test-3-reverted.log` | 8 (`0% tests passed, 2 tests failed out of 2`) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene NewProjectStopBehaviourTest TransportStopPositionTest TimelineTest MidiTakeRecordTest CollabTransportTest -j4 > logs/build-5-reapplied.log` | 0 (`Built target zene`, all four test binaries) |
| 4b test with the fix | `ctest -R '^(NewProjectStopBehaviourTest\|TransportStopPositionTest\|TimelineTest\|MidiTakeRecordTest\|CollabTransportTest)$' --output-on-failure > logs/test-4-green.log` | 0 (5/5 passed) |

The 4b RED run is the complete product fix reversed (both rounds: the member default and the loader
fallback), so both binaries fail on it. The GUI test's two template cases fail
(`aNewProjectFromTheShippedTemplateKeepsTheStoppedPosition`,
`aUserTemplateWithoutTheAttributeKeepsThePosition`) while `aSavedStopBehaviourIsHonoured` passes -
the explicitly saved setting never depended on the default, which is the "preserve saved settings"
half of the review. The core test's three failures are the ones round 1 recorded
(`defaultStopBehaviourKeepsThePosition` 1 vs 2, `stopKeepsThePlayheadWhereItStopped` 96 vs 97,
`stopAfterAPauseKeepsThePosition`).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`logs/gates-2.log`):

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
EXIT=0
```

The first run this round (`logs/gates-1.log`, EXIT=1) failed `fork-sources` and
`all-sources-reproduce` because I had put the new test's path in the wrong place: the manifest is
sorted byte-wise, so `tests/src/gui/NewProjectStopBehaviourTest.cpp` belongs after
`NStateButtonActivationTest.cpp` ('S' < 'e'), not after `MenuTestSupport.h`. The gate's diff named
the exact position; the entry was moved and the re-run above is green.

## Files committed

- `include/Timeline.h` (the shared default), `src/core/Timeline.cpp` (the loader fallback)
- `tests/src/gui/NewProjectStopBehaviourTest.cpp` (new GUI regression)
- `tests/src/core/TransportStopPositionTest.cpp` (round 1, unchanged)
- `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt` (registration)
- `tests/upstream-modifications.txt` (one line per changed inherited file)
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-play-and-stop-the-song-from-the--34b5e30a245f.md`

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes):**
  yes, for both binaries and in this session. With the complete product fix reversed
  (`git diff 3f0657056d -- include/Timeline.h src/core/Timeline.cpp`, `git apply -R`, EXIT 0), rebuilt
  (`build-4-reverted.log`, EXIT 0), `ctest` exited **8**: `0% tests passed, 2 tests failed out of 2`,
  with `FAIL! NewProjectStopBehaviourTest::aNewProjectFromTheShippedTemplateKeepsTheStoppedPosition`,
  `FAIL! NewProjectStopBehaviourTest::aUserTemplateWithoutTheAttributeKeepsThePosition` and the three
  core failures above (`test-3-reverted.log`). After `git apply logs/fix.patch` (EXIT 0) and the
  rebuilds (`build-5-reapplied.log`, EXIT 0) the same command exited **0**, 5/5 tests passed
  (`test-4-green.log`), and the case-level run printed `Totals: 5 passed, 0 failed`
  (`test-2-green-cases.log`).
- **The test is deterministic:** neither binary uses timers, sleeps, threads or wall-clock values.
  Both stop the audio device's thread (`AudioDevice::stopProcessing()`) in `initTestCase` and advance
  the transport by calling `AudioEngine::renderNextPeriod()` a bounded number of times (at most 512,
  stopping as soon as the tick moves); the start tick is an injected constant (96). The GUI test's
  home, config and working directory are a `QTemporaryDir`, and the template copies it loads are
  written into that directory and removed again.
- **At the cause and complete:** the cause is the value a timeline takes when nothing is stored.
  `include/Timeline.h:53` now declares it once (`DefaultStopBehaviour`), `:168` applies it to a fresh
  timeline and `src/core/Timeline.cpp:142-143` applies it to a `<timeline>` that stores nothing, so
  the GUI template path and the no-template path agree. Callers and siblings checked: the load walk
  reaches `Timeline::loadSettings` through `Song::restoreGuiSection` (`Song.cpp:3042-3046`) for a
  template and through the same walk for a saved project; `Timeline::saveSettings` (`Timeline.cpp:116`)
  still writes the value, so a saved project is explicit and honoured; `Song::stop()`'s three arms
  (`Song.cpp:1269-1293`), the stopped-timeline mirror (`:1295`), the play-start mark (`:430-433`,
  `:1100`) and the transport bar's three-state button (`TimeLineWidget.cpp:153-177`) are untouched,
  and two test cases assert the two rewinding behaviours still work when chosen. Both GUI inputs
  (`SongEditor.cpp:1179`, `Editor.cpp:71`) end in the one `Song::stop()`; File ▸ New and Space are
  the two the GUI test drives. No control command, schema or result key was added or changed.
- **No collateral damage:** a project or template that stores a `stopbehaviour` loads exactly as
  before - `aSavedStopBehaviourIsHonoured` proves it for `BackToStart`, and it passed even in the RED
  run. Only a document that stores no value changes, and that is the defect: the shipped factory
  template (`data/projects/templates/default.mpt:64`), a user's old `default.mpt`, and projects
  written before the attribute existed now take the product default instead of `BackToStart`. The
  save format is unchanged (the attribute is still written unconditionally), no field, limit or
  check was added, and nothing runs on the audio thread: the change is a constant and one attribute
  lookup on the control thread during a load. Undo and journalling are untouched.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable. The behaviour was reproduced in this session
  through the GUI path (`test-3-reverted.log`), and it is not one of the documented by-design items
  in `AGENTS.md`.
- **GUI harness / screenshot:** no file under `src/gui` changed, so the manifest's GUI-harness and
  screenshot rule does not apply; the GUI entry points the finding names are driven by
  `tests/src/gui/NewProjectStopBehaviourTest.cpp` instead (`project.new`, the arranger's Play action
  and its Stop button), and its command and exit code are in the table above.

## Other findings

- The manifest's sort order is byte-wise (`LC_ALL=C`), not the order a person would guess from the
  neighbouring names: `NewProject…` sorts after `NStateButton…`. The gate's own diff message is the
  reliable guide; it cost one gate run.
- A new test file has to be `git add`ed before `feature_check.py` can see it: `all-sources.txt`'s
  recipe derives from `git ls-files` and `git diff --diff-filter=A`.
