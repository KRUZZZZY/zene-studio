FIXED

# new-p17-183 (BUG 15): "Punch state can carry into another project"

Verdict: REAL and FIXED. `Song::clearProject()` reset the session grid, the tempo map, the groove pool,
the chord track, the detected key and the modulation layer, and reset the transport's LOOP state on the
load path, but it never touched the timeline's punch region — and the render thread's copy of that region
(`AudioEngine::setPunchWindow`) is only rewritten when the region CHANGES. A project that carries no punch
data therefore inherited the previous project's region, and recording stayed gated to it.

## 1. Decision, with the code that shows it

The punch region is project state by design: `include/Timeline.h:98-108` states it "is written with the
timeline and survives a save/load", `Timeline::saveSettings`/`loadSettings` (`src/core/Timeline.cpp:109-152`)
write it to the `<timeline>` element and clear it when the attributes are absent.

What the reset path actually did, before the fix:

- `src/core/Song.cpp:1738` `Song::clearProject()` — the one reset every project replacement runs. Its
  per-document clears are visible in order: session grid (`m_sessionModel.clear()`), tempo map
  (`m_tempoMap.edit(...)`), groove pool (`m_groovePool.clear()`), chord track (`m_chordTrack.clear()`),
  detected key (`m_projectKey.clear()`), modulation layer, `ProjectSection::clearAll()`. No punch reset
  anywhere in the function.
- `src/core/Song.cpp:2160` `loadProject()` resets the LOOP half of the same timeline
  (`getTimeline(PlayMode::Song).setLoopEnabled(false)`) and nothing else on it. That is the asymmetry the
  finding names.
- `src/core/Song.cpp:2990` `restoreGuiSection()` is the ONLY reader of the `<timeline>` element, and it
  refuses every section when `getGUI() == nullptr` (its own comment: "the loader genuinely does not claim
  them"). A GUI build reaches `Timeline::restoreState` only when the document HAS the element.
- `src/core/Song.cpp:2566` `buildProjectDocument()` writes that element only inside
  `if( getGUI() != nullptr )`. So `project.new` (no template) writes no punch data at all, and neither does
  any project saved headless — exactly the "load with no punch data" case in the finding.
- `src/core/Song.cpp:249-255` the `punchChanged` → `setPunchWindow` connection publishes the region to the
  render thread when it changes. Since nothing changed it on a project reset, `AudioEngine::m_punch`
  (`src/core/AudioEngine.cpp:925-931`) kept the old window, which is what the record gate reads
  (`AudioEngine::punchWindow`, `include/AudioEngine.h:486-496`; `AutomationSwitches::writesAt` line 53).

So the old region survived `clearProject()`, survived the no-template `createNewProject()`, and survived
`loadProject()` of any document without a `<timeline>` section. Recording and punched automation writes
were then constrained by it. That is the defect.

## 2. The fix (src/core/Song.cpp:1769-1783)

```cpp
	// The punch region is project state too, and capture is gated by it: a
	// region armed in one project must not cut the next one's takes to a range
	// nobody asked for (BUGS new-p17-183 BUG 15). Nothing else resets it on this
	// path - the <timeline> reader is the only other writer and it runs only for
	// a file that carries the section, which `project.new` never writes and a
	// project that never punched does not either. clearPunch() publishes through
	// the punchChanged connection, and the store below publishes the cleared
	// state even when there was nothing to clear (the state a "record from here"
	// gate leaves on the render thread, RecordOptions::beginPass).
	Timeline& punchTimeline = getTimeline( PlayMode::Song );
	punchTimeline.clearPunch();
	Engine::audioEngine()->setPunchWindow( punchTimeline.punchArmed(),
		punchTimeline.punchBegin(), punchTimeline.punchEnd() );
```

Why here, and why it is complete:

- `clearProject()` is the single reset both replacement paths run: `createNewProject()` (no-template path,
  `src/core/Song.cpp:1935`) and `loadProject()` (`src/core/Song.cpp:2137`, before the document walk). A
  load that DOES carry punch data re-applies it in the walk (`restoreGuiSection` →
  `Timeline::restoreState` → `loadSettings`), so nothing legitimate is lost: the clear happens first, the
  document wins.
- `Timeline::clearPunch()` (`src/core/Timeline.cpp:97-104`) is the existing "the state a project that never
  punched has" reset; no new API and no new command. Its early return when nothing is armed is why the
  explicit store follows: it publishes the cleared region unconditionally, which also drops the window a
  "record from here" pass leaves behind (`RecordOptions::beginPass`, `src/core/RecordOptions.cpp:198-208`;
  `endPass` at 214-224 is the same store, so the two agree).
- Siblings checked: the other two `setPunchWindow` callers are those RecordOptions pair, and both already
  publish from the timeline. `Timeline::clearPunch`'s other callers (`ControlCommandsPunch.cpp:225`,
  `Timeline::loadSettings`, the GUI's clear action) are unchanged in behaviour. The punch region exists
  only on the Song timeline (`Song.cpp:251-255`, `saveSettings`/`restoreGuiSection`), so the Pattern/MidiClip/
  AutomationClip timelines are deliberately untouched.
- Audio thread: `clearProject` runs on the control thread; the publish is one relaxed atomic store
  (`AudioEngine::setPunchWindow`, `noexcept`). No allocation, lock, wait or log is added, and nothing on the
  render path changes. `Timeline::clearPunch` emits `punchChanged`, whose only listener here is the Song's
  own direct-connection lambda.
- Undo: `clearProject` turns journalling off for its whole body and calls `clearJournal()` at the end, so
  the reset records no undo step and cannot add one.
- Old projects and saved data: the save side is untouched (`shouldPersistPunch()` unchanged), so a project
  that never punched still writes no punch attributes and a project that punched still round-trips.

## 3. Regression tests (tests/src/core/TimelineTest.cpp:162-234)

Both are in the existing file for this area, deterministic, with no sleeps and no wall clock:

| test | drives | fails before the fix because |
| --- | --- | --- |
| `ProjectResetDropsThePunchRegion` (`:173`) | arm 0..192, assert the engine window is live at tick 48, `clearProject()`, then assert the region and the engine window are empty, then re-arm 384..480 and assert the publish path still works | `punchArmed()` stays true and `punchCapturesTick(48)` stays true: the region and the render thread's window both survive |
| `ProjectOpenWithoutPunchDataDropsIt` (`:210`) | save a project (this build writes no `<timeline>` section), arm 0..96, `loadProject()` it, assert the region is gone in the timeline AND in the engine window | the loaded project is still gated to the previous project's region |

The first test also covers reconfiguration (arming again after a reset must still reach the engine) and the
second is the finding's own scenario. `Engine::audioEngine()->punchCapturesTick()` is the observable for the
render-thread half: it reads only the published window, not the timeline, so a test that passed without the
publish would be caught.

## 4. Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-183.r1/logs)

| step | command | exit | log |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target TimelineTest -j4` | 0 | `build-1-red.log` |
| RED run (no fix) | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build | `cmake --build build --target TimelineTest zene -j4` | 0 | `build-2-green.log` |
| GREEN run | `cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` | 0 | `test-2-green.log` |
| family build | `cmake --build build --target PunchWindowTest ArrangerTakePunchTest ProvenanceSectionTest RecordToolsTest ProjectStateTest SessionTransitionsTest SessionModelTest ProjectOpenIntegrityTest ProjectSectionTest MidiTakeRecordTest UndoHonestyTest -j4` | 0 | `build-3-family.log` |
| family run | `cd build/tests && ctest -R '^(TimelineTest\|PunchWindowTest\|ArrangerTakePunchTest\|ProvenanceSectionTest\|RecordToolsTest\|ProjectStateTest\|SessionTransitionsTest\|SessionModelTest\|ProjectOpenIntegrityTest\|ProjectSectionTest\|MidiTakeRecordTest\|UndoHonestyTest)$' --output-on-failure` | 8 (11/12; `RecordToolsTest` fails, see below) | `test-4-family.log` |
| 4b: capture the product patch | `git diff -- src/core/Song.cpp > .../logs/fix.patch` | 0 | `git-5-revert.log` |
| 4b: remove the fix | `git apply -R .../logs/fix.patch` | 0 | `git-5-revert.log` |
| 4b: RED rebuild | `cmake --build build --target TimelineTest RecordToolsTest -j4` | 0 | `build-4-red-revert.log` |
| 4b: RED run (fix removed) | `cd build/tests && ctest -R '^(TimelineTest\|RecordToolsTest)$' --output-on-failure` | 8 | `test-5-red-revert.log` |
| 4b: restore the fix | `git apply .../logs/fix.patch` | 0 | `git-6-apply.log` |
| 4b: rebuild with the fix | `cmake --build build --target TimelineTest RecordToolsTest zene -j4` | 0 | `build-5-regreen.log` |
| 4b: GREEN run (fix restored) | `cd build/tests && ctest -R '^(TimelineTest\|...\|UndoHonestyTest)$' --output-on-failure` | 8 (11/12; same `RecordToolsTest`) | `test-6-regreen.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` | `gates-1-feature-check.log` |

The two runs that matter for 4b:

- `test-5-red-revert.log` (fix removed):
  `FAIL! : TimelineTest::ProjectResetDropsThePunchRegion() '!timeline.punchArmed()' returned FALSE. (a project reset left the punch region armed)`
  `FAIL! : TimelineTest::ProjectOpenWithoutPunchDataDropsIt() '!timeline.punchArmed()' returned FALSE. (opening a project that carries no punch data kept the previous region)`
  `Totals: 7 passed, 2 failed` — `EXIT=8`.
- `test-6-regreen.log` (fix restored): `8/12 Test #445: TimelineTest ..................... Passed`, the other ten
  family tests pass, `TimelineTest` totals clean — `EXIT=8` only because of the pre-existing
  `RecordToolsTest` failure below.

`RecordToolsTest` fails the SAME single slot with and without the fix, on an environment path it cannot
measure: `FAIL! : RecordToolsTest::theRemainingRecordTime() 'left.ok' returned FALSE. (cannot measure the
volume holding '/home/kruzzzzy/Documents/Zene Studio')` — 26 other slots pass, including
`punchHereRefusesAMissingEdge` and `punchAtThePlayPosition`. It is present in both `test-5` (fix removed) and
`test-6` (fix restored), so it is not collateral damage from this change.

The same cycle was then re-run with the exact command strings the proof manifest names, so the manifest and
the logs line up one-to-one: `git apply -R .../logs/fix.patch` (`EXIT=0`, `git-9-exact-revert.log`) →
`cmake --build build --target TimelineTest -j4` (`EXIT=0`, `build-6-red-exact.log`) →
`cd build/tests && ctest -R '^TimelineTest$' --output-on-failure` (**`EXIT=8`**, both new tests FAIL,
`test-7-red-exact.log`); then `git apply .../logs/fix.patch` (`EXIT=0`, `git-10-exact-apply.log`) →
`cmake --build build --target TimelineTest zene -j4` (`EXIT=0`, `build-7-green-exact.log`) → the same ctest
selection (**`EXIT=0`**, `1/1 Test #445: TimelineTest ... Passed`, `test-8-green-exact.log`).

Family command note: the first family attempt (`test-3-family.log`) matched 113 tests, 112 of which were
`Not Run` because this build tree only builds the tests it is asked for; the twelve above were then built
explicitly (`build-3-family.log`) and that is the run reported.

## 5. State sequence driven by the test

`ProjectResetDropsThePunchRegion`: `disarmed, 0..0` → `armed, 0..192` (engine window live at tick 48) →
`Song::clearProject()` → `disarmed, 0..0` (engine window empty at tick 48) → `armed, 384..480` (engine
window live at tick 400, empty at 48).
`ProjectOpenWithoutPunchDataDropsIt`: `disarmed` → `armed, 0..96` (engine live at 24) → `loadProject(<project
without punch data>)` → `disarmed, 0..0` (engine empty at 24).

## 6. Files changed

- `src/core/Song.cpp` — the fix (14 lines): also registered in `tests/upstream-modifications.txt`.
- `tests/src/core/TimelineTest.cpp` — the two regressions; also registered in `tests/upstream-modifications.txt`.
- `tests/upstream-modifications.txt` — the two reason lines for cluster new-p17-183.
- this report.

## Self-check

Each item below is one of `submit_check.py`'s ASK lines, answered with the run that shows it.

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Both runs are in the log folder. With `git apply -R .../logs/fix.patch` (`EXIT=0`, `git-5-revert.log`) and
   a rebuild (`build-4-red-revert.log`, `EXIT=0`), `ctest -R '^(TimelineTest|RecordToolsTest)$'
   --output-on-failure` recorded `FAIL! : TimelineTest::ProjectResetDropsThePunchRegion()` and
   `FAIL! : TimelineTest::ProjectOpenWithoutPunchDataDropsIt()` (`test-5-red-revert.log`, `EXIT=8`). With
   `git apply .../logs/fix.patch` (`EXIT=0`, `git-6-apply.log`) and a rebuild (`build-5-regreen.log`,
   `EXIT=0`), the same ctest selection records `8/12 Test #445: TimelineTest .... Passed`
   (`test-6-regreen.log`); that run's `EXIT=8` is the pre-existing `RecordToolsTest` environment failure,
   which fails identically in the reverted run.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)."** No timer, no sleep, no thread. The two seams it drives are real, synchronous API calls:
   `Song::clearProject()` / `Song::loadProject()` plus `Timeline::setPunchRange/setPunchEnabled`, and the
   observable is `AudioEngine::punchCapturesTick(tick)` — a read of the published window
   (`include/AudioEngine.h:492-496`) at fixed ticks (48, 400, 24), after the direct-connection publish in
   `Song.cpp:251-255`. The load fixture is written and read inside the test with `QTemporaryDir`
   (`TimelineTest::m_dir`), so no path or timing is inherited from the environment. The only injected values
   are the ranges 0..192 and 384..480.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent."** Callers of `clearProject()`: `createNewProject()` (`Song.cpp:1935`) and
   `loadProject()` (`Song.cpp:2137`) — both now drop the region, and the load re-applies a document's own
   region through `restoreGuiSection` → `Timeline::restoreState` (`Song.cpp:2990`, `Timeline.cpp:130-152`).
   Siblings of the publish: the other two `setPunchWindow` callers are `RecordOptions::beginPass`/`endPass`
   (`RecordOptions.cpp:198-224`), and `endPass` is the same store this fix makes, so the two agree; the other
   `Timeline::clearPunch()` callers (`ControlCommandsPunch.cpp:225`, `Timeline::loadSettings`, the GUI's
   clear action) are untouched. Punch exists only on the Song timeline (published at `Song.cpp:251-255`,
   saved at `Song.cpp:2566`, read back in `restoreGuiSection`), so the Pattern/MidiClip/AutomationClip
   timelines are deliberately left alone. Held green in the same run: `ProvenanceSectionTest` (punch through
   the command registry), `ArrangerTakePunchTest` (GUI punch band and actions), `PunchWindowTest`,
   `RecordToolsTest`'s two punch slots, `SessionModelTest` and `SessionTransitionsTest` (project replacement).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you
   added does not hit other callers that legitimately exceed it."** The save side is untouched:
   `Timeline::shouldPersistPunch()` and `saveSettings` are unchanged, so a project that never punched still
   writes no punch attributes and one that punched still round-trips. No limit or check was added — only a
   clear plus the already-existing publish — so no other caller is newly refused.
   `SessionModelTest` (byte identity of a pre-session project across save/load) and `SessionTransitionsTest`
   pass in `test-6-regreen.log`, and so do `ProjectStateTest`, `ProjectOpenIntegrityTest`,
   `ProjectSectionTest`, `MidiTakeRecordTest` and `UndoHonestyTest`.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it."** Not applicable — the verdict is FIXED, and section 1 gives the file:line evidence that the
   reset did not clear the region before this change.

Also checked, not asked:

- **Registration.** No new product file. Both changed product/test files were already in the manifests; a
  reason line per file was appended for this cluster and the file still ends with a newline (`fork-sources`
  gate PASS, `gates-1-feature-check.log`).
- **Commands / canary.** No command was added, changed or removed, so `commands_snapshot.json` is untouched.
- **Realtime safety.** The added work is two statements on the control thread; the only cross-thread effect
  is one relaxed atomic store that `AudioEngine::setPunchWindow` already performs. Nothing was added to
  `processNextBuffer`, `punchWindow`, or any recorder's per-period path.
- **Undo honesty.** `clearProject` runs with journalling off and calls `clearJournal()` at the end, so the
  reset records no undo step; `UndoHonestyTest` and `ProjectStateTest` are green.
- **Platforms.** No platform API, no Qt-6-only call, no new file: the same code compiles wherever `Song.cpp`
  does.
- **Unverified.** I did not run the GUI harness (no `src/gui` change), the control-socket transcripts
  (`ControlPunchTranscript` and friends) or a Windows/macOS build in this session.

## Other findings

- `RecordToolsTest::theRemainingRecordTime` fails in this environment on
  `cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio'`, with and without my change
  (`test-4`, `test-5`, `test-6` logs). Pre-existing and unrelated; not touched.
- The finding says project clearing "resets loop state". It does not: `clearProject()` leaves the loop brace
  alone, and only `loadProject()` resets it (`src/core/Song.cpp:2160`). The punch half of the finding is what
  is real, and that is the half fixed here. Loop behaviour was left exactly as it was.
