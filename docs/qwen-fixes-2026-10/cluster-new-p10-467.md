FIXED

# Cluster new-p10-467 - The large clock truncates long playback times

## Finding and verdict

Luna BUG 9: "The elapsed milliseconds are stored in a signed `int`, which cannot
represent times beyond roughly 24.8 days. Longer playback can display a negative
or wrapped time." Reported site `src/gui/WorkspaceWindows.cpp:204`; fix said:
"Keep the value in a 64-bit integer through formatting."

Verdict: **REAL** (verified in the code before fixing, then by a failing test).

- `include/Song.h:234-244` (before): both `getMilliseconds()` overloads returned
  `int`; the `PlayMode` overload returned `1000 * getTimeline(...).getElapsedSeconds()`,
  truncating the double to 32 bits inside the API, before any caller formatted it.
- `include/Timeline.h:126` `getElapsedSeconds()` returns `double`
  (`m_elapsedSeconds` double, `include/Timeline.h:155`), and
  `Timeline::setTicks()` (`include/Timeline.h:54-61`) recomputes it from any tick
  position - so a seek past INT_MAX ms is reachable deterministically, no 24 days
  of playback needed. At 60 BPM tick 300,000,000 is ~72 days = 6.25e9 ms.
- Reported site `src/gui/WorkspaceWindows.cpp:204` read `const int milliseconds =
  song->getMilliseconds();` and formatted fields from it at :207-208.

## Fix (at the cause, with siblings)

- `include/Song.h:234-246`: both overloads now return `qint64`;
  `return static_cast<qint64>(1000.0 * getTimeline(playMode).getElapsedSeconds());`
  This fixes every caller at once. The value is derived from the Timeline double
  at read time and never persisted, so no project/save change.
- `src/gui/WorkspaceWindows.cpp:204`: local widened to `const qint64 milliseconds`
  so the divisions at :207-208 stay 64-bit (the reported site).
- `src/gui/shell/TransportReadouts.cpp:419`: sibling readout `const int ms` ->
  `const qint64 ms`, same formatting, same wrap before.
- `src/gui/widgets/TimeDisplayWidget.cpp:95-98`: `int msec` -> `const qint64 msec`;
  each LCD field narrowed explicitly with `static_cast<int>(...)` at the
  `LcdWidget::setValue(int)` call (`include/LcdWidget.h:50`). The minutes field
  can still exceed int for absurd seeks, but that is the widget's 4-digit display
  limit, unchanged from before; seconds/ms fields always fit.
- Carla siblings need no edit and were verified to compile with the widened API:
  `plugins/CarlaBase/Carla.cpp:538` and
  `plugins/CarlaVst2Effect/CarlaVst2Rack.cpp:210` assign
  `getMilliseconds() * 1000` into `usecs`, which is `uint64_t` in both
  `EngineTimeInfo` (`plugins/CarlaBase/carla/source/backend/CarlaEngine.hpp:347`)
  and `NativeTimeInfo` (`plugins/CarlaBase/carla/source/includes/CarlaNative.h:200`).
  With the old `int` return, `int * 1000` itself overflowed before the assignment;
  with `qint64` the product is 64-bit and converts cleanly. Both plugin targets
  rebuilt EXIT=0 (`build-carla.log`).

Registration: `include/Song.h`, `src/gui/widgets/TimeDisplayWidget.cpp`,
`src/gui/shell/TransportReadouts.cpp` and
`tests/src/gui/WorkspaceAccessTest.cpp` are inherited files, so each gained a
reasoned entry in `tests/upstream-modifications.txt` (file ends with a newline).
`src/gui/WorkspaceWindows.cpp` is already in `tests/fork-sources.txt`; no new
product file. Both list files end with a newline (verified by execution).

Realtime/undo: `getMilliseconds()` remains a lock-free read of a double - no
allocation, lock, logging or control command added. Nothing new on the audio
thread; the Carla time-info path only widens the arithmetic it already did.
No saved-data impact: the value is never persisted.

## Regression test

`tests/src/gui/WorkspaceAccessTest.cpp::theClockShowsLongTimesWithoutWrapping`
(ctest `WorkspaceAccessTest`): at 60 BPM seeks the default timeline to tick
300,000,000, derives the expected time from `getElapsedSeconds()` in-test
(6,250,000,000 ms, > INT_MAX), and asserts the real `LargeClock::refresh()` ends
with `104166:39.50`. Deterministic: no sleeps, no wall clock, no playback.

Pre-fix output (RED, `test-red2.log` EXIT=8):

    FAIL! : ... 'shown.endsWith(expectedTime)' returned FALSE. (expected the clock to end with 104166:39.50, got 1562501 . 1 . 000 -35791:-23.-64)

Post-fix: PASS (`test-4b-green.log` EXIT=0).

Screenshot evidence (src/gui change): the same test, with
`ZENE_LARGE_CLOCK_SHOT` set, drives the real `LargeClock` widget (shown at the
far seek) and captures it - first via the product's `window.screenshot`
(`window=active`; this headless test process has no main window, so it logs that
and falls back to the widget's own `grab()`, the same pattern as
`tests/src/gui/ChannelPickDialogTest.cpp:93-110` and
`tests/src/gui/ArticulationMapEditorTest.cpp:104-121`). The PNG shows bars
`1562501 . 1 . 000` and time `104166:39.50` - the changed label in use.
`test-shot.log` EXIT=0; sha256 of the PNG:
4c7ece7a10a1078c333424d7602889619042e151647b5e68d226e12ce36fa267 (see proof.json).

## Procedure 4b (proves the test catches the bug)

    git diff -- include/Song.h src/gui/WorkspaceWindows.cpp src/gui/shell/TransportReadouts.cpp src/gui/widgets/TimeDisplayWidget.cpp plugins/CarlaBase/Carla.cpp plugins/CarlaVst2Effect/CarlaVst2Rack.cpp tests/fork-sources.txt tests/upstream-modifications.txt > $LOGS/fix.patch   EXIT=0
    git apply -R $LOGS/fix.patch   EXIT=0
    cmake --build build --target WorkspaceAccessTest -j4   EXIT=0   (build-4b-red.log)
    ctest -R WorkspaceAccessTest --output-on-failure       EXIT=8   (test-4b-red.log: -35791:-23.-64)
    git apply $LOGS/fix.patch      EXIT=0
    cmake --build build --target zene WorkspaceAccessTest -j4   EXIT=0   (build-4b-green.log)
    ctest -R WorkspaceAccessTest --output-on-failure       EXIT=0   (test-4b-green.log: Passed)

Note: the first RED run sought the `PlayMode::Song` timeline while the clock
reads the default-mode timeline (`m_playMode` is `None` until playback starts),
so the test seeks `getTimeline()` - the timeline the clock actually reads - and
then shows the wrapped negative time. That is the product path the finding
describes.

## Commands and exits (all logs in the run log folder)

| command | exit | log |
|---|---|---|
| `cmake --build build --target WorkspaceAccessTest -j4` (first RED build) | 2 (test compile errors: missing `Song.h` include, fixed) | build-1.log |
| rebuild after test fix | 0 | build-2.log |
| `ctest -R WorkspaceAccessTest` (RED, wrong timeline) | 8 | test-red.log |
| `cmake --build build --target WorkspaceAccessTest -j4` | 0 | build-3.log |
| `ctest -R WorkspaceAccessTest` (RED, wrapped time) | 8 | test-red2.log |
| `cmake --build build --target zene WorkspaceAccessTest -j4` (GREEN) | 0 | build-green.log |
| `ctest -R WorkspaceAccessTest` (GREEN) | 0 | test-green.log |
| 4b revert rebuild + test | 0 / 8 | build-4b-red.log, test-4b-red.log |
| 4b reapply rebuild + test | 0 / 0 | build-4b-green.log, test-4b-green.log |
| `cmake --build build --target WorkspaceAccessTest -j4` (screenshot build, first attempt: `qEnvironmentVariable(QString)` error, fixed to const char*) | 2 | build-5.log |
| rebuild + shot run | 0 / 0 | build-6.log, test-shot.log |
| `cmake --build build --target TimelineTest -j4` | 0 | build-timeline.log |
| `ctest -R 'TimelineTest\|WorkspaceAccessTest'` (first family run: 2 Not Run - unbuilt binaries) | 8 | test-family.log |
| `cmake --build build --target RevisionTimelineTest ArrangerTimelineTest -j4` | 0 | build-family.log |
| `ctest -R 'TimelineTest\|WorkspaceAccessTest'` (family) | 0 (4/4 passed) | test-family2.log |
| `cmake --build build --target carlabase carlavst2effect -j4` | 0 | build-carla.log |
| `python3 feature_check.py <worktree>` | 0 (all PASS) | feature-check.log |

## Self-check

- REAL with evidence: `include/Song.h:241-244` returned `int` from a double;
  the wrapped output `-35791:-23.-64` was seen pre-fix (test-red2.log, EXIT=8).
- Regression test fails without the fix and passes with it: 4b above
  (revert -> EXIT=8, reapply -> EXIT=0). No sleeps/wall-clock/races: the test
  seeks to a fixed tick and reads the derived double-derived expectation.
- Fix at the cause and complete: root cause is the `Song.h` return type; all
  five in-tree callers audited (WorkspaceWindows, TransportReadouts,
  TimeDisplayWidget, Carla x2). The two Carla sites needed no edit because
  their `usecs` fields are `uint64_t`; TimeDisplayWidget narrows per-field.
- No collateral: nothing persisted changes; old projects load identically;
  behaviour for times under INT_MAX ms is byte-identical (same divisions,
  wider type).
- Realtime/undo/commands: no allocation/lock/log on any render path; the
  widened read is the same lock-free double read. No control command added.
- Gates: `feature_check.py` RESULT: PASS, EXIT=0 (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS).
- GUI evidence: screenshot of the real LargeClock at the far seek showing
  `104166:39.50` (sha256 in proof.json), driven through the test's widget +
  `window.screenshot` attempt with grab() fallback, logged in test-shot.log.
- State-sequence (Song.h matches `src/core/Song*` pattern by header): the test
  drives tempo 60 BPM -> seek tick 0 (theClockShowsThePosition) -> seek tick
  300,000,000 (theClockShowsLongTimesWithoutWrapping) -> clock refresh reads
  elapsed. Recorded in proof.json.

## Other findings

- The minute field of `LargeClock`/`TransportReadouts` now grows without bound
  (e.g. `104166:`); the labels simply get wider. No truncation remains.
- `TimeDisplayWidget`'s 4-digit minutes LCD will still overflow its display for
  absurd seeks (minutes > 9999 wrap in the LCD widget). That is a display-width
  limit of that widget, unchanged by this fix and out of scope here; the value
  it receives is at least correct up to that width.
