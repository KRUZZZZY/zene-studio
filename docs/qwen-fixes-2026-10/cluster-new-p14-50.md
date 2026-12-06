FIXED

new-p14-50: FIXED - `transport.audition_stop` no longer moves the transport of the project that replaced the auditioned one

## The defect (REAL, reproduced before any product change)

An audition stored no project identity, and `Song` outlives a project load: `Engine::getSong()` hands out the one `s_song` singleton ([include/Engine.h:71](include/Engine.h)), created at [src/core/Engine.cpp:73](src/core/Engine.cpp), and a load replaces that object's contents in place (`Song::loadProject` [src/core/Song.cpp:2080](src/core/Song.cpp) -> `Song::clearProject` [src/core/Song.cpp:1762](src/core/Song.cpp)). The process-wide `Audition` state therefore survived a project switch, and `auditionStop` applied it to whichever document was current - the two lines that do the damage are still in the fixed function at [src/core/ControlCommandsRange.cpp:448](src/core/ControlCommandsRange.cpp) and [:454](src/core/ControlCommandsRange.cpp):

```cpp
if (!g_audition.wasPlaying) { song->stop(); }                            // stops the NEW project's transport
song->setPlayPos(g_audition.returnTo, Song::PlayMode::Song);            // moves the NEW project's play head
```

The silenced tracks were only accidentally safe: a load destroys them, so their `QPointer`s go null and the mute loop at [:451](src/core/ControlCommandsRange.cpp) skips them. The transport restore had no such guard - it wrote the displaced project's position into the document that replaced it.

Reproduced with the product code untouched: the new regression test failed with the displaced project's saved position (96) written into the new project's Song timeline - `Actual 96 / Expected 0`, `logs/004-test-red.log`, EXIT=8.

## The fix (at the cause)

`Song::documentIdentity()` is this codebase's existing token for exactly this staleness: "Identity of this loaded document; changes whenever clearProject() replaces its contents" ([include/Song.h:533-534](include/Song.h)). It is what BatchFreeze ([src/core/BatchFreeze.cpp:84](src/core/BatchFreeze.cpp)) and the bounce-in-place context ([src/core/ControlCommandsRenderBounce.cpp:165](src/core/ControlCommandsRenderBounce.cpp)) already compare to refuse work that outlived its document.

- The audition records it when it starts ([src/core/ControlCommandsRange.cpp:388-390](src/core/ControlCommandsRange.cpp) for the field, [:428](src/core/ControlCommandsRange.cpp) for the capture).
- `auditionStop` ends the audition instead of restoring it when the current document is not the one it started in ([src/core/ControlCommandsRange.cpp:439-447](src/core/ControlCommandsRange.cpp)). It neither stops nor seeks the project that replaced it, and it does not put a displaced audition's mutes onto it either.
- The same-document path is the code it always ran, unchanged by this diff ([:448-456](src/core/ControlCommandsRange.cpp)); the existing test `anAuditionSilencesTheOthersAndRestoresEverything` still passes.

Product diff: `logs/fix.patch` - 39 lines, `src/core/ControlCommandsRange.cpp` only. No project-file format, no command, schema, description, undo step or reversibility row changed (`transport.audition_start` / `transport.audition_stop` stay `NotMutating` in [src/core/ControlReversibilityTableArranger.cpp:117-120](src/core/ControlReversibilityTableArranger.cpp)), so the `ControlCommandsSnapshot` canary is unmoved (`logs/015-test-canary.log`, EXIT=0).

## Regression test

`tests/src/core/ArrangementModesTest.cpp` - the existing file for this area (already registered at `tests/fork-sources.txt:2791`; the product file is registered at `tests/fork-sources.txt:1928`, so no registration list changed). The other test that drives these two commands is the arranger's own GUI test - `ArrangerTimelineTest::switchingToolsDuringAHeldAuditionStopsIt` ([tests/src/gui/ArrangerTimelineTestParts3.h:255-281](../../tests/src/gui/ArrangerTimelineTestParts3.h)) presses the real overlay and ends the audition by changing tool, then tidies with `transport.audition_stop` inside one document; it still passes with the fix (`logs/031-test-arranger-gui.log`, EXIT=0; the case alone in `logs/032-test-arranger-audition-case.log`, EXIT=0, `Totals: 3 passed, 0 failed`). The GUI entry point behind the command is the overlay at [src/gui/ArrangerOverlays.cpp:74-78](src/gui/ArrangerOverlays.cpp).

| Test | What it drives | RED (product reverted) | GREEN |
| --- | --- | --- | --- |
| `anAuditionDoesNotMoveTheProjectThatReplacedIt` ([:381-409](../../tests/src/core/ArrangementModesTest.cpp)) | `transport.audition_start` at tick 192 from tick 96 in project A, save A, `project.open` A (the finding's project switch), the new document's transport set to 0, then `transport.audition_stop` | FAIL, `Actual 96 / Expected 0` (`logs/021-test-red-4b.log`) | PASS |
| `anAuditionAfterASwitchIsItsOwn` ([:411-435](../../tests/src/core/ArrangementModesTest.cpp)) | positive control: a fresh audition after the switch comes back to ITS document's 48, and `project.new` (the other replacement route) moves the identity the guard reads | PASS | PASS |

The positive control is deliberate: it fails if the identity were captured once instead of at every start, or if the fix had disabled the audition in the new document.

## Test matrix

| Path | Case | Where | Result |
| --- | --- | --- | --- |
| normal | audition start/stop in one document restores mutes, transport and play position with no undo step | `anAuditionSilencesTheOthersAndRestoresEverything` | PASS (`logs/019-test-green2.log`) |
| normal, GUI half | the audition tool held on the real arranger overlay, a tool change ends it, `transport.audition_stop` tidies up in the same document | `ArrangerTimelineTest::switchingToolsDuringAHeldAuditionStopsIt` | PASS (`logs/032-test-arranger-audition-case.log`) |
| failure (the finding) | audition started in A, A replaced by `project.open`, then `transport.audition_stop` | `anAuditionDoesNotMoveTheProjectThatReplacedIt` | RED 8 / GREEN 0 (`logs/021`, `logs/023`) |
| reconfiguration - second act | a new audition after the switch belongs to the new document; `project.new` moves the identity too | `anAuditionAfterASwitchIsItsOwn` | PASS (`logs/019`) |
| exhaustion | none: the audition holds one state plus one mute entry per track, nothing is bounded or queued | - | - |
| audio thread | the change is inside two control-command handlers (`auditionStart`, `auditionStop`), never in process/render code: no allocation, lock, wait, I/O or log added to a per-period path; the identity read is one `quint64` getter | [src/core/ControlCommandsRange.cpp:388-456](src/core/ControlCommandsRange.cpp) | inspection |
| supported platforms | QtCore-only (`quint64` comparison, `QTemporaryDir` in the test); no Qt-6-only API, no platform API; the product file compiles in the existing `lmmsobjs` target | `logs/022-build-green-4b.log` | EXIT=0 |

## Commands and exit codes (all from this session)

| # | Command | Log | Exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ArrangementModesTest -j4` (baseline) | `logs/001-build-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` (baseline) | `logs/002-test-baseline.log` | 0 |
| 3 | test added, product untouched: `cmake --build build --target ArrangementModesTest -j4` | `logs/003-build-red.log` | 0 |
| 4 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | `logs/004-test-red.log` | 8 (RED) |
| 5 | fix applied: `cmake --build build --target ArrangementModesTest -j4` | `logs/005-build-green.log` | 0 |
| 6 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | `logs/006-test-green.log` | 0 |
| 7 | `cd build/tests && ./ArrangementModesTest anAuditionDoesNotMoveTheProjectThatReplacedIt anAuditionAfterASwitchIsItsOwn anAuditionSilencesTheOthersAndRestoresEverything` | `logs/007-test-green-named.log` | 0 |
| 8 | `git diff -- src/core/ControlCommandsRange.cpp > .../logs/fix.patch` | `logs/fix.patch` | 0 |
| 9 | `git apply -R .../logs/fix.patch` | - | 0 |
| 10 | `cmake --build build --target ArrangementModesTest -j4` (product reverted) | `logs/020-build-red-4b.log` | 0 |
| 11 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | `logs/021-test-red-4b.log` | 8 (RED) |
| 12 | `git apply .../logs/fix.patch` | - | 0 |
| 13 | `cmake --build build --target ArrangementModesTest -j4` | `logs/022-build-green-4b.log` | 0 |
| 14 | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure` | `logs/023-test-green-4b.log` | 0 (GREEN) |
| 15 | `cmake --build build --target AgentSurfaceReportTest -j4` | `logs/014-build-canary.log` | 0 |
| 16 | `cd build/tests && ctest -R "ControlCommandsSnapshot\|AgentSurfaceReportTest" --output-on-failure` | `logs/015-test-canary.log` | 0 |
| 17 | `cmake --build build --target SessionArrangementRecordTest TelemetryTransportTest -j4` | `logs/016-build-family2.log` | 0 |
| 18 | `cd build/tests && ctest -R "ArrangementModesTest\|SessionArrangementRecordTest\|TelemetryTransportTest\|ControlCommandsSnapshot" --output-on-failure` | `logs/025-test-family-final.log` | 0 |
| 19 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/024-feature-check-final.log` | 0 |
| 20 | `cmake --build build --target ArrangerTimelineTest -j4` | `logs/030-build-arranger-gui.log` | 0 |
| 21 | `cd build/tests && ctest -R ArrangerTimelineTest --output-on-failure` | `logs/031-test-arranger-gui.log` | 0 |
| 22 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangerTimelineTest switchingToolsDuringAHeldAuditionStopsIt` | `logs/032-test-arranger-audition-case.log` | 0 |
| 23 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-50` | `logs/029-submit-check-final.log` | 0 (PASS - submit) |
| 24 | the same pre-submit check on the committed tree (after the report's last edit) | `logs/036-submit-check-final3.log` | 0 (PASS - submit) |

An earlier family build (`logs/012-build-family.log`) exited 2 on `No rule to make target 'ControlArrangementGroupEdits'`: that ctest entry is a python socket test (`tests/control-arrangement-group-edits.py`, `tests/CMakeLists.txt:8223`), not a build target. The two C++ family neighbours were then built and run (`logs/016`, `logs/025`).

## Step 4b - the test catches the bug

1. `git apply -R logs/fix.patch` -> EXIT=0 (product code reverted, test file kept).
2. Rebuilt and ran: `logs/021-test-red-4b.log`, EXIT=8 - `FAIL! : ArrangementModesTest::anAuditionDoesNotMoveTheProjectThatReplacedIt() ... Actual 96 / Expected 0`, and `Totals: 23 passed, 1 failed, 0 skipped`.
3. `git apply logs/fix.patch` -> EXIT=0.
4. Rebuilt and ran: `logs/023-test-green-4b.log`, EXIT=0 - `100% tests passed out of 1`.

This was done twice: first with the first version of the test (`logs/009` EXIT=8, `logs/011` EXIT=0), then again with the final test file (above), so the RED/GREEN pair belongs to the test as committed.

## Gates

```
feature-check kads-new-p14-50 (base 8e48d6bd3, 2 changed files)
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

(`logs/024-feature-check-final.log`, unpiped exit code 0.)

Registration: both changed files already exist in `tests/fork-sources.txt` (`src/core/ControlCommandsRange.cpp:1928`, `tests/src/core/ArrangementModesTest.cpp:2791`); nothing depended on `tests/upstream-modifications.txt` and neither list was edited - the `fork-sources` gate above is what says so.

## Self-check

**ASK - the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`logs/021-test-red-4b.log` EXIT=8 (reverted product code, test kept: `Actual 96 / Expected 0`), `logs/023-test-green-4b.log` EXIT=0 (fix applied). Commands 9-14 above, with `git apply -R` and `git apply` each EXIT=0.

**ASK - the test is deterministic: no wall-clock timing, sleeps or races.**
No timer, sleep, thread or event loop is used. The seam is the document, not the clock: `project.open` loads synchronously and `Song::clearProject()` changes `documentIdentity()` inside the same call, and the transport positions are injected explicitly (`Song::setPlayPos(96/0/48, ...)`) instead of being read from a playing transport, so nothing depends on how far playback got. The fixture project is written to a `QTemporaryDir` in the same call. The only time-dependent value would be a position advanced by the audio thread, and every asserted position is set by the test after the transport is stopped.

**ASK - the fix is at the cause and complete: every caller and sibling checked and consistent.**
Callers of `auditionStop`: the registered handler `transport.audition_stop` (`src/core/ControlCommandsRange.cpp:543-552`, handler bound at `:551`) and the internal call from `auditionStart` (`:427`) that ends a previous audition before starting a new one. Both go through the guarded function, so a start that crosses a project switch also drops the displaced state instead of seeking the new document. Siblings in this command family: `transport.audition_start` is the only other command that touches this state (it now also records the identity) and its schema/description/registration are unchanged; the `range.*` commands in the same file keep only `ArrangerRange` (interface state) and the clipboard, which this change does not touch. The wider value flow is `Song::documentIdentity()`, read-only here - no writer added.

**ASK - no collateral damage: old projects and saved data load as before; no new limit that hits legitimate callers.**
Nothing was added to any save or load path: the audition state is engine state (the reversibility table already classes both commands `NotMutating`, `no write to the project`), no file format or field changed, and `documentIdentity` is derived at runtime, never persisted. The guard only fires when the identity differs, which means the document really was replaced; within one document the restore path is unchanged, which the pre-existing `anAuditionSilencesTheOthersAndRestoresEverything` (mutes, mute-of-a-muted-track, undo depth) confirms in the same runs. `project.open` round trips inside the new tests also show saved sessions loading normally.

**ASK - if ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.**
Not applicable: verdict is FIXED, with the RED run above as evidence that the defect was present on this branch before the change.

**ASK - Sibling commands in the command files you changed.**
`src/core/ControlCommandsRange.cpp` registers `transport.audition_start`, `transport.audition_stop` and `range.set/get/clear/split/delete/fade/crop/insert_time/copy/paste/consolidate/duplicate` (plus it invokes `clip.consolidate` per covered track). `transport.audition_start` is fixed alongside `transport.audition_stop` (it records the identity); `transport.audition_stop` is the fix itself. `range.*` and `clip.consolidate` are unaffected: they read `ArrangerRange`/clips of the current document at call time and keep no cross-document state, and the `range.copy` clipboard is intentionally document-independent (a copy may be pasted into another project). None of them reads or writes `g_audition`.

The `arrangement.*` list the pre-submit check names (`fit_tracks`, `get_state`, `modes`, `modifier_tools`, `navigator`, `next_transient`, `nudge`, `ruler_lanes`, `scroll`, `select_clip`, `set_tool`, `zoom`, `zoom_back`, `zoom_forward`, `zoom_toggle`) is picked up because this file registers one member of that group: `arrangement.modes` ([src/core/ControlCommandsRange.cpp:506-528](src/core/ControlCommandsRange.cpp)), the ripple/overlap/snap/auto-fade editing preferences. It keeps no project identity and no transport state, and this commit does not touch it; the other fourteen are registered in [src/gui/ControlCommandsArrangerView.cpp](src/gui/ControlCommandsArrangerView.cpp) and are untouched. None of the fifteen can reach the audition state: `g_audition` is file-static in `ControlCommandsRange.cpp`, and none of those handlers calls `auditionStart`/`auditionStop` or reads `Song::documentIdentity()`.


## Other findings

- The audition's command descriptions (`transport.audition_start`/`_stop`) still read "puts the mutes, the transport and the play position back exactly". After this fix that holds for the document the audition started in; an audition that outlived a project load now ends without touching the new document. I left the text alone because editing it moves the `ControlCommandsSnapshot` canary (`tools/mcp-zene-control/zene_control/commands_snapshot.json`), which a bug fix must not do. A one-line wording change plus snapshot regeneration is the follow-up if the owner wants the description to spell out the cross-document case.
- `Song::createNewProject()`'s no-template fallback ([src/core/Song.cpp:1965-2007](src/core/Song.cpp)) does not emit `Song::projectLoaded` (the template path and `loadProject` do). Nothing in this fix depends on that signal - the guard uses `documentIdentity()`, which `clearProject()` bumps on both paths - but a reader who looks for "the project was replaced" will find the signal fires on all routes except that install-data-missing fallback.
