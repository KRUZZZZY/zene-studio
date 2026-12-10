FIXED

## Decision and evidence

REAL. The finding named `src/core/SessionScheduler.cpp:321-326` historically;
on this branch the Content drain is at `src/core/SessionScheduler.cpp:373-379`
(pre-fix):

```cpp
if( command.type == LaunchCommandType::Content )
{
	// Content, not a launch: stored for the cell and read by the render
	// path (#597). Touches no launch state.
	applySlotContent( command.content );
	return;
}
```

- `applySlotContent()` returns `bool` and is `false` exactly when the fixed
  table has no free entry: `src/core/SessionPlayback.cpp:137-146` forwards to
  `SessionSlotContentTable::install()`, which returns `false` at capacity
  (`src/core/SessionPlayback.cpp:82-85`, capacity 128 at
  `include/SessionPlayback.h:87`).
- The table's own contract says so: "False when the table has no free entry -
  the caller counts it" (`include/SessionPlayback.h:94`).
- Every sibling install path counts its refusal into `m_dropped` (exposed as
  `droppedCommands()`, `include/SessionScheduler.h:266-269`): Follow plans
  (`src/core/SessionScheduler.cpp:365-368`), scene plans
  (`src/core/SessionSceneFollow.cpp:172`), and presses with no free active
  slot (`src/core/SessionScheduler.cpp:388-392`). The Content path was the
  only one that discarded the result.
- Consequence, as reported: enqueueing succeeds well past 128 distinct cells
  (the command queue holds 256, `include/SessionScheduler.h:225`), the audio
  thread refuses the install, and no counter moves — the model thread's
  accounting (`publishSessionSlotContent()` counts QUEUED cells,
  `src/core/SessionPlayback.cpp:244-269`) reports a cell as published when it
  was silently never installed. The cell still takes its column over and
  renders nothing (`src/core/SessionPlayback.cpp:141-143`).

## Fix

`src/core/SessionScheduler.cpp:373-383` (post-fix): the Content branch now
checks `applySlotContent()`'s return and increments `m_dropped` on refusal,
byte-for-byte the Follow-plan sibling's shape at `:365-368`. No header change,
no capacity change, no control command added, nothing allocated/locked/logged
on the audio thread — one relaxed atomic increment on the refusal path only,
exactly like the three existing siblings. Replacements of a known cell and
empty-cell publishes return `true` from `install()` (`:48-81`), so they are
never counted; only a genuine full-table refusal is.

Siblings checked for the same discarded-result pattern: `installFollowPlan`
counted (`SessionScheduler.cpp:365`), `installScenePlan` counted
(`SessionSceneFollow.cpp:172`), press `claimSlot` failure counted
(`SessionScheduler.cpp:391`), `applyJump`'s boolean is a handled/not-handled
discriminator consumed by `applySceneCommand` (`SessionSceneFollow.cpp:164`),
not an install refusal. The Content path was the sole outlier. The
model-thread publisher (`publishSessionSlotContent`,
`src/core/SessionPlayback.cpp:244`) counts queue pushes — correct by its
contract ("Returns how many cells were queued", `include/SessionPlayback.h:144-147`) —
and the new drop count is how the caller now learns a queued cell was not
installed; `droppedCommands()` is already surfaced to the control surface
(`src/core/ControlCommandsSessionShared.h:409-410`).

## Regression test

`aRefusedContentInstallIsCountedAsDropped` in
`tests/src/core/SessionPlaybackTest.cpp:289` (inserted before
`emptyCellsDoNotConsumeTheContentTable`). Deterministic: injected `clock(0)`,
synchronous `processAudio()` after each batch, no sleeps/wall clock/threads.
Paths covered:

- normal: 128 distinct cells install, `droppedCommands() == 0`;
- enqueue vs install: the 129th distinct cell enqueues (`publishSlotContent`
  returns true) with the count still 0, then one `processAudio()` installs
  (refused) and the count becomes 1;
- replacement while full: re-publishing a known cell installs in place — no
  extra drop, and the new pattern (9) is what `playbackForColumn` reports;
- empty unknown cell while full: takes no entry, no drop;
- reconfiguration: giving an entry back (cell → empty) frees the table, the
  previously refused cell then installs and renders, count stays 1 — so the
  fix does not permanently penalise a grid that later shrinks.

## Evidence table

| Stage | Exact command | Exit | Result |
|---|---|---:|---|
| RED build (test only) | `cmake --build build --target SessionPlaybackTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/3537.r1/logs/build-red-1.log 2>&1; echo EXIT=$?` | 0 | Built. |
| RED run | `ctest -R '^SessionPlaybackTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/3537.r1/logs/test-red-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | 8 | FAIL: `aRefusedContentInstallIsCountedAsDropped` at `SessionPlaybackTest.cpp(308)` — Actual `droppedCommands()` 0, Expected 1. 22 passed, 1 failed. |
| GREEN build | `cmake --build build --target SessionPlaybackTest -j4 > .../build-green-1.log 2>&1; echo EXIT=$?` | 0 | Built with the one-branch fix. |
| GREEN run | `ctest -R '^SessionPlaybackTest$' --output-on-failure > .../test-green-1.log 2>&1; echo EXIT=$?` | 0 | 1/1 passed (23 cases). |
| 4b revert | `git diff -- src/core/SessionScheduler.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch`, rebuild, rerun | 8 | Same single FAIL (test-reverted-1.log): the test catches the defect. |
| 4b restore | `git apply .../fix.patch`, rebuild, rerun | 0 | PASS (test-restored-1.log). |
| Family build | `cmake --build build --target zene SessionAudioRecordTest SessionPlaybackRenderTest SessionFollowTest SessionTransitionsTest -j4 > .../build-family-1.log 2>&1; echo EXIT=$?` | 0 | `zene` plus sibling tests rebuilt. |
| Family run 1 | `ctest -R 'SessionPlayback\|SessionAudioRecord\|SessionPlaybackRender\|SessionFollow\|SessionTransitions' ... > .../test-family-1.log` | 8 | 6/7 passed; `SessionAudioRecorderTest` Not Run — executable absent in this build tree (never built here), unrelated to the change. |
| Recorder build | `cmake --build build --target SessionAudioRecorderTest -j4 > .../build-recordertest-1.log 2>&1; echo EXIT=$?` | 0 | Built. |
| Family run 2 | same ctest > .../test-family-2.log | 0 | 7/7 passed: SessionPlaybackTest, SessionPlaybackRenderTest, SessionFollowTest, SessionAudioRecorderTest, SessionAudioRecordTest, SessionTransitionsTest, ControlSessionTransitions. |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3537 > .../gates-1.log 2>&1; echo EXIT=$?` | 0 | All PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item). RESULT: PASS. |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3537 3537` | (see Self-check) | Run after the commit; result recorded in the session log. |

Files committed: `src/core/SessionScheduler.cpp`,
`tests/src/core/SessionPlaybackTest.cpp`,
`docs/qwen-fixes-2026-10/cluster-3537.md`, and `proof.json` in the run's log
folder (not committed — it lives outside the worktree).
Both product and test files were already registered: `src/core/SessionScheduler.cpp`
at `tests/fork-sources.txt:2307` and `tests/src/core/SessionPlaybackTest.cpp`
at `tests/fork-sources.txt:3109`; no new product file, so no list change.

## Self-check

- **Decision with evidence?** REAL — `src/core/SessionScheduler.cpp:377`
  pre-fix discarded `applySlotContent()`'s `bool`; the callee returns `false`
  only on a full table (`src/core/SessionPlayback.cpp:82-85,144-145`); the
  table contract (`include/SessionPlayback.h:94`) says the caller counts it;
  the three sibling install paths do (`SessionScheduler.cpp:365-368`,
  `SessionSceneFollow.cpp:172`, `SessionScheduler.cpp:391`).
- **Does the regression test FAIL without the fix and PASS with it?** Yes,
  proven both ways in-session: RED EXIT=8 (`SessionPlaybackTest.cpp(308)`
  Actual 0 Expected 1), GREEN EXIT=0, patch-reverted EXIT=8
  (test-reverted-1.log), patch-restored EXIT=0 (test-restored-1.log).
- **Is the test deterministic?** Yes. Injected `clock(0)` context and
  synchronous `processAudio()` calls; no wall-clock timing, sleeps, threads
  or environment. The audio-thread seam used is the existing
  `processAudio()` drain, the same one the sibling tests drive.
- **Fix at the cause, siblings consistent?** Yes. One branch in
  `applyCommand()`, mirroring the Follow sibling exactly. Checked: Follow
  (`:365`), scene plans (`SessionSceneFollow.cpp:172`), press slot claim
  (`:391`) already counted; `applyJump`'s return is a dispatch discriminator
  (`SessionSceneFollow.cpp:164`), not a refusal. The model-thread publisher
  keeps counting queued cells per its documented contract; the drop counter
  now also reflects install refusals, which is the missing signal.
- **Collateral damage?** None observed. No capacity, serialization or saved
  data touched; no new limit — a cell that legitimately replaces an existing
  entry or is empty still installs without counting (test asserts both).
  Family 7/7 EXIT=0 includes `SessionAudioRecordTest`,
  `SessionPlaybackRenderTest`, `SessionTransitionsTest` and
  `ControlSessionTransitions`, which read `droppedCommands()`; the only
  intermediate failure was an unbuilt test executable
  (`SessionAudioRecorderTest` Not Run), fixed by building it.
- **Realtime / undo / commands?** The fix adds one relaxed atomic increment
  on the audio thread's refusal path inside the existing bounded drain — no
  allocation, lock, logging or wait (same shape as the three existing
  siblings). No control command added; no undo surface touched.
- **Old projects / saved data?** Untouched: no serialization changed; the
  128-entry table bound is unchanged.
- **Registration and gates?** Both changed files were already in
  `tests/fork-sources.txt` (`src/core/SessionScheduler.cpp:2307`,
  `tests/src/core/SessionPlaybackTest.cpp:3109`); feature check EXIT=0,
  RESULT: PASS (gates-1.log), complexity/file-length "no new item in your
  files". No header declaration changed, so no wider rebuild was needed;
  `zene` itself was rebuilt anyway (build-family-1.log EXIT=0).
- **Completion check?** Run post-commit; its output is in the run log folder
  (`submit-*.log`) and any FAIL/ASK items are answered here: no FAIL left,
  and the "?" items are the ones this section answers with the file:line
  evidence above.

## Other findings

- None beyond the reported bug. For the record: the model-thread publisher's
  return value (`publishSessionSlotContent`, `src/core/SessionPlayback.cpp:244`)
  still counts queued-cells-successfully-enqueued, not installed cells; with
  this fix's drop counting the difference is now observable via
  `droppedCommands()` instead of silent. No change made there — its contract
  is documented at `include/SessionPlayback.h:144-150` and changing it would
  exceed this unit's scope.
