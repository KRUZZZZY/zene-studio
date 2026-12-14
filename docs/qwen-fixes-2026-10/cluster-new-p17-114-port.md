FIXED

# new-p17-114-port: a stopped seek playhead disappears after one timer tick

Port of cluster new-p17-114 (commit `3d2ebe13f0f83f9642f405f0e76d5131488b0f13`, on branch
`bugs/qwen-new-p17-114`) onto this branch. Verified this session: `git merge-base --is-ancestor
3d2ebe13f0 HEAD` prints NOT-ancestor, and a grep for `m_seekTick`/`tickPlayhead` found no exact
match in this tree before the port - the fix was absent here, so this is a port, not already-fixed.

## Verdict: FIXED (ported; REAL on this branch)

### The code (pre-fix, this branch at b0a1ed68be)

- `src/gui/noteeditor/NoteEditor.cpp:109-115`: the 30 Hz timer called `updatePlayhead(false)` on
  every tick.
- `src/gui/noteeditor/NoteEditor.cpp:118-128` (pre-fix): with `always == false` and the transport
  stopped, the tick hid the playhead unconditionally (`showPlayhead(-1)`), so the
  `updatePlayhead(true)` that `NoteRuler::mousePressEvent` runs after `transport.seek`
  (`src/gui/noteeditor/NoteEditorParts.cpp:263-265`) was erased 33 ms later. Nothing kept a seek.
- The documented contract is the opposite for a seek: `include/NoteEditor.h:186-188` - "@a always
  shows it even when stopped (after a seek)".

### The fix (at the cause, same shape as new-p17-114)

- `src/gui/noteeditor/NoteEditor.cpp:119-132`: the tick (`tickPlayhead()`), the seek/clear entry
  point (`updatePlayhead(bool)`) and a shared `refreshPlayhead()` that shows the transport tick
  while the song plays **or while a seek holds it** (`tick == m_seekTick`). `playheadTick()` at
  `:135-141` is the old tick computation, extracted unchanged.
- `include/NoteEditor.h:304`: `int m_seekTick = -1;` - the tick a seek put the playhead at. The
  tick clears the hold only when the transport is no longer on that tick, so a play-through or a
  seek elsewhere ends it.
- `src/gui/noteeditor/NoteEditor.cpp:246`: `setClip` clears the hold, so opening another clip
  shows the playhead exactly when it did before (playing only).
- `updatePlayhead(false)` still clears the playhead, and now the hold with it - the explicit
  clear keeps `LaneReadoutTest::theLanesShowThePlayhead` green unmodified.

### Callers and siblings checked (all read this session)

| Path | File:line | Consistent? |
| --- | --- | --- |
| Ruler seek while stopped | `NoteEditorParts.cpp:263-265` (`updatePlayhead(true)`) | yes - held; this is the bug |
| Record-start seek | `NoteStepInput.cpp:187` (`updatePlayhead(true)`) | yes - it is a seek; recording itself runs with the transport playing, where the hold is irrelevant |
| Timer tick | `NoteEditor.cpp:113` (now `tickPlayhead()`) | yes - the only production caller that hides the playhead |
| Explicit clear | `LaneReadoutTest.cpp` `theLanesShowThePlayhead` (`updatePlayhead(false)`) | unchanged: clears the hold and the playhead; test passes |
| Lanes | `showPlayhead` (`NoteEditor.cpp:152-159`), `playheadX()` | unchanged; the lanes repaint on the same call |
| Clip switch / destroy | `setClip` (`NoteEditor.cpp:246`), `onClipDestroyed` | hold cleared on open; a destroyed clip leaves `playheadTick() == -1`, which also clears it |

The playing path keeps the old arithmetic (`playheadTick()`), so a playing playhead follows the
transport exactly as before; a stop ends the hold because the transport has moved off the seek
tick.

### Test matrix (step 3)

| Path | Case | Covered by |
| --- | --- | --- |
| normal | stopped ruler seek, then one 30 Hz tick | `LaneReadoutTest::aStoppedSeekPlayheadSurvivesThePlayheadTick` |
| normal | lanes draw the same playhead (`playheadX() >= 0`) | same test |
| cleared | transport moves off the seek tick, next tick hides it | same test, second half |
| playing | transport tick shown every tick | unchanged code path; `NoteEditorTest`, `NoteEditorStepInputTest`, `NoteEditorFlTest` pass in the family run |
| failure | no clip / no song / position outside the clip -> -1 | `playheadTick()` returns -1; same as before |
| reconfiguration | another clip opened clears the hold | `setClip` (`NoteEditor.cpp:246`) |
| exhaustion | none - no resource is acquired | - |
| audio thread | no process/render code touched; timer and repaint on the GUI thread; no allocation, lock, wait, log or signal in the changed functions | gates pass; diff is GUI-only |
| platforms | `QTimer`, `QStringLiteral`, `QMetaObject::invokeMethod` (Qt 4/5/6), no POSIX or Windows-specific code | builds and passes here on Qt 6 |

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-114-port.r2/logs`)

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (test only, pre-fix product) | `cmake --build build --target LaneReadoutTest -j4` | build-1.log | 0 |
| RED run | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure` | test-1.log | **8** - `FAIL! aStoppedSeekPlayheadSurvivesThePlayheadTick() Actual (m_editor->canvas()->playhead()): -1 / Expected (sought): 96` at `LaneReadoutTest.cpp:286`; Totals 11 passed, 1 failed |
| GREEN build | `cmake --build build --target LaneReadoutTest zene -j4` | build-2.log | 0 |
| GREEN run | `cd build/tests && ctest -R '^LaneReadoutTest$' --output-on-failure` | test-2.log | 0, 100% passed |
| header rebuild (every includer) | `cmake --build build --target zene LaneReadoutTest NoteEditorTest NoteEditorStepInputTest NoteEditorFlTest NoteGridTest NoteMelodyTest StepGridPanelTest CanvasKeyboardTest ItemListButtonsTest ItemListPanelTest AccessibleShellSizingTest MainWindowTest ShellTest TouchLayoutTest PianoRollUndoKeyTest PianoRollBenchmarkTest PanelShortcutsTest CommandPaletteTest -j4` | build-3.log | 0 |
| family | `cd build/tests && ctest -R '^(LaneReadoutTest\|NoteEditorTest\|NoteEditorStepInputTest\|NoteEditorFlTest\|NoteGridTest\|NoteMelodyTest\|StepGridPanelTest\|CanvasKeyboardTest\|ItemListButtonsTest\|ItemListPanelTest\|AccessibleShellSizingTest\|MainWindowTest\|ShellTest\|TouchLayoutTest\|PianoRollUndoKeyTest\|PianoRollBenchmarkTest\|PanelShortcutsTest)$' --output-on-failure` | test-3.log | 0, 17/17 passed |
| 4b patch | `git diff -- include/NoteEditor.h src/gui/noteeditor/NoteEditor.cpp > logs/fix.patch` | fix.patch | 0 |
| 4b revert | `git apply -R logs/fix.patch` | - | 0 |
| 4b build | `cmake --build build --target LaneReadoutTest -j4` | build-4.log | 0 |
| 4b run (fix reverted) | `cd build/tests && ./LaneReadoutTest aStoppedSeekPlayheadSurvivesThePlayheadTick` | test-4.log | **1** - `Actual: -1 / Expected: 96`, `LaneReadoutTest.cpp(286)` |
| 4b restore | `git apply logs/fix.patch` | - | 0 |
| 4b build | `cmake --build build --target LaneReadoutTest zene -j4` | build-5.log | 0 |
| 4b run (fix restored) | `cd build/tests && ./LaneReadoutTest aStoppedSeekPlayheadSurvivesThePlayheadTick` | test-5.log | 0, `PASS ... aStoppedSeekPlayheadSurvivesThePlayheadTick()` |
| GUI harness | `cd build/tests && ctest -R '^ControlNoteEditor$' --output-on-failure` | gui-harness-1.log | 0, 1/1 passed |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 .../qwen/feature_check.py <worktree>` | gates-1.log | 0, all 8 PASS, `RESULT: PASS` |

## Registration and gates

Only existing registered files changed (`src/gui/noteeditor/NoteEditor.cpp` in
`tests/fork-sources.txt:2602`, `include/NoteEditor.h` at `tests/fork-sources.txt:1371`,
`tests/src/gui/LaneReadoutTest.cpp` already listed), so no list file changes; the fork-sources
gate passes. No command, control file, snapshot or canary is touched.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git apply -R logs/fix.patch` (EXIT=0) + rebuild (build-4.log EXIT=0) + `./LaneReadoutTest
  aStoppedSeekPlayheadSurvivesThePlayheadTick` = **EXIT=1**, `Actual -1 / Expected 96` at
  `LaneReadoutTest.cpp(286)` (test-4.log). `git apply logs/fix.patch` (EXIT=0) + rebuild
  (build-5.log EXIT=0) + the same run = **EXIT=0**, `PASS` (test-5.log). The RED run before the
  fix (test-1.log, EXIT=8) failed at the same assertion.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It stops the editor's
  single `QTimer` (`QCOMPARE(timers.size(), 1)`), clicks the ruler with `QTest::mouseClick`, and
  then drives each 30 Hz tick by hand with `QMetaObject::invokeMethod(ticker, "timeout",
  Qt::DirectConnection)` - the timer's own signal, so the real connection runs.
- **The fix is at the cause and complete.** The cause was the timer asking for the "hide when
  stopped" form of `updatePlayhead`; the tick now keeps a seek that the transport has not moved
  off (`NoteEditor.cpp:119-125`), and every caller of `updatePlayhead`, `showPlayhead` and
  `playheadX` is listed above. The explicit clear (`updatePlayhead(false)`) still clears, which
  keeps `LaneReadoutTest::theLanesShowThePlayhead` green unmodified.
- **No collateral damage.** No save/load format, project journal, undo step or command is
  touched - the diff is one GUI timer's behaviour, one member in `NoteEditor.h` and one line in
  `setClip`. A stopped playhead other than a seek behaves exactly as before (hidden), and a
  playing playhead uses the old computation unchanged. No limit or check was added that could
  refuse another caller.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is FIXED, with the pre-fix
  code cited above and the failing run test-1.log. (The earlier lane's fix `3d2ebe13f0` is not an
  ancestor of this branch; this ports it.)
- **Realtime:** the changed functions are GUI-thread only (`QTimer` slot, `update()` on three
  widgets); nothing was added to `process`, `play`, or any render path, and nothing allocates,
  locks, waits, logs or emits a signal there. The whole diff is three files under `include/` +
  `src/gui/noteeditor/` and one GUI test; no audio-path function appears in it.
- **GUI harness entry point:** the change is under `src/gui/`; the real `zene` binary over the
  control socket (`ControlNoteEditor`, gui-harness-1.log EXIT=0) plus the widget-driven
  `LaneReadoutTest` regression (ruler click through `QTest::mouseClick`, not a control command)
  cover the changed entry point. No screenshot artifact is claimed in the proof manifest; the
  regression test drives the ruler widget itself in-process.

## Other findings

- None beyond the port itself. The upstream lane's note about `docs/NOTE-EDITOR.md` describing
  the playhead as leaving when the song stops remains accurate (a stopped seek is the exception
  the header now documents); not changed here.
