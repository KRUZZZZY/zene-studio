FIXED

# new-p9-424: A failed slot release is ignored by the grid

## Verdict: REAL, fixed

The cell's `released` lambda in `SessionGridView::rebuild()` invoked
`session.release_slot` and discarded its `ControlResult`, then called `refresh()`
directly (pre-fix `src/gui/SessionGridView.cpp:243-246`). The release handler
genuinely fails when the bounded scheduler queue is full
(`src/core/ControlCommandsSessionPerform.cpp:83-86`, queue capacity 256 in
`include/SessionScheduler.h:225`, `enqueue()` dropping at
`src/core/SessionScheduler.cpp:265-275`), but nothing surfaced it: `m_notice` was
never set and no a11y announcement fired, unlike the press half
(`launchCell`, `report(run(...session.launch_slot...))`), `stopColumn`, stop-all
and scene launch, which all route through `report()` (`src/gui/SessionGridView.cpp:330-337`
pre-fix). A held Gate/Repeat clip whose release was dropped kept sounding with no
visible error.

## Fix (GUI-side only, no command/schema change)

- `include/SessionGridView.h:122` + `src/gui/SessionGridView.cpp:519`: new
  `releaseCell(track, scene)`, the release-half sibling of `launchCell`.
- `src/gui/SessionGridView.cpp:243`: the `released` signal now calls `releaseCell`.
- `releaseCell` runs `session.release_slot`; on failure it calls `report(result)`
  (status notice + Assertive a11y announcement + refresh, the established path).
  On success it calls only `refresh()`, deliberately NOT `report()`: `report()`
  clears `m_notice` on success (`src/gui/SessionGridView.cpp:332`), which would
  erase a preceding press refusal (an empty cell's "no clip to launch", whose
  release still queues successfully). The pre-existing empty-cell test still passes.
- No audio-thread code touched: `requestRelease`/`enqueue` is a lock-free atomic
  push on the model/GUI thread; the fix only reads the returned result on the GUI
  thread. No undo/saved-project impact (`session.release_slot` is registered
  NotMutating, playback state only). No new control commands.
- Sibling checked and explicitly left out of scope: `src/core/LaunchBindings.cpp:180`
  (MIDI-note release) also discards `requestRelease(...)`'s bool, but it is core
  code with no GUI status line to report to; giving it a reporting surface is a
  separate design question, not this finding (see Other findings).

## Regression test

`tests/src/gui/SessionGridViewTest.cpp:708` `aRefusedReleaseIsShownInTheStatusLine`
(ctest target `SessionGridViewTest`). Deterministic, no sleeps/races in the fill:
the dummy device's processing is stopped (`stopProcessing()`, the
`SessionAudioRecordTest.cpp:140` fixture pattern) so nothing drains the queue; the
queue is drained once via `processAudio`; a filled cell is pressed with
`QTest::mousePress` (launch enqueues); the queue is filled synchronously with
`requestStop(999, ...)` until `commandQueueSpace() == 0` (`SessionAudioRecordTest.cpp:580-583`
pattern); `QTest::mouseRelease` sends the release. The status line is captured,
then cleanup restarts the device, runs `session.stop_all` and waits for the column
to go idle before asserting `statusLine()` contains
"the session command queue is full" and that `droppedCommands()` advanced.
An env-gated `grab()` (`ZENE_REFUSED_RELEASE_SHOT`, the sibling
`ZENE_GRID_SIZE_DIALOG_SHOT` pattern) captured the grid after the refused release:
the status line reads "the session command queue is full" above the grid.

## Commands and EXIT codes (logs in .../runs/new-p9-424.r1/logs/)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target SessionGridViewTest -j4` | 0 | build-1-red.log |
| RED test | `ctest -R '^SessionGridViewTest$' --output-on-failure` (from build/tests) | 8 | test-1-red.log (only the new test fails: status "2 tracks, 2 scenes") |
| GREEN build | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | build-2-green.log |
| GREEN test | same ctest | 0 | test-2-green.log |
| 4b revert patch | `git diff -- include/SessionGridView.h src/gui/SessionGridView.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | fix.patch |
| 4b reverted build | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | build-10-reverted2.log |
| 4b reverted test | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 8 | test-10-reverted2.log (new test FAILs on the assertion) |
| 4b restore patch | `git apply .../logs/fix.patch` | 0 | |
| 4b restored build | `cmake --build build --target zene SessionGridViewTest -j4` | 0 | build-11-restored2.log |
| 4b restored test | `ctest -R '^SessionGridViewTest$' --output-on-failure` | 0 | test-11-restored2.log |
| Family build | `cmake --build build --target SessionGridRecordTest SessionSubSceneGridTest -j4` | 0 | build-5-family.log |
| Family test | `ctest -R 'SessionGrid\|SessionSubSceneGrid' --output-on-failure` | 0 | test-6-family.log (100%, 3 tests) |
| Header includers build | `cmake --build build --target AccessibilityWalkTest SessionCellPlaybackMenuTest SessionLibrarySaveTest TouchWorkspaceTest -j4` | 0 | build-6-includers.log |
| Header includers test | `ctest -R '^(AccessibilityWalkTest\|SessionCellPlaybackMenuTest\|SessionLibrarySaveTest\|TouchWorkspaceTest)$' --output-on-failure` | 0 | test-7-includers.log |
| Screenshot run | `ZENE_REFUSED_RELEASE_SHOT=.../logs/refused-release-status.png ./SessionGridViewTest aRefusedReleaseIsShownInTheStatusLine` | 0 | test-8-shot.log |

Note: the first family run (test-5-family.log, EXIT 8) only failed because
`SessionGridRecordTest`/`SessionSubSceneGridTest` binaries had not been built in
this worktree ("Could not find executable"); after building them the family run
passes (test-6-family.log, EXIT 0).

Screenshot `refused-release-status.png` sha256
a45f105d1f12495bfbf40658c826ad09c45dd025cc43d6880cd61cc9e395a628 — viewed this
session: status line "the session command queue is full" over the 2x2 grid with
the snare cell. The control-socket harness cannot produce this state (the dummy
device drains the queue in real time and the harness has no widget mouse
injection), so the capture is the in-test `grab()` of the real widget driven by
`QTest::mousePress`/`mouseRelease`, the pattern sibling GUI fixes (gui-1203,
grid-size dialog) use.

## Gates

`python3 .../feature_check.py <worktree>` EXIT 0 — all PASS (fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity "no new item in your files", file-length "no new item in
your files"). Log: feature-check.log. No new files; `SessionGridView.h` was
already in `tests/fork-sources.txt` and the test file already registered.

## Self-check

- Repro before fix: yes — RED run test-1-red.log, exit 8, only the new test fails
  with status "(2 tracks, 2 scenes)" (no queue-full notice).
- Fails without fix / passes with: yes — 4b cycle test-10-reverted2.log EXIT 8,
  test-11-restored2.log EXIT 0, both re-run this session with the final test.
- No-completion-claims-without-evidence: every EXIT above copied from its log run.
- Skip introduced: none (`QSKIP`/`QEXPECT_FAIL`/etc. absent); the test runs in the
  normal suite with no env var.
- Complexity: `releaseCell` CCN 2; feature_check complexity PASS.
- Scope discipline: product change is GUI-side only (one new private method +
  one connect line + its declaration); core handler, scheduler, command schema
  and reversibility unchanged. `LaunchBindings.cpp:180` deliberately untouched
  (no reporting surface in core; listed below).
- Collateral: full `SessionGridViewTest` (incl. the empty-cell press-refusal
  test that pins the `m_notice`-preservation pitfall), `SessionGridRecordTest`,
  `SessionSubSceneGridTest` and all other `SessionGridView.h` includer tests pass.
- Realtime/undo/commands: no audio-thread change; no new control command; no
  saved-data change.

## Other findings

- `src/core/LaunchBindings.cpp:180`: the MIDI-note release path also discards
  `requestRelease(...)`'s bool. Same dropped-release symptom, but core has no
  GUI status channel to report to; left as a follow-up, not silently copied.
