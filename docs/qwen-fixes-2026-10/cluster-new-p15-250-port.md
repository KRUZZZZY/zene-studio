FIXED

# Cluster new-p15-250-port: the navigator strip's timer reached the engine after it was destroyed

## The finding

`Navigator` in `src/gui/ArrangerNavigator.cpp` starts a 500 ms `QTimer` that calls `follow()`. The strip outlives
the engine (`Engine::destroy()` clears `Engine::getSong()` before deleting the song), and `follow()` read
`Engine::getSong()->length()` through `spanTicks()` and for its screen-reader description. A tick after
`Engine::destroy()` dereferenced the null `Song*` and crashed with SEGV.

The port onto this tree (`050/m0-train-81` and the later train-83 commits in this worktree) also carries the
target's `keyScrolls()` End calculation (`const tick_t end = spanTicks() - view; ... case Qt::Key_End: to = end;`).
The diagnostic checkpoint therefore required the union of both sides, not either single side:

- `src/gui/ArrangerNavigator.cpp:353-370` keeps this unit's null-engine guard
  (`const Song* song = songNow(); if (m_editor.isNull() || song == nullptr) { return false; }`) **and** the
  target's End calculation (`const tick_t end = spanTicks() - view;`, `case Qt::Key_End: to = end;`).
- `src/gui/ArrangerNavigator.cpp:136-143` creates the timer before the connects that can reach `follow()`.
- `src/gui/ArrangerNavigator.cpp:152`, `:272-273`, `:312-313`, `:387-393`, `:413-416` keep every `Engine::getSong()`
  use behind `songNow()`, with the null-safe `spanTicks()` fallback and the paint/follow guards.
- `tests/CMakeLists.txt:2729-2732` retains all target-added registrations after `AudioFileProcessorViewTest`
  and registers `ArrangerNavigatorLifetimeTest.cpp` alongside them.
- `tests/all-sources.txt:3581-3584` is a sorted union that keeps `ArrangerNavigatorLifetimeTest.cpp` between
  `ArrangerKeysNavigatorTestParts1.h` and `ArrangerOverlaysVideoLaneTest.cpp`.
- `tests/fork-sources.txt` is the union keeping `ArrangerNavigatorLifetimeTest.cpp` and this report together with
  the target entries (including `ArrangerKeysNavigatorTestParts1.h`).

## Verdict: REAL

The scenario is reachable: `Engine::getSong()` (`include/Engine.h:71-74`) is cleared by `Engine::destroy()`
(`src/core/Engine.cpp:131`), while the navigator strip is a child widget that keeps its timer until its own
destruction. Before the fix, `follow()` (`src/gui/ArrangerNavigator.cpp:220-245` on the unmodified tree) called
`spanTicks()` (`:385-394`), which dereferenced `Engine::getSong()->length()` unchecked, then dereferenced
`Engine::getSong()->length()` again at `:242` for the accessible description.

Reproduced RED on the unfixed tree: the new regression test destroys the engine with the strip alive and delivers
one turn of the strip's own timer. ctest reports `909 - ArrangerNavigatorLifetimeTest (SEGFAULT)`, EXIT 8
(`test-1.log` and the proof RED `test-3.log`; both end with that exact line).

## The fix

- `src/gui/ArrangerNavigator.cpp:136-143`: store the timer in `m_timer`, created before the horizontal-scroll and
  `pixelsPerBarChanged` connects (both reach `follow()`), so a null-song `follow()` can always stop it.
- `src/gui/ArrangerNavigator.cpp:220-230`: `follow()` reads `songNow()`; when it is null, stops `m_timer` and
  returns. A strip whose engine returns still follows on the next Qt signal.
- `src/gui/ArrangerNavigator.cpp:387-393`: `spanTicks()` uses only the view's end when the song is gone, still with
  the same `int64` clamp and bar-to-spare span when a song exists.
- `src/gui/ArrangerNavigator.cpp:152`, `:272-273`, `:312-313`: `paintEvent()`, `paintClips()` and `paintLoop()`
  guard against a missing song.
- `src/gui/ArrangerNavigator.cpp:353-356`: `keyScrolls()` keeps its null-engine guard while retaining the target's
  `const tick_t end = spanTicks() - view` and `case Qt::Key_End: to = end;`.
- `src/gui/ArrangerNavigator.cpp:413-416`: one `songNow()` accessor wraps `Engine::getSong()`.

Siblings/callers checked: `spanTicks()` callers are `follow()` (`:234`), `paintEvent()` (`:153`) and `tickAt()`
(`:216`, reached by tooltip/click/wheel/zoom paths); all now see the null-safe span. `paintClips()`, `paintLoop()`
are called only from the guarded `paintEvent()`. No header, command, project/save format, undo, or audio-thread code
was changed. `src/gui/ArrangerNavigator.cpp` was already a fork-NEW source in `tests/fork-sources.txt`; the report
and test file are added to both registration manifests. No gate limit, baseline, or check was changed.

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | one timer tick with a song behind it re-reads the song's length | `ArrangerNavigatorLifetimeTest::eachTimerTickReadsTheSongAgain` (`tests/src/gui/ArrangerNavigatorLifetimeTest.cpp:190-203`) |
| failure | `Engine::destroy()` then one timer tick stops the timer and paints an empty strip without touching a null song | `ArrangerNavigatorLifetimeTest::theStripGoesInertWhenTheEngineIsGone` (`:211-253`) |
| exhaustion / reconfiguration | navigator commands, click/drag/zoom/keys, and the wider arranger family | `ctest -R '^Arranger'` (9/9 passed, `test-5.log`) |
| audio thread | no audio-thread code touched: the change is a GUI `QTimer` and paint guard only; no allocation/lock/log/wait added on the audio path | diff inspection (`git diff -- src/gui/ArrangerNavigator.cpp`) |
| supported platforms | only standard null checks, member pointer, and the existing `QTimerEvent` test seam; no Qt-6-only API or POSIX assumption added | build on this Linux Qt 6 tree, EXIT 0 (`build-4.log`, `build-6.log`) |

The regression test is deterministic: `tick()` (`tests/src/gui/ArrangerNavigatorLifetimeTest.cpp:74-79`) creates the
`QTimerEvent` for the strip's own timer id and sends it synchronously with `QCoreApplication::sendEvent`; there is no
clock, sleep, thread, or polling. The click proof uses `QTest::mouseClick()` and reads state back from the widget
and timer (`timer->isActive()`, `QWidget::grab()`, accessible description).

## Evidence and commands (logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-250-port.r3/logs/`)

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-250-port`
(branch `bugs/qwen-new-p15-250-port-port`, base HEAD `6eb5ab5b31`).

| Step | Command | EXIT | Log / result |
| --- | --- | ---: | --- |
| RED setup: test added, first build attempt before CMake reconfigure | `cmake --build build --target ArrangerNavigatorLifetimeTest -j4` | 2 | `build-1.log` (`No rule to make target ...`, CMake needed reconfigure) |
| Reconfigure/build base product | `cmake --build build --target zene -j4` | 0 | `build-2.log` |
| Build RED test without product fix | `cmake --build build --target ArrangerNavigatorLifetimeTest -j4` | 0 | `build-3.log` |
| RED run without product fix | `cd build/tests && ctest -R '^ArrangerNavigatorLifetimeTest$' --output-on-failure` | 8 | `test-1.log` (`909 ... (SEGFAULT)`) |
| GREEN build with product fix | `cmake --build build --target zene ArrangerNavigatorLifetimeTest ArrangerKeysNavigatorTest -j4` | 0 | `build-4.log` |
| GREEN run with product fix | `cd build/tests && ZENE_NAVIGATOR_CAPTURE_DIR=<logs>/shots ctest -R '^ArrangerNavigatorLifetimeTest$' --output-on-failure -V` | 0 | `test-2.log` (4 passed, 0 failed; four capture lines) |
| Save product diff for proof | `git diff -- src/gui/ArrangerNavigator.cpp > <logs>/fix.patch` | 0 | `fix.patch` (126 lines) |
| Revert product change for proof | `git apply -R <logs>/fix.patch` | 0 | working tree product file returns to base |
| Proof RED build | `cmake --build build --target zene ArrangerNavigatorLifetimeTest -j4` | 0 | `build-5.log` |
| Proof RED run | `cd build/tests && ctest -R '^ArrangerNavigatorLifetimeTest$' --output-on-failure` | 8 | `test-3.log` (`909 ... (SEGFAULT)`) |
| Restore product change | `git apply <logs>/fix.patch` | 0 | product fix restored |
| Proof GREEN build | `cmake --build build --target zene ArrangerNavigatorLifetimeTest -j4` | 0 | `build-6.log` |
| Proof GREEN run | `cd build/tests && ZENE_NAVIGATOR_CAPTURE_DIR=<logs>/shots ctest -R '^ArrangerNavigatorLifetimeTest$' --output-on-failure -V` | 0 | `test-4.log` (1/1 passed) |
| Build arranger family | `cmake --build build --target ArrangerTimelineTest ArrangerZoomBoundTest ArrangerTakePunchTest ArrangerFileDropTest ArrangerClipboardKeysTest ArrangerOverlaysVideoLaneTest ArrangerKeysNavigatorTest ArrangerNavigatorLifetimeTest -j4` | 0 | `build-7.log` |
| Run arranger family | `cd build/tests && ctest -R '^Arranger' --output-on-failure` | 0 | `test-5.log` (9/9 passed, incl. #648 and #909) |
| Source manifest check (final, after staging) | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-3.log` (`REPRODUCES: the entry list in all-sources.txt is the recipe's own output.`) |
| Fork source check (final, after staging) | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources-3.log` (`PASS: every tracked source in scope is registered (3113 fork-NEW, 1236 inherited, 51 tooling).`) |
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` (8/8 rows PASS, `RESULT: PASS`) |

Gates table (`gate-1.log`, EXIT 0, unpiped):

```
feature-check kads-new-p15-250-port (base 6eb5ab5b3, 6 changed files; logs in .../build/feature-check)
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

The RED/original run and the proof RED run both fail in the new lifetime slot with SEGFAULT; the GREEN original
and proof runs both pass all slots.

## GUI proof

The changed entry point is the navigator strip's own timer and paint in `src/gui/ArrangerNavigator.cpp`. The test
owns the real `GuiApplication` and drives the strip's own widget: it grabs the strip with a song, clicks it with
`QTest::mouseClick()` so the arranger scrolls, destroys the engine, delivers one turn of the strip's own timer,
and grabs the blank strip while checking `timer->isActive()` is false.

- Driver command (test harness, not the control socket):
  `cd build/tests && ZENE_NAVIGATOR_CAPTURE_DIR=<logs>/shots ctest -R '^ArrangerNavigatorLifetimeTest$' --output-on-failure -V`
  -> EXIT 0 (`test-2.log`, `test-4.log`).
- Artefact: `shots/strip-lifecycle.png` (600x204, sha256
  `490c40dfe82b551064a91f7e5dd1eac9eb6e5e40b67a5e277bbe8245a4d83064`). I opened it and saw three labeled rows:
  (1) the strip with a song drawing clip bands and the viewport box, (2) after the click the viewport box moved
  right and the clip band shifted, (3) after `Engine::destroy()` and one timer tick, the strip is bare panel and
  the label reads `timer running = false`.
- Individual captures: `shots/strip-with-the-song.png` (sha256 `ecdb77430c9890d91ec2bf9eeb30fe498fd0628108c49ff44ede56d61f82489a`),
  `shots/strip-after-a-click.png` (sha256 `fddf602dca36ddcd1f6e4994b0080f458a56a5e5958154e5f0988d95c70af607`),
  `shots/strip-after-the-engine-was-destroyed.png` (sha256
  `e946f38a6dd259205f1cf9ffe0c24c136bd6c52a7272ee3d05748fbcc4b253ed`).

## Self-check

- **Regression test fails without fix and passes with it.** Proved in `test-1.log` (EXIT 8, SEGFAULT without fix)
  and `test-2.log` (EXIT 0 with fix), then re-proved against the saved product patch: `git apply -R fix.patch`
  EXIT 0 -> `build-5.log` EXIT 0 -> `test-3.log` EXIT 8 (`909 ... (SEGFAULT)`); `git apply fix.patch` EXIT 0 ->
  `build-6.log` EXIT 0 -> `test-4.log` EXIT 0 (`1/1 passed`).
- **Deterministic test with no wall-clock/race.** `tests/src/gui/ArrangerNavigatorLifetimeTest.cpp:74-79` sends
  the strip's own `QTimerEvent` synchronously; no sleep, no timer wait, no thread. Assertions read widget pixels,
  accessible description, and `timer->isActive()`.
- **Fix at the cause and complete.** `songNow()` guards every `Engine::getSong()` read in the file; `follow()`
  stops the timer at the null-song path; `spanTicks()` is null-safe and keeps its clamp; `paintEvent()` returns
  before painting song-dependent content; `paintClips()` and `paintLoop()` also guard; `keyScrolls()` keeps the
  null-engine guard and uses the target's `spanTicks() - view` End calculation.
- **No collateral damage.** With a song alive every guard is false and the span calculation is unchanged. The
  arranger family (9 tests, including the navigator and timeline tests) passes in `test-5.log`. No save, load,
  undo, or command code changed.
- **Registration and gates pass.** Final gate run evidence is recorded below after staging the new file and this
  report; `tests/all-sources-reproduce.sh` and `tests/fork-sources-gate.sh` are re-run as part of the final
  `feature_check.py` run.

## Other findings

- `ArrangerNavigator.cpp`'s `mousePressEvent()`/`mouseDoubleClickEvent()` still call `zoomToLandmark()` without a
  `QPointer<SongEditor>` check; that is a different (editor) lifetime, not the engine timer finding, and is not
  fixed here.
- In the offscreen GUI harness the strip is 0 x 0 until the test sizes it; whether the product layout ever sizes
  it at runtime is unverified and out of scope for this timer lifetime fix.
