ALREADY-FIXED

# Cluster 5401: creating stem tracks bypasses the project undo path

## Verdict

ALREADY-FIXED on this branch by commit `1ec0e0bd86d77f1de106247d75ee7df1f8949a8a`
("feat(stems): the GUI and an agent share the registered stem.* commands, four tracks one
undo step (Q050-035)"), verified an ancestor of HEAD `5f6b655e706baa07ea564be79b7d35a77171b516`
with `git merge-base --is-ancestor 1ec0e0bd86 HEAD` → EXIT=0 in this session.

The finding described the pre-fix GUI path: a private job manager inserted the four stem
tracks directly from `src/core/StemTrackBuilder.cpp:83-100` with no command or
`ProjectJournal` checkpoint, so Undo was not one reversible split operation. The fix routed
all production creation through the registered `stem.tracks_create` command, which wraps the
raw builder in a single recorded undo/redo action. The builder was deliberately left as an
unjournalled primitive used by both the initial creation and the redo lambda.

## Code on this branch that shows it is fixed

- `src/core/StemTrackBuilder.cpp:83` — still the raw primitive: `auto* track = new SampleTrack(container);`
  (and `new SampleClip(track)` at `:92`), with no journal call inside the builder itself. This
  is by design; see the redo note below.
- `src/core/ControlCommandsStems.cpp:257` — the sole production caller creates tracks via
  `StemTrackBuilder::createStemTracks(song, stems, position, name, &error)` inside
  `stemTracksCreate`.
- `src/core/ControlCommandsStems.cpp:268` — immediately after creation it records one step:
  `control::addUndoStep([ids]() { ... control::removeTrack(live); }, [song, stems, position, name, ids]() { ... createStemTracks(...) })`,
  with the undo removing all four tracks by id and the redo rebuilding them from the shared buffers.
- `src/core/ControlReversibility.cpp:147` — `addUndoStep` forwards to
  `journal->addJournalAction(std::move(undo), std::move(redo))`, i.e. a real `ProjectJournal`
  action, not a bare callback.
- `src/gui/StemSplitController.cpp:529` — the GUI split path no longer builds tracks itself:
  `completeJob` (`:513`) invokes the registered command `stem.tracks_create` through
  `ControlRegistry::instance()->invoke(...)`, so a click and an agent call share the journalled path.
- `src/core/ControlCommandsStems.cpp:524` — `stem.tracks_create` is registered
  `cmd.mutating = true`, and its result carries a `__transaction` checkpoint payload
  (`:292-297`) describing the one-step removal.
- `include/StemSeparation/StemTrackBuilder.h:40` — the builder runs on the GUI/application
  thread only, never the audio thread.

Siblings checked — no direct production bypass remains:

- `src/core/ControlCommandsStems.cpp:277` — the redo lambda re-calls
  `StemTrackBuilder::createStemTracks(song, stems, position, name)`; this second builder call
  must stay unjournalled or a redo would push a nested undo step. Correct as-is.
- `tests/src/core/StemSplitPipelineTest.cpp:436` and `:779` — direct builder calls are
  test-only uses of the primitive (`testStemTracksAreCreatedInTheSong`,
  `testStemTrackBuilderRejectsAnIncompleteSet`), not a production bypass.
- `src/gui/StemSplitController.cpp:429` — `startJob` invokes `stem.job_start` through the
  registry, and polling uses `stem.job_status` (`:483-486`); the whole GUI flow was migrated
  to the shared commands, so no GUI direct-builder path remains.

## Existing regression test (already on the branch, added by the fix commit)

`StemSplitPipelineTest::testGuiSplitSharesTheRegisteredCommandAndIsOneUndoStep`
(`tests/src/core/StemSplitPipelineTest.cpp:556`) drives the real controller, asserts exactly
one `stem.tracks_create` transaction was recorded (`:591`), then invokes `control.undo`
(`:593`) and asserts all four tracks are gone in one step (`:595`). The socket transcript in
`tests/stem_commands_lib.py:566-569` checks the same contract deterministically.

## Red/green proof performed in this session (step 4b)

No product code needed changing — the fix is commit `1ec0e0bd86`. To prove the regression
test catches the bug, I temporarily removed the `control::addUndoStep(...)` block from
`src/core/ControlCommandsStems.cpp` (saved as `logs/fix.patch`), rebuilt, and ran the test:

- `cmake --build build --target StemSplitPipelineTest -j4 > logs/build-2-mutation.log 2>&1; echo EXIT=$?`
  → EXIT=0
- `QT_QPA_PLATFORM=offscreen ./build/tests/StemSplitPipelineTest testGuiSplitSharesTheRegisteredCommandAndIsOneUndoStep > logs/test-2-mutation.log`
  → EXIT_TEST=1, `FAIL! ... 'undone.ok' returned FALSE. (cannot undo 'stem.tracks_create' ...
  [no journal step was recorded for this inverse ...])` at
  `tests/src/core/StemSplitPipelineTest.cpp(594)` (`logs/test-2-mutation.log`).

Then restored the original file (`cp logs/ControlCommandsStems.cpp.orig
src/core/ControlCommandsStems.cpp` → EXIT=0, `git diff --stat` empty, `git status --porcelain`
empty), rebuilt, and re-ran:

- `cmake --build build --target StemSplitPipelineTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?`
  → EXIT=0
- `QT_QPA_PLATFORM=offscreen ./build/tests/StemSplitPipelineTest testGuiSplitSharesTheRegisteredCommandAndIsOneUndoStep > logs/test-3.log`
  → EXIT_TEST=0, `PASS ... Totals: 3 passed, 0 failed` (`logs/test-3.log`).

Baseline (unmodified code, same command) also passed first:
`logs/build-1.log` EXIT=0, `logs/test-1.log` EXIT_TEST=0, `Totals: 3 passed, 0 failed`.

Note on the step-4b patch mechanics: `logs/fix.patch` is the diff of the temporary mutation
(removing `addUndoStep`). Applying it forward reproduces the bug; the tree was restored by
copying back the pristine file rather than `git apply`, with `git status` verified empty.

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check.log 2>&1; echo EXIT=$?`
  → EXIT=0, `RESULT: PASS` — fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity and file-length all PASS
  (`logs/feature-check.log`).

## Test matrix

- Normal path: the GUI controller creates four tracks through `stem.tracks_create` as one
  undo step; one `control.undo` removes all four (`testGuiSplitShares...:588-595`). Passed.
- Failure path: with the `addUndoStep` block removed (mutation), the same test fails
  deterministically at `:594` — `control.undo` refuses because no journal step was recorded.
  Passed as a red proof.
- Exhaustion: not applicable — no resource counter or bounded pool in this path; the builder
  validates all four stems first and is all-or-nothing (`StemTrackBuilder.cpp:65-76`).
- Reconfiguration: undo resolves live tracks by id via `trackWithId` (`ControlCommandsStems.cpp:272`)
  so an already-deleted track is skipped rather than dereferenced; redo rebuilds from the
  shared immutable `StemSet` (`:276-280`) instead of an XML snapshot, avoiding base64
  waveforms in the undo record.
- Audio thread: nothing on the render path allocates, locks, or logs; the builder runs on the
  GUI thread only (`StemTrackBuilder.h:40`). No realtime code changed.
- Platform: the commit `1ec0e0bd86` already carries Windows-path and snapshot evidence;
  this session changed no code.

## Self-check

- **Regression test fails without the fix and passes with it (exit codes).**
  No product change was needed (verdict ALREADY-FIXED). Mutation proof: removing
  `addUndoStep` → build EXIT=0, test EXIT=1 (`logs/build-2-mutation.log`,
  `logs/test-2-mutation.log`); restored → build EXIT=0, test EXIT=0
  (`logs/build-3.log`, `logs/test-3.log`). Baseline: build EXIT=0, test EXIT=0
  (`logs/build-1.log`, `logs/test-1.log`).
- **The test is deterministic.** It drives the real controller over a real offline job with
  the committed 458-byte stub model, waits on the progress dialog with
  `QTRY_VERIFY_WITH_TIMEOUT` (a condition wait, not a fixed sleep), then asserts track count
  and the single recorded transaction. No wall-clock timing in the assertion itself.
- **Fix at the cause and complete.** The production path is the single journalled command;
  every caller of the builder was enumerated by search — only `stemTracksCreate` (initial +
  redo) and two test-only calls. The redo's second builder call correctly stays unjournalled.
- **No collateral damage.** No code, save format, schema, or limit changed in this session;
  `git status` is clean. Old projects load exactly as before.
- **ALREADY-FIXED evidence.** `src/core/ControlCommandsStems.cpp:257,268,524`,
  `src/core/ControlReversibility.cpp:147`, `src/gui/StemSplitController.cpp:529`,
  commit `1ec0e0bd86` (ancestor of HEAD, verified EXIT=0).
- **Registration:** no product file added or changed, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` need no entry. The feature_check gate passes with
  0 changed files.
- **Realtime and undo:** nothing added on the audio thread; undo stays one honest step —
  the four tracks are removed by a single recorded action.

## Other findings

- None. The direct builder calls in tests are intentional primitive tests, not bypasses.
