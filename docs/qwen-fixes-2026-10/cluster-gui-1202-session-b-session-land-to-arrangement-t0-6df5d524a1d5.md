FIXED

# cluster gui-1202-session-b-session-land-to-arrangement-t0-6df5d524a1d5 — the landing guidance exposed internal session command keys

Verdict: **REAL, FIXED**. `session.arrangement_record_land`'s two refusals named the command ids
`session.stop_all`, `session.back_to_arrangement` and `session.arrangement_record_arm`; the launcher prints
`ControlResult::errorMessage` verbatim in its status line, so the sweep read those keys on screen. Both messages
now name the controls a person presses (`Stop all`, `Back to arrangement`, `Record to arrangement`), and a
regression test drives the real Land button and reads the real label it leaves behind. No file under `src/gui/`
changed. One commit, one regression test, RED and GREEN exit codes below.

## The finding

GUI sweep `050/m0-train-59`, chunk-06, severity ugly (T04, "raw ids or keys instead of names"): arm arrangement
recording, launch a clip, try Land while the session runs, stop the session, try Land again - "The Session panel
exposed internal command keys in its guidance, including `session.stop_all`, `session.back_to_arrangement` and
`session.arrangement_record_arm`, in the message region around x900-1100."

## Verdict: REAL — the code and its output on this branch, before the change

- `src/core/ControlCommandsSessionRecordLand.cpp:129-133`, the finding's `:131` (same refusal, one line moved):
  `"%1 recorded launch(es) have not stopped yet: %2. End the session (session.stop_all, or
  session.back_to_arrangement) and land again - nothing was consumed."` This is the refusal the reported repro
  meets: press Land while a recorded launch is still playing.
- `src/core/ControlCommandsSessionRecordLand.cpp:531-533`, the other refusal this verb answers with, from the
  "stop the session, then land again" half of the same repro: `"nothing has been recorded: arm
  session.arrangement_record_arm, perform, and stop the session before landing"`.
- The path to a person's eyes: `src/gui/SessionTransportBar.cpp:48-53` (`say()`) puts
  `result.errorMessage` into the row's status label verbatim and speaks it, `:90-92` is the Land handler that
  hands it that refusal, and `src/gui/SessionGridView.cpp:94` puts the row in the launcher, above the cells the
  sweep photographed. `SessionTransportBar` shows that one label a person reads - nothing humanises the text.
- The intended contract: T04 of the sweep's heuristics (`ux-heuristics.md:32`, quoted with its number in
  `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-take-lane-audition-consolidate-34b5e30a245f.md:8`: "raw ids
  or keys instead of names: snake_case, ui.menu.x, UUIDs, enums (ugly)"). The same defect class was repaired the
  same way for `session.launch_slot` in
  `docs/qwen-fixes-2026-10/cluster-gui-1201-session-b-session-cell-follow-action-cha-005dcb217181.md`.
- Reproduced this session on the unmodified product code by the new test (`test-10-red-final.log`, EXIT=8):
  `FAIL!  : SessionTransportBarTest::aRefusalSaysWhichControlToPressNotTheCommandKey()
  'saysControlNotKey(openLaunch, "Stop all")' returned FALSE. (1 recorded launch(es) have not stopped yet:
  (track 0, scene 0) from tick 0. End the session (session.stop_all, or session.back_to_arrangement) and land
  again - nothing was consumed.)`
- The same two strings on the running binary before the change are on record in the working tree's history of
  this job: the first RED pair printed them from the label (`test-2-red-gui.log`), and the earlier report
  `docs/qwen-fixes-2026-10/cluster-2994.md:27` quotes the first verbatim as it then read.

## The fix (two messages, at the source of the words)

`src/core/ControlCommandsSessionRecordLand.cpp`:

- `:132-136` now reads `"... End the session (Stop all, or Back to arrangement) and land again - nothing was
  consumed."`, with a comment above it saying why (`SessionTransportBar::say` shows it verbatim, T04).
- `:534-536` now reads `"nothing has been recorded: arm Record to arrangement, perform, and stop the session
  before landing"`.

The names are the ones on screen, not invented: `Stop all` is the launcher's own button text
(`src/gui/SessionGridView.cpp:110`, accessible name "Stop all clips" at `:111`), `Back to arrangement` is the
row's button (`src/gui/SessionTransportBar.cpp:74`) and `Record to arrangement` is its arm toggle (`:72`). Both
messages keep the address of what is wrong (`(track 0, scene 0) from tick 0`) - the guidance still says which
launch is open, it just stops naming the verb a script would call.

The check that follows is untouched: `session.arrangement_record_land` still refuses with `invalid_args`, still
consumes nothing, still takes one composite journal checkpoint, and the ring-full path still reports stranded
starts as `stop_dropped` instead of refusing.

## Siblings and every other path into the same words (checked, and what happened to each)

| Refusal / message | Site | Reaches the row's status line? | Action |
| --- | --- | --- | --- |
| open launch (the reported path) | `ControlCommandsSessionRecordLand.cpp:129-136` | yes - the Land button (`SessionTransportBar.cpp:90-92`) | **rewritten** |
| empty ring | `ControlCommandsSessionRecordLand.cpp:531-537` | yes: `recorded()` is cumulative, so the Land button stays enabled after a pass drained the ring, and the next press gets this refusal (the second half of the repro) | **rewritten** |
| ring full (`ringFull`) | `ControlCommandsSessionRecordLand.cpp:150-160` | no refusal at all - the pass drains and reports `stop_dropped` (cluster-2994's contract) | unchanged, and the new test does not go near it |
| `session.set_follow_actions` refusal | `ControlCommandsSessionFollow.cpp:501-506` | yes (the row's Follow Actions toggle) | no command key in it ("no song: there is no session to toggle"); unchanged |
| `session.arrangement_record_arm` / `session.back_to_arrangement` refusals | `ControlCommandsSessionRecord.cpp:93` and `:177` via `sessionModelOrNull` (`ControlCommandsSessionShared.h:198-209`) | yes (the row's other two controls) | the only failure is "this instance has no song ..."; no key; unchanged |
| `cmd.description` of `session.arrangement_record_land` (`:499-509`) and of its siblings | command metadata | **no** - descriptions are the API surface a script reads, and the row sets no tooltip from them (the sweep recorded `tooltip ''`) | deliberately unchanged, so `commands_snapshot.json` and the ControlCommandsSnapshot canary do not move |
| code comments naming the ids (`ControlCommandsSessionRecord.cpp:43`, `:81`) | developer prose | no | unchanged |

No declaration changed (both messages are string literals inside functions), so no target that includes a header
needed a rebuild beyond the two that carry the strings.

## Test matrix

| Path | Covered by |
| --- | --- |
| Failure: Land pressed while a recorded launch is still open, the reported path | new `SessionTransportBarTest::aRefusalSaysWhichControlToPressNotTheCommandKey`, first phase: the row's own `QToolButton::click()`, then its status label - no `session.`, no `_`, names `Stop all` and `Back to arrangement` |
| Failure: Land pressed with the ring empty (the repro's second half) | same test, third phase: the refusal names `Record to arrangement` and carries no key |
| Normal path: the same press lands the take and the refusal clears | same test, second phase: `recordStop` then the same click - the status label is empty and the pass reports one clip (live run below: `'clips': 1`) |
| Exhaustion: a full ring skips the open-starts refusal | unchanged code; `ControlSessionRecordLandTest::aRingThatFillsWhileCellsPlayStillLands` and `::aWorstCasePerformanceLandsWholly` in the family run |
| Reconfiguration: grid shrink / column without a song track / removed cell | unchanged code; `ControlSessionRecordLandTest::aColumnWithoutASongTrackAndAnEmptySpanAreReportedNotLanded`, `::aRemovedSceneCellIsReportedNotLandedWithTheGridCellReason` and `::aRemovedGridTrackCellIsReportedNotLandedWithTheGridCellReason`, in the family run |
| Audio-thread constraints | no `process`/`play`/render/mixer symbol touched: both strings are built in a command handler that already built them, on the GUI caller's thread; nothing new allocates, locks, waits or logs on the audio thread |
| Supported platforms | `QStringLiteral`, `QString::arg`, `QString::contains`, `QLatin1String` only - Qt 5.15-safe, no Qt-6-only API, no POSIX path handling, no `std::filesystem` |

## Determinism

The test drives the real widget (`QToolButton::click()` on the row's Land and Record buttons) and the recorder's
public push API with explicit ticks (`recordStart(0, 0, 0)`, `recordStop(0, 0, 96)` - the values the audio thread
would push). No sleeps, no `QTRY_*`, no clock, no threads: the click handler invokes the command synchronously
and calls `refresh()` itself, so the row's 1 s refresh timer never has to fire, and the assertions read the label
the handler just wrote. The test drains the recorder ring before and after its run, so a neighbour test's
leftovers cannot reach it (the ring state is the only shared state it touches), and it arms/disarms through the
row's own toggle rather than assuming an order.

## Commands run (EXIT codes copied from the logs)

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-b-session-land-to-arrangement-t0-6df5d524a1d5.r1/logs`,
`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-b-session-land-to-arrangement-t0-6df5d524a1d5`

| Step | Command | Exit |
| --- | --- | --- |
| Build, first RED version of the tests (core + panel) | `cmake --build build --target ControlSessionRecordLandTest SessionTransportBarTest -j4 > LOGS/build-1-red.log 2>&1` | 0 |
| First RED run, core test | `cd build/tests && ctest -R '^ControlSessionRecordLandTest$' --output-on-failure > LOGS/test-1-red-core.log 2>&1` | 8 |
| First RED run, panel test | `ctest -R '^SessionTransportBarTest$' --output-on-failure > LOGS/test-2-red-gui.log 2>&1` | 8 |
| Build with the fix | `cmake --build build --target zene ControlSessionRecordLandTest SessionTransportBarTest -j4 > LOGS/build-2-green.log 2>&1` | 0 |
| GREEN, core test | `ctest -R '^ControlSessionRecordLandTest$' --output-on-failure > LOGS/test-3-green-core.log 2>&1` | 0 |
| GREEN, panel test | `ctest -R '^SessionTransportBarTest$' --output-on-failure > LOGS/test-4-green-gui.log 2>&1` | 0 |
| Family build | `cmake --build build --target ControlSessionRecordLandUndoTest ControlSessionRecordLandPlaybackTest SessionArrangementRecordTest -j4 > LOGS/build-3-family.log 2>&1` | 0 |
| Family run (5 tests) | `ctest -R '^(ControlSessionRecordLandTest\|ControlSessionRecordLandUndoTest\|ControlSessionRecordLandPlaybackTest\|SessionArrangementRecordTest\|SessionTransportBarTest)$' --output-on-failure > LOGS/test-5-family.log 2>&1` | 0 (5/5) |
| 4b: product patch out | `git diff -- src/core/ControlCommandsSessionRecordLand.cpp > LOGS/fix.patch` | 0 |
| 4b: revert | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene ControlSessionRecordLandTest SessionTransportBarTest -j4 > LOGS/build-4-reverted.log 2>&1` | 0 |
| 4b: **reverted run** (test must fail) | `ctest -R '^(ControlSessionRecordLandTest\|SessionTransportBarTest)$' --output-on-failure > LOGS/test-6-reverted.log 2>&1` | **8** |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target zene ControlSessionRecordLandTest SessionTransportBarTest -j4 > LOGS/build-5-restored.log 2>&1` | 0 |
| 4b: **restored run** (test must pass) | `ctest -R '^(ControlSessionRecordLandTest\|SessionTransportBarTest)$' --output-on-failure > LOGS/test-7-restored.log 2>&1` | **0** (2/2) |
| Gates, first pass | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1-feature-check.log 2>&1` | 1 - `FAIL file-length: NEW: new file over 500 lines: tests/src/core/ControlSessionRecordLandTest.cpp (512)` |
| That FAIL, fixed the honest way: the core test file already sat close to the ratchet's 500 code lines, and the gate measured 512 with the new test in it - so the assertions were **moved onto the panel test** (the surface the finding measured) and the core test file restored to its base state | `git diff -- tests/src/core/ControlSessionRecordLandTest.cpp > LOGS/core-test-revert.patch && git apply -R LOGS/core-test-revert.patch` | 0 |
| Build, final test version | `cmake --build build --target SessionTransportBarTest -j4 > LOGS/build-7-green3.log 2>&1` | 0 |
| GREEN, final test version | `ctest -R '^SessionTransportBarTest$' --output-on-failure > LOGS/test-9-green3.log 2>&1` | 0 |
| 4b again with the final test: patch out, rebuild | `git diff -- src/core/ControlCommandsSessionRecordLand.cpp > LOGS/fix.patch && git apply -R LOGS/fix.patch`, then `cmake --build build --target zene SessionTransportBarTest -j4 > LOGS/build-8-red-final.log 2>&1` | 0 |
| 4b: **final RED** | `ctest -R '^SessionTransportBarTest$' --output-on-failure > LOGS/test-10-red-final.log 2>&1` | **8** |
| 4b: restore, rebuild | `git apply LOGS/fix.patch`, then `cmake --build build --target zene SessionTransportBarTest -j4 > LOGS/build-9-restored-final.log 2>&1` | 0 |
| 4b: **final GREEN** | `ctest -R '^SessionTransportBarTest$' --output-on-failure > LOGS/test-11-restored-final.log 2>&1` | **0** |
| Final family build | `cmake --build build --target zene ControlSessionRecordLandTest SessionTransportBarTest -j4 > LOGS/build-10-family-final.log 2>&1` | 0 |
| Final family run (5 tests) | `ctest -R '^(ControlSessionRecordLandTest\|ControlSessionRecordLandUndoTest\|ControlSessionRecordLandPlaybackTest\|SessionArrangementRecordTest\|SessionTransportBarTest)$' --output-on-failure > LOGS/test-12-family-final.log 2>&1` | 0 (5/5) |
| Live socket: the real binary, both refusals | `cd tests && QT_QPA_PLATFORM=offscreen python3 LOGS/live-guidance-check.py WT/build/zene > LOGS/test-13-live-socket.log 2>&1` | 0 |
| Gates, final | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-2-feature-check.log 2>&1` | **0**, `RESULT: PASS` (8 rows PASS) |
| Pre-submit check before the commit (the expected FAILs: nothing committed, dirty tree, report missing) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py WT gui-1202-session-b-session-land-to-arrangement-t0-6df5d524a1d5 > LOGS/check-1-precommit.log 2>&1` | 1 |

The one intermediate failure of my own making, recorded rather than hidden: the first version of the final test
read every label in the row, so "3 event(s) recorded" made the "refusal cleared" assertion fail
(`test-8-green2.log`, EXIT=8). The helper was changed to read the refusal label by the role it is announced
under, and `test-9-green3.log` (EXIT=0) is that version.

Live output of the running binary after the fix (`LOGS/test-13-live-socket.log`, EXIT=0):

```
open launch refusal: '1 recorded launch(es) have not stopped yet: (track 0, scene 0) from tick 0. End the
  session (Stop all, or Back to arrangement) and land again - nothing was consumed.'
landed: {'armed': True, 'clips': 1, 'collapsed': 0, 'dropped': 0, 'events': 2, 'landed': [{'clip': 'clip-12',
  'content': 'midi_pattern_copied', 'landed': True, 'length': 111, 'name': 'take', 'pattern': 1, 'position': 0,
  'scene': 0, 'start_tick': 0, 'stop_tick': 111, 'track': 'trk-2', 'track_index': 0}], 'pairs': 1, 'recorded': 2,
  ... 'skipped_columns': 0, 'unmatched_stops': 0}
empty ring refusal: 'nothing has been recorded: arm Record to arrangement, perform, and stop the session before
  landing'
RESULT: PASS
```

## Files changed

- `src/core/ControlCommandsSessionRecordLand.cpp` (fork-NEW, `tests/fork-sources.txt:1963`) - two message strings
  and one comment.
- `tests/src/gui/SessionTransportBarTest.cpp` (existing, `tests/all-sources.txt:3642`) - one test and two helpers,
  in the file that already covers this row.
- this report.

No registration list needed a new line: both files were already registered, and no new file was added
(`feature_check`'s `fork-sources`, `all-sources-reproduce` and `no-upstream-regression` rows all exit 0).

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Final pair, the same test binary and the same build tree: reverted `LOGS/test-10-red-final.log` EXIT=**8** -
  `'saysControlNotKey(openLaunch, "Stop all")' returned FALSE. (1 recorded launch(es) have not stopped yet:
  (track 0, scene 0) from tick 0. End the session (session.stop_all, or session.back_to_arrangement) and land
  again - nothing was consumed.)`; restored `LOGS/test-11-restored-final.log` EXIT=**0**. The same pair earlier
  in the session, before the test was reshaped: `test-6-reverted.log` EXIT=8 vs `test-7-restored.log` EXIT=0.
  The family's other four tests pass in the final state (`test-12-family-final.log`, 5/5, EXIT=0).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** The test uses no sleeps, no clock, no
  timers and no threads: it clicks the row's own `QToolButton`s (`click()` emits `clicked` synchronously), pushes
  recorder events through the public API with explicit ticks (`recordStart(0, 0, 0)` / `recordStop(0, 0, 96)`),
  and reads the label the handler wrote in the same call. The row's 1 s refresh timer is never needed - each
  click handler already calls `refresh()`. Shared state is drained at the start and end of the test, and arming
  goes through the row's own toggle, so no test-order assumption is left. The live socket script is evidence, not
  the regression test, and it uses the harness's bounded waits, not free-running sleeps for assertions.
- **"The fix is at the cause and complete: every caller and sibling checked."** The cause is the prose the command
  returns; both of its refusals are rewritten, and the table above walks the row's other two controls, the
  ring-full path, the command descriptions (deliberately left as API text, so `commands_snapshot.json` does not
  move) and the code comments. `session.arrangement_record_land` keeps its id, both schemas, its `invalid_args`
  kind, its no-consumption rule and its one-composite-checkpoint undo; no other caller of these strings exists
  (`grep` of `session.` in `src/` found the two replaced ones, four `description` strings and comments - the
  table lists them all).
- **"No collateral damage: old projects and saved data load as before; no new limit or check."** The change is
  prose in a command handler: no save format, journal, schema, command id, result field, error kind or undo step
  changed, and nothing was added to persistence, so a project saved before loads exactly as it did. No limit or
  check was added, so no caller can be newly rejected. The `doc-figures`, `no-tautology` and `check-namespace`
  gate rows exit 0 and the family's socket-side and render-side tests pass.
- **"If the verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract."** Not claimed - the verdict is
  FIXED, and the keys were still in this branch's product code and in its output at the start of this session
  (`test-10-red-final.log`, and the pre-fix strings at `src/core/ControlCommandsSessionRecordLand.cpp:131` and
  `:532`).
- **GUI evidence.** No file under `src/gui/` changed, so the manifest's screenshot/recording rule for a GUI change
  does not apply. The regression test nevertheless drives the changed entry point itself - the row's Land button,
  pressed twice more after the reported flow - and reads the label a person reads, and the live socket run above
  shows the same two sentences coming out of the real binary.
- **Realtime / undo / commands.** Nothing added runs on the audio thread: two `QStringLiteral`s and their `.arg()`
  calls in a command handler that already built them, on the caller's thread; no `process*`/`play*`/render/mixer
  symbol is touched. Undo is unchanged: the pass still takes its one composite checkpoint, and both refusals still
  happen before anything is consumed or checkpointed. No control command was added or changed, so the
  ControlCommandsSnapshot canary does not move.
- **Provenance of the numbers above.** Every exit code is copied from the named log in `LOGS`; the two gate tables
  and the pre-submit table are those files' last lines. The one thing not claimed: I did not run the whole ctest
  suite (thousands of tests), only the five-test family that covers this verb and this row, plus the gates.

## Other findings

- `src/core/ControlCommandsSessionAudioRecord.cpp:369` still names `session.stop_slot` / `session.stop_all`, but in
  `cmd.description` (the text a script reads from `control.commands_list`), not in anything a panel shows - and
  the snapshot canary would move if it changed. Out of this cluster's scope; left alone.
- `src/core/ControlCommandsSessionFollow.cpp:295-296` refuses a cell with no Follow Action chain naming
  `session.set_slot`, and `FollowActionEditor::apply` shows that text to a person. A different command and a
  different surface; already reported by
  `cluster-gui-1201-session-b-session-cell-follow-action-cha-005dcb217181.md`, not fixed here.
- Stale quotes of the old wording, left as historical records (none asserts anything):
  `docs/qwen-fixes-2026-10/cluster-2994.md:27,90,124`, `docs/bunny-fixes-2026-10-05/gui/batch-11.md:52`,
  `tools/crashbot/scenarios/session-basics-0001.json` notes, and the code comments in
  `src/core/ControlCommandsSessionRecord.cpp:43,81`.
