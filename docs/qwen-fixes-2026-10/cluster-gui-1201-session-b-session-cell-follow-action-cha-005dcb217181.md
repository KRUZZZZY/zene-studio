FIXED

# cluster gui-1201-session-b-session-cell-follow-action-cha: the empty-cell refusal speaks a command key

Verdict: **REAL, FIXED**. The clip launcher shows `session.launch_slot`'s refusal for an empty cell in its
status line, and that refusal used to name the raw command key a script would call:
`slot (track 1, scene 1) is empty: there is no clip to launch; session.set_slot defines one`. That is the shape
T04 forbids (`~/.local/share/zene-bunny-fix/ux-sweep/ux-heuristics.md:32`: "raw ids or keys instead of names:
snake_case, ui.menu.x, UUIDs, enums (ugly)"). The fix rewrites the refusal's words at their source in core, so it
still says the way forward (T13, `ux-heuristics.md:38`) but in the launcher's own vocabulary - the cell's
`Edit Cell...` entry and a dropped audio file - and no key at all.

## Evidence of the defect (this branch, before the fix)

- `src/core/ControlCommandsSessionLaunch.cpp:148-153` (the finding's line 151, still the refusal): the empty-slot
  branch returned `"slot (track %1, scene %2) is empty: there is no clip to launch; session.set_slot defines one"`.
- The path to a person's eyes: `src/gui/SessionGridView.cpp:474-481` (`launchCell`) calls
  `report(run(QStringLiteral("session.launch_slot"), ...))` on the cell's `pressed` signal;
  `SessionGridView::report` (`src/gui/SessionGridView.cpp:291-298`) puts `result.errorMessage` into `m_notice`
  verbatim and also speaks it (`a11y::announceStatus`); `statusText` (`:271-274`) returns `m_notice` ahead of the
  grid summary, so the refusal - key included - stays on screen after the click until the next action succeeds.
  That "persisted in subsequent screenshots" in the finding's words is this line.
- Reproduced this session on the unmodified product code by the new test, which prints the exact string the sweep
  saw (`test-2-red.log`, EXIT=8):
  `FAIL!  : SessionGridViewTest::anEmptyCellSaysWhereToFillItNotTheCommandId() '!line.contains(QStringLiteral("session."))' returned FALSE. (slot (track 1, scene 1) is empty: there is no clip to launch; session.set_slot defines one)`
- The finding's own record agrees: evidence folder
  `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-57/chunk-08` (read this session:
  `final.md` carries the `b-session-cell-follow-action-chain` row and the shot list `shots:[28,29,31,33]`), and the
  same refusal text is on record as measured in `tools/crashbot/scenarios/session-basics-0001.json:83`.

## The fix (one message, at the source of the words)

`src/core/ControlCommandsSessionLaunch.cpp:150-153` now reads:

```
slot (track %1, scene %2) is empty: there is no clip to launch;
drop an audio file on it, or choose Edit Cell... from its menu, to give it one
```

and the running app replies exactly that (`test-7-apiproof-verbose.log`, the live socket line):

```
<- {"error":{"kind":"invalid_args","message":"slot (track 0, scene 0) is empty: there is no clip
   to launch; drop an audio file on it, or choose Edit Cell... from its menu, to give it one"},"id":105,"ok":false}
```

Why the words and not the panel, following the established repair for this defect class
(`docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-take-lane-audition-consolidate-34b5e30a245f.md`):
showing `ControlResult::errorMessage` in a status line is the app's normal convention, and the raw ids in refusal
prose are deliberate for the socket surface where a script addresses things by id. A panel-side humaniser would
have to parse English, and its own precedent (`spacedWords`, that report's round 2) deliberately leaves dotted ids
whole so an id a person may copy keeps its spelling. So the message a musician reads is written for a musician,
and the launcher - which changed nothing - keeps showing it verbatim. The reply's `kind` (`invalid_args`), every
schema, every command id and description, and `commands_snapshot.json` are untouched.

`Edit Cell...` is the first entry of a cell's own menu, offered for every cell, empty or not
(`src/gui/SessionGridMenus.cpp:184`), and dropping an audio file on a cell fills it
(`src/gui/SessionGridDrop.cpp:169-175`): both are true of the exact cell the refusal names. This is the same
shape the launcher already uses for its own empty state - `The session grid is empty: Grid... > Grid Size...
sizes it.` (`src/gui/SessionGridView.cpp:286`) - and the same shape the take-lanes repair used
("unfreeze it first (Unfreeze track, in the track's menu)").

## Siblings and other paths into the same words (checked, and what happened to each)

| Refusal | Site | Reaches the launcher status? | Action |
| --- | --- | --- | --- |
| empty slot | `ControlCommandsSessionLaunch.cpp:148-153` | yes - the reported path (`launchCell`, `SessionGridView.cpp:480`) | **rewritten** |
| column has no song track | `:155-161` | yes, same handler | no command key in it; unchanged |
| scene outside the grid | `:220-223` (`session.launch_scene`) | the scene arrows are built only for `scene < m_scenes` (`SessionGridView.cpp:222-229`), so a click cannot ask for an outside scene | unchanged; its `session.set_grid` is unreachable by a press |
| slot outside the grid | `ControlCommandsSessionShared.h:215-227` (`gridContains`, shared by every session command) | a press addresses a cell the grid drew, and `rebuild()` sizes the grid from the model (`SessionGridView.cpp:184-187`), so the address is always inside it; only another client shrinking the grid in the 150 ms between a refresh and a press could produce it, and that refusal says "outside the grid", not "empty" | unchanged, on purpose: the finding is the empty-cell refusal, and this message is shared by the whole `session.*` family |
| empty scene launch | `launchCells`, `:310-332` | skips an empty cell instead of refusing | no message, no sibling |
| no song loaded | `ControlCommandsSessionShared.h` (`sessionModelOrNull`) | yes | no command key in it; unchanged |

No header declaration changed (the message is a string literal inside a lambda), no other file was touched, and the
one test that asserts this refusal's prefix - `tests/control-session-lifecycle-transcript.py:271`, "is empty" in the
message - still passes (`test-4-family.log`, `ControlSessionLifecycleTranscript` Passed).

## Test matrix

| Path | Covered by |
| --- | --- |
| Failure: a press on an empty cell, the reported path | new `SessionGridViewTest::anEmptyCellSaysWhereToFillItNotTheCommandId`, first half: `QTest::mouseClick` on the real cell button, then the real status label - no `session.`, no `_`, still says "no clip to launch" and names `Edit Cell...` |
| Normal: the same press on a filled cell is accepted | same test, second half: the cell is filled, pressed again, and the status carries no refusal |
| Exhaustion / bound | the cell used is the grid's last one, `track 1, scene 1` of a 2 x 2 grid, so `%1`/`%2` formatting is exercised at the bound |
| Reconfiguration | the test sets the grid with `session.set_grid` first, and `GridRestorer` puts the 2 x 2 grid back; a resized grid is covered by its neighbour `anEmptyGridSaysWhereToSizeItNotTheCommandId` and by `aLargeGridIsDrawnWithBoundedCellWidgets`, both still green |
| The agent surface | `ControlSessionLifecycleTranscript` (socket, real binary) asserts the empty refusal is a typed `invalid_args` whose message contains "is empty"; `ControlSessionApiProof` (socket) prints the live reply (above) |
| Audio thread | nothing added on it: one string literal and its two `.arg()` calls, in a command handler on the GUI/reply thread; no `process*`, `play*`, render or mixer code touched |
| Supported platforms | `QStringLiteral` + `QString::arg` only; the test uses `QTest::mouseClick`, `QLatin1Char`, `QString::contains` - Qt 5.15-safe, no Qt-6-only API, no POSIX path handling, no `std::filesystem` |

## Determinism

The test drives real widget events (`QTest::mouseClick` on `SessionGridView::cellButton(1, 1)`, whose `pressed`
signal is wired to `launchCell`) and reads the view's own `statusLine()`. No sleeps, no `QTRY_*` wait, no timers,
no clock and no threads are used by it, and it asserts nothing that depends on the audio thread landing a launch:
the refusal is produced synchronously by the command, and `report()` calls `refresh()` in the same call. The only
time-dependent thing it touches is the view's own 150 ms refresh timer, which does not run during a
non-shown-window test and, if it did, would redraw the same `m_notice`.

## Commands run (EXIT codes copied from the logs)

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-session-cell-follow-action-cha-005dcb217181.r1/logs`,
`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-session-b-session-cell-follow-action-cha-005dcb217181`

| Step | Command | Exit |
| --- | --- | --- |
| RED build (new test, product untouched) | `cmake --build build --target SessionGridViewTest -j4 > LOGS/build-1-red.log 2>&1` | 0 |
| RED run, first assertion order | `ctest -R '^SessionGridViewTest$' --output-on-failure > LOGS/test-1-red.log 2>&1` (from `build/tests`); the shell printed `EXIT=8` for it, and the log holds the failing assertion | 8 |
| Assertions reordered so the key is the first complaint, rebuilt | `cmake --build build --target SessionGridViewTest -j4 > LOGS/build-2-red.log 2>&1` | 0 |
| **RED, final test, product untouched** | `ctest -R '^SessionGridViewTest$' --output-on-failure > LOGS/test-2-red.log 2>&1` | **8** |
| GREEN build (core + test) | `cmake --build build --target zene SessionGridViewTest -j4 > LOGS/build-3-green.log 2>&1` | 0 |
| GREEN run | `ctest -R '^SessionGridViewTest$' --output-on-failure > LOGS/test-3-green.log 2>&1` | **0** (1/1) |
| Family build | `cmake --build build --target SessionGridRecordTest SessionSubSceneGridTest SessionSchedulerRenderTest SessionPlaybackTest SessionPlaybackRenderTest RecordingPassTest -j4 > LOGS/build-4-family.log 2>&1` | 0 |
| Family run (10 tests) | `ctest -R '^(SessionGridViewTest\|SessionGridRecordTest\|SessionSubSceneGridTest\|SessionSchedulerRenderTest\|SessionPlaybackTest\|SessionPlaybackRenderTest\|RecordingPassTest\|ControlSessionLaunch\|ControlSessionLifecycleTranscript\|ControlSessionApiProof)$' --output-on-failure > LOGS/test-4-family.log 2>&1` | 0 (10/10) |
| 4b: product patch out | `git diff -- src/core/ControlCommandsSessionLaunch.cpp > LOGS/fix.patch` | 0 |
| 4b: revert | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene SessionGridViewTest -j4 > LOGS/build-5-reverted.log 2>&1` | 0 |
| 4b: **reverted run** | `ctest -R '^SessionGridViewTest$' --output-on-failure > LOGS/test-5-reverted.log 2>&1` | **8** |
| 4b: restore | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target zene SessionGridViewTest -j4 > LOGS/build-6-restored.log 2>&1` | 0 |
| 4b: **restored run** | `ctest -R '^SessionGridViewTest$' --output-on-failure > LOGS/test-6-restored.log 2>&1` | **0** |
| Live reply, socket (verbose) | `ctest -R '^ControlSessionApiProof$' -V > LOGS/test-7-apiproof-verbose.log 2>&1` | 0 |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gate-1-feature-check.log 2>&1` | 0 (`RESULT: PASS`, 8 rows PASS) |
| Pre-submit check (before the commit: the expected FAILs) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py WT <unit> > LOGS/check-1-precommit.log 2>&1` | 1 |

## Files changed

- `src/core/ControlCommandsSessionLaunch.cpp` (fork-NEW, `tests/fork-sources.txt:1954`) - one refusal's words.
- `tests/src/gui/SessionGridViewTest.cpp` (registered, `tests/upstream-modifications.txt:2560`) - the new test
  and its one helper, in the file that already covers this view.
- this report.

No registration list needed a new line: both files were already there, and no new file was added.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED with the final test and
  the product patch reverted by `git apply -R`: `LOGS/test-5-reverted.log` EXIT=**8**
  (`'!line.contains(QStringLiteral("session."))' returned FALSE. (slot (track 1, scene 1) is empty: there is no
  clip to launch; session.set_slot defines one)`); restored by `git apply`: `LOGS/test-6-restored.log` EXIT=**0**.
  The same pair was taken before the fix was written (`LOGS/test-2-red.log` EXIT=8 vs `LOGS/test-3-green.log`
  EXIT=0), and the family's other nine tests pass in the same state (`LOGS/test-4-family.log`, 10/10).
- **The test is deterministic.** No wall-clock timing, sleeps, threads or waits: it calls `QTest::mouseClick` on
  `cellButton(1, 1)` (the widget's `pressed` -> `launchCell` -> `session.launch_slot` -> `report` is synchronous)
  and reads `SessionGridView::statusLine()`; the setup is written through `session.set_grid` /
  `session.set_slot` and undone by the file's existing `GridRestorer`. No seam, environment variable or injected
  timestamp is needed - the refusal contains no time and no id, only the cell address it was given.
- **The fix is at the cause and complete.** One message, in the one handler that produces it (`registerLaunchSlot`,
  `ControlCommandsSessionLaunch.cpp:148-153`); the table above walks every other refusal of that handler, of the
  same command family, and of the launcher's other entry points, and says for each whether it reaches the status
  line and why it is or is not touched. No header declaration changed, so no other target includes a changed
  header; both targets that carry the string were rebuilt (`zene`, `SessionGridViewTest`). The one test that pins
  this refusal's prefix (`tests/control-session-lifecycle-transcript.py:271`) still passes, unchanged.
- **No collateral damage.** No reply field, error kind, schema, command id, description, undo step, save format or
  `commands_snapshot.json` byte changed - only the prose of one refusal. Nothing was added to persistence, so an
  old project loads and renders exactly as before; no limit or check was added, so no caller can be newly
  rejected. The family run includes the socket-driven proofs of the whole `session.*` group
  (`ControlSessionApiProof`, `ControlSessionLaunch`, `ControlSessionLifecycleTranscript`) and the playback/render
  path (`SessionPlaybackTest`, `SessionPlaybackRenderTest`, `SessionSchedulerRenderTest`, `RecordingPassTest`),
  10/10.
- **Not claimed: ALREADY-FIXED / FALSE-POSITIVE.** The verdict is FIXED; the raw key was still in the branch's
  code and in its output at the start of this session (`test-2-red.log`).
- **Realtime / undo / commands.** Nothing added runs on the audio thread: the change is one `QStringLiteral` and
  two `.arg()` calls in a command handler that answers the caller; no `process*`/`play*`/render/mixer symbol is
  touched. Undo: `session.launch_slot` is `not_mutating` and records no transaction (it did not before and does
  not now). No control command added or changed, so the `ControlCommandsSnapshot` canary does not move.
- **Sibling commands.** The diff touches one `session.*` command file, so the family is the `session.*` group:
  `session.launch_slot` (fixed), `session.launch_scene`/`session.stop_slot`/`session.stop_all` (same file, no
  refusal whose key is reachable from a press - see the table), `session.set_slot`/`session.clear_slot`/
  `session.clear`/`session.get_state`/`session.set_grid`/`session.set_quantisation`/`session.set_scene` (unchanged,
  and their shared `gridContains` refusal is analysed above), and the follow-action commands (unchanged; the one
  raw key left in that family is reported under Other findings, not fixed here).
- **GUI evidence.** No file under `src/gui/` changed, so the manifest's screenshot/recording rule for a GUI change
  does not apply; the regression test nevertheless drives the changed behaviour through the real widget
  (`QTest::mouseClick` on the cell button) and reads the real label a person reads, which is the same evidence
  without a picture.

## Other findings

- Same shape, not this finding, not fixed here: `src/core/ControlCommandsSessionFollow.cpp:295-296` refuses with
  `the cell at this address has no Follow Action chain yet: session.set_slot writes one, or pass 'actions' inline`,
  and `FollowActionEditor::apply` (`src/gui/FollowActionEditor.cpp:276-281`) shows that text to a person through
  `runCommand`. It is a different command (`session.follow_set` / `session.set_follow_actions`) and a different
  surface, outside this cluster's scope.
- Stale quotes of the old wording, left as historical records: `tests/src/core/SessionPlaybackRenderTest.cpp:238-239`
  (a comment), `docs/SESSION-PLAYBACK-SLICE0.md:233`, `docs/reports/SESSION-API-PROOF-2026-09-15.md:132`, and the
  `note` fields of `tools/crashbot/scenarios/session-basics-0001.json:83,130`. None asserts anything.
