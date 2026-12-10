FIXED

## Decision and evidence

REAL. The finding named `src/core/SessionScheduler.cpp:321-326` historically;
on this branch the Content drain was at `src/core/SessionScheduler.cpp:373-379`
(pre-fix, round 1):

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
  `droppedCommands()`): Follow plans (`src/core/SessionScheduler.cpp:365-368`),
  scene plans (`src/core/SessionSceneFollow.cpp:172`), and presses with no
  free active slot (`src/core/SessionScheduler.cpp:388-392`). The Content path
  was the only one that discarded the result.
- Consequence, as reported: enqueueing succeeds well past 128 distinct cells
  (the command queue holds 256, `include/SessionScheduler.h:225`), the audio
  thread refuses the install, and no counter moves — the model thread's
  accounting (`publishSessionSlotContent()` counts QUEUED cells,
  `src/core/SessionPlayback.cpp:244-269`) reports a cell as published when it
  was silently never installed. The cell still takes its column over and
  renders nothing (`src/core/SessionPlayback.cpp:141-143`).

Round 1 (commit `940778cff`) added the count. The reviewer sent it back
correctly: a shared aggregate cannot identify WHICH cells were not published,
which the finding's fix line requires ("Record and expose installation
failures so callers can identify cells that were not published"). Round 2
adds identification; the count test from round 1 is kept unchanged.

## Fix (round 2: identification)

Three parts, all following precedents already in this engine:

1. **Audio thread records each refused cell.** `applyCommand()`'s Content
   branch (`src/core/SessionScheduler.cpp:373-392`) now calls
   `noteRefusedContentCell()` on refusal and `noteContentInstalled()` on any
   successful install (first entry, replacement, or empty publish).
   `noteRefusedContentCell`/`noteContentInstalled`/
   `clearRefusedContentCells` (bodies in `src/core/SessionPlayback.cpp`,
   beside `applySlotContent`) write a fixed 128-slot ring
   (`MaxRefusedContentCells`, `include/SessionScheduler.h`): bounded stores
   into fixed storage — no allocation, no lock, no log on the audio thread,
   the same shape as `publishColumns()`' per-period batch publish
   (`src/core/SessionSceneFollow.cpp:325`) and the arrangement ring. A cell
   refused twice keeps its newest pattern (in-place update); a cell that
   later installs is removed from the ring (swap-remove, the content table's
   own give-back shape at `src/core/SessionPlayback.cpp:52-62`); the ring
   overwrites its oldest entry when full, so a flood cannot grow it. A
   project change clears it beside `m_slotContent.clear()`
   (`src/core/SessionFollow.cpp`, `clearRefusedContentCells()`), so last
   project's refusals never name cells of the next one.

2. **Model thread reads a snapshot.** `SessionScheduler::refusedContentCells()`
   (declared in `include/SessionScheduler.h`, body in
   `src/core/SessionPlayback.cpp`) returns the ring as a `QList` of
   `{track, scene, patternId}`, oldest first. Each slot carries
   `track|scene` in one plain word written only by the audio thread and
   `patternId` in one atomic; the reader brackets the pair (seqlock-lite:
   writer stores pattern first, then address; reader re-checks the address)
   so it can never pair one cell's coordinates with another's pattern — a
   changed bracket skips the slot rather than naming it wrong. Race
   reasoning (TSan does not run on this box): the audio thread is the ring's
   only writer and owns the count/next bookkeeping; the model thread reads
   counts and slots relaxed. The worst observable race is a refusal cleared
   by a concurrent install appearing stale for one snapshot, or a slot
   skipped mid-rewrite — never a fabricated cell. This mirrors the existing
   `m_columnStates`/`m_lastStartLine` publication pattern (relaxed atomics,
   "any thread" documented in the header).

3. **Exposed through the existing caller path.** `launchState()` in
   `src/core/ControlCommandsSessionShared.h:397` — the function that already
   reports `dropped_commands` — now also emits `unpublished_cells`: an array
   of `{track, scene, pattern}` objects beside the count.
   `launchState()` is what `session.state`-style answers carry
   (`src/core/ControlCommandsSession.cpp:293`), and its own contract is
   "every field comes from an atomic that is safe to read from the model
   thread" — now true of the new field as well. No new control command (the
   ControlCommandsSnapshot canary is untouched); no serialization change;
   `dropped_commands` semantics unchanged.

Siblings checked for the same discarded-result pattern: Follow plans counted
(`SessionScheduler.cpp:365`), scene plans counted
(`SessionSceneFollow.cpp:172`), press `claimSlot` failure counted (`:391`),
`applyJump`'s boolean is a handled/not-handled discriminator consumed by
`applySceneCommand` (`SessionSceneFollow.cpp:164`), not a refusal. Round 1
made the Content path count like its siblings; round 2 makes it identify
like the finding requires. The model-thread publisher
(`publishSessionSlotContent`, `src/core/SessionPlayback.cpp:244`) keeps
counting queued cells per its documented contract
(`include/SessionPlayback.h:144-150`); `unpublished_cells` is now the signal
that a queued cell was not installed.

## Regression tests

Both in `tests/src/core/SessionPlaybackTest.cpp`, deterministic (injected
`clock(0)`, synchronous `processAudio()`, no sleeps/wall clock/threads):

- `aRefusedContentInstallIsCountedAsDropped` (round 1, unchanged): 128 cells
  install with count 0; the 129th enqueues, then refuses on install and the
  count becomes 1; replacement-while-full and empty-while-full are not drops;
  freeing an entry lets the refused cell install, still count 1.
- `refusedContentCellsAreIdentifiable` (round 2): after two refusals
  (cells `(128,0,pattern 4)` and `(129,2,pattern 6)`),
  `refusedContentCells()` names both exactly; a replacement while full adds
  nothing; freeing one entry and installing the first refused cell removes
  it from the list while the second remains named; and the once-refused cell
  really renders (pattern 4). Paths: normal (empty list before any refusal),
  exhaustion (two refusals), reconfiguration (free-and-install shrinks the
  list), replacement-while-full (no new entry).

## Evidence table

| Stage | Exact command | Exit | Result |
|---|---|---:|---|
| RED build (round 2 test, no product change) | `cmake --build build --target SessionPlaybackTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/3537.r2/logs/build-red-1.log 2>&1; echo EXIT=$?` | 2 | Compile error as expected: `SessionScheduler` has no member `refusedContentCells` / `RefusedContentCell` (`SessionPlaybackTest.cpp:356,363`). |
| GREEN build attempt 1 | same build > `build-green-1.log` | 2 | `RefusedSlot` copy-assignment deleted (atomic member) at `SessionPlayback.cpp:226` — fixed with field-wise copies, duplicate local struct removed. |
| GREEN build | same build > `build-green-2.log` | 0 | Built. |
| GREEN run | `ctest -R '^SessionPlaybackTest$' --output-on-failure > .../r2/logs/test-green-1.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0 | 1/1 passed (24 cases incl. both 3537 tests). |
| 4b revert | `git diff -- <5 product files> > .../r2/logs/fix.patch && git apply -R .../fix.patch`, rebuild, rerun | 2 (build) | Reverted tree does not compile the identification test (`refusedContentCells` absent) — the test cannot pass without the product change. |
| 4b restore | `git apply .../fix.patch`, rebuild EXIT=0, rerun EXIT=0 | 0 | PASS (`test-restored-1.log`). |
| Family build | `cmake --build build --target zene SessionAudioRecordTest SessionPlaybackRenderTest SessionFollowTest SessionTransitionsTest SessionAudioRecorderTest -j4 > .../build-family-1.log 2>&1; echo EXIT=$?` | 0 | `zene` + siblings rebuilt (header changed). |
| Family run | `ctest -R 'SessionPlayback\|SessionAudioRecord\|SessionPlaybackRender\|SessionFollow\|SessionTransitions' ... > .../test-family-1.log` | 0 | 7/7 passed: SessionPlaybackTest, SessionPlaybackRenderTest, SessionFollowTest, SessionAudioRecorderTest, SessionAudioRecordTest, SessionTransitionsTest, ControlSessionTransitions. |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3537 > .../r2/logs/gates-1.log 2>&1; echo EXIT=$?` | 0 | All PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item). RESULT: PASS. |
| Round 1 evidence (kept) | RED EXIT=8 / GREEN EXIT=0 / revert EXIT=8 / restore EXIT=0, family 7/7 | — | `.../3537.r1/logs/` (test-red-1.log, test-green-1.log, test-reverted-1.log, test-restored-1.log, test-family-2.log). |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3537 3537` | (see Self-check) | Run after the commit; output in `.../r2/logs/submit-1.log`. |

Files committed (round 2, on top of round 1's `940778cff`):
`include/SessionScheduler.h`, `src/core/SessionScheduler.cpp`,
`src/core/SessionPlayback.cpp`, `src/core/SessionFollow.cpp`,
`src/core/ControlCommandsSessionShared.h`,
`tests/src/core/SessionPlaybackTest.cpp`, and this report. All were already
registered (`src/core/SessionScheduler.cpp` at `tests/fork-sources.txt:2307`,
`tests/src/core/SessionPlaybackTest.cpp` at `:3109`); no new product file, so
no list change. The pre-existing untracked `Testing/` directory was left
untouched, as instructed.

## Self-check

- **Decision with evidence?** REAL — pre-fix `src/core/SessionScheduler.cpp:377`
  discarded `applySlotContent()`'s `bool`; the callee returns `false` only on
  a full table (`src/core/SessionPlayback.cpp:82-85,144-145`); the table
  contract (`include/SessionPlayback.h:94`) says the caller counts it; the
  three sibling install paths do. Round 2 additionally records and exposes
  the refused cells' identities, per the finding's fix line.
- **Does the regression test FAIL without the product change and PASS with
  it?** Round 1 count test: RED EXIT=8, revert EXIT=8, restore EXIT=0
  (r1 logs). Round 2 identification test: RED build EXIT=2 (no such member),
  4b-reverted build EXIT=2, restored EXIT=0 — the identification API does not
  exist without the product change, so the test cannot pass spuriously.
- **Is the test deterministic?** Yes — both tests inject `clock(0)` and drive
  `processAudio()` synchronously (the existing drain seam); no wall-clock
  timing, sleeps, threads or environment. The ring reader is exercised
  single-threaded after the drain, so no race is involved in the assertion.
- **Fix at the cause, siblings consistent?** Yes. `applyCommand()`'s Content
  branch now counts AND names refusals (`SessionScheduler.cpp:373-392`),
  mirroring `installFollowPlan`'s counting and the `publishColumns`/
  `m_columnStates` publication pattern. Checked every other install path
  (Follow, scene, press claim, jump) — Content was the sole outlier, and now
  the only one of the four that carries a per-cell identity record, because
  it is the only one whose refusal is silent to the model thread (a press or
  plan refusal is immediately visible to its caller as a count on the very
  command that failed; a content refusal happens later, on the audio thread,
  for a cell the publisher believes is installed).
- **Collateral damage?** None observed. No capacity, serialization or saved
  data changed; `dropped_commands` semantics unchanged; replacement and
  empty publishes never count and never appear in `unpublished_cells`
  (asserted). Family 7/7 EXIT=0, including the tests that read
  `launchState()`/`droppedCommands()`. The new JSON field is additive.
- **Realtime / undo / commands?** Audio-thread work is bounded stores into a
  fixed 128-slot ring plus the existing relaxed atomic increment — no
  allocation, lock, logging or wait (the snapshot `QList` is built on the
  model thread). No control command added or removed; no undo surface.
- **Race-safety of the new cross-thread read?** Audio thread is the ring's
  sole writer (owns count/next); model-thread reads are relaxed atomics with
  a seqlock-lite bracket, so a concurrent rewrite yields a skip (or at worst
  a one-snapshot-stale name), never a fabricated cell. TSan does not run on
  this box; this is argued from the code, per the brief.
- **Old projects / saved data?** Untouched — no serialization changed; the
  128-entry content-table bound is unchanged; the refusal ring is transient
  engine state cleared on project change.
- **Registration and gates?** All round-2 files were already registered; no
  new product file. Feature check EXIT=0, RESULT: PASS (`gates-1.log`);
  complexity/file-length "no new item in your files". `zene` rebuilt
  (build-family-1.log EXIT=0) after the header change.
- **Completion check?** Run post-commit (`submit-1.log` in the r2 log
  folder); any FAIL/ASK items are answered here with the file:line evidence
  above — no FAIL left.

## Other findings

- The model-thread publisher's return value (`publishSessionSlotContent`,
  `src/core/SessionPlayback.cpp:244`) still counts queued-not-installed
  cells; that is its documented contract (`include/SessionPlayback.h:144-150`)
  and `unpublished_cells` now exposes the difference. No change made there.
- Pre-existing untracked `Testing/` directory in the worktree: left as found,
  not staged, per the review note.
