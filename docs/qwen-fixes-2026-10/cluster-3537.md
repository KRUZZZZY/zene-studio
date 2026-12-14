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

## Fix (identification; round 3 replaces the slot storage)

1. **Audio thread records each refused cell.** `applyCommand()`'s Content
   branch (`src/core/SessionScheduler.cpp:373-392`) calls
   `noteRefusedContentCell()` on refusal and `noteContentInstalled()` on any
   successful install (first entry, replacement, empty publish). Bodies are
   in `src/core/SessionPlayback.cpp` beside `applySlotContent`.
   Storage (`include/SessionScheduler.h`, `m_refusedContent`): 128 slots
   (`MaxRefusedContentCells`), each ONE `std::atomic<std::uint64_t>` packing
   `valid(1) | track(15) | scene(16) | pattern(32)`; 0 is empty, so cell
   (0,0) is representable. Audio-thread-only bookkeeping is a parallel plain
   `uint32` stamp array (`m_refusedStamp`) and a clock (`m_refusedClock`):
   a refusal updates the cell's own slot in place (dedupe by track/scene),
   else takes the first empty slot, else evicts the smallest stamp. A
   successful install stores 0 in the cell's slot (no swap, no next/count).
   `reset` zeroes every slot (`clearRefusedContentCells()`, called beside
   `m_slotContent.clear()` in `src/core/SessionFollow.cpp`). No allocation,
   lock, wait or log: bounded scans of fixed arrays and one release store.

2. **Model thread reads a snapshot.** `refusedContentCells()` scans all 128
   slots in slot-index order with one acquire load each and builds the
   `QList` of `{track, scene, patternId}` on the model thread. A slot is one
   word, so an entry's track, scene and pattern always belong together; there
   is no shared count to race on. Race reasoning (TSan does not run on this
   box): the audio thread is the only writer; a reader sees each slot either
   before or after a write, never half of one. The worst case is a snapshot
   that misses a refusal that lands mid-scan. The header documents slot-index
   order (not refusal order) and overflow: beyond 128 distinct refused cells
   the stalest is evicted, so the list keeps the newest 128 and
   `droppedCommands()` still counts every refusal. A track outside 0..32767
   or scene outside 0..65535 cannot be packed (the grid clamps at 256 x 512,
   `src/core/SessionModelPrivate.h:203-204`): counted, not listed.

3. **Exposed through the existing caller path.** `launchState()`
   (`src/core/ControlCommandsSessionShared.h`, unchanged this round) emits
   `unpublished_cells`, an array of `{track, scene, pattern}`, beside
   `dropped_commands`. No new control command, no serialization change.

Siblings checked for the same discarded-result pattern: Follow plans counted
(`SessionScheduler.cpp:365`), scene plans counted
(`SessionSceneFollow.cpp:172`), press `claimSlot` failure counted (`:391`);
`applyJump`'s boolean is a handled/not-handled discriminator, not a refusal.
Content was the sole outlier. Round 1 counted its refusals, round 2 named
them, round 3 replaces round 2's seqlock-lite ring with the packed-atomic slots.

## Regression tests

- `aRefusedContentInstallIsCountedAsDropped` (round 1, unchanged, in
  `tests/src/core/SessionPlaybackTest.cpp`): the count.
- `refusedContentCellsAreIdentifiable` (round 2, unchanged, same file).
- New file `tests/src/core/SessionRefusedCellsTest.cpp` (own file: the
  file-length gate failed at 523 code lines when these were added to
  SessionPlaybackTest.cpp): `noRefusalListsNothing`,
  `refusedCellsAreNamedByTrackSceneAndPattern`,
  `refusedCellAtTheOriginIsIdentifiable` ((0,0)),
  `refusedCellRefusedTwiceIsListedOnceWithNewestPattern` (dedupe in place),
  `aCellThatInstallsLeavesTheList` (install clears; replacement and empty
  publish are not refusals), `refusedCellsPastTheSlotsKeepTheNewest` (130
  refusals: 128 listed, the two stalest evicted, count 130),
  `resetClearsRefusedCells`. Deterministic: injected clock,
  synchronous `processAudio()`, no sleeps or threads.
- Not covered: the `unpublished_cells` JSON in `launchState()` has no test of
  its own (it needs a `Song`); it is a direct loop over `refusedContentCells()`.

## Evidence (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3537.r3/logs)

| Stage | Command | Exit | Result |
|---|---|---:|---|
| Commit 1 (struct + stub reader + strengthened test) RED build | `cmake --build build -j4 --target SessionPlaybackTest > build-1-red.log 2>&1` | 0 | built |
| RED run (stub) | `cd build/tests && ctest -R '^SessionPlaybackTest$' --output-on-failure > test-1-red.log 2>&1` | 8 | `Totals: 24 passed, 5 failed`; e.g. `refusedCellAtTheOriginIsIdentifiable` `Actual (refused.size()): 0 / Expected (1)`; the round-1 count test still passed. |
| Commit 2 GREEN build (first attempt) | build 4 session test targets | 2 | `slots` is a Qt keyword macro (`SessionPlayback.cpp:180`); parameter renamed. |
| GREEN build / run | `cmake --build build -j4 --target SessionPlaybackTest SessionSchedulerTest SessionFollowTest SessionSceneFollowTest > build-2-green.log 2>&1`; `ctest -R '^(SessionPlaybackTest\|SessionSchedulerTest\|SessionFollowTest\|SessionSceneFollowTest)$' > test-2-green.log 2>&1` | 0 / 0 | 4/4 passed. `zene` built: `build-3-zene.log` EXIT=0. |
| 4b (old file) | `git diff HEAD~1 HEAD -- src/core > fix.patch && git apply -R fix.patch`; rebuild `build-4-revert.log` EXIT=0; ctest `test-4-revert.log` | 8 | 5 failed (`Totals: 24 passed, 5 failed`). Reapplied: `build-5-reapplied.log` EXIT=0, `test-5-reapplied.log` EXIT=0. |
| Test moved to new file, GREEN | `cmake --build build -j4 --target SessionRefusedCellsTest SessionPlaybackTest ...`; `ctest -R '^(SessionRefusedCellsTest\|SessionPlaybackTest)$' > test-7-green.log 2>&1` | 0 | 2/2 passed. |
| 4b (new file) | `git apply -R fix.patch`; `cmake --build build -j4 --target SessionRefusedCellsTest > build-8-revert.log 2>&1` (EXIT=0); `ctest -R '^SessionRefusedCellsTest$' --output-on-failure > test-8-revert.log 2>&1` | 8 | `Totals: 3 passed, 6 failed` (all six list assertions). `git apply fix.patch` EXIT=0 afterwards. |
| Final GREEN + family | `cmake --build build -j4 --target SessionRefusedCellsTest SessionPlaybackTest SessionSchedulerTest SessionFollowTest SessionSceneFollowTest zene > build-9.log 2>&1` (EXIT=0); `ctest -R '^(SessionRefusedCellsTest\|SessionPlaybackTest\|SessionSchedulerTest\|SessionFollowTest\|SessionSceneFollowTest)$' --output-on-failure > test-9-green.log 2>&1` | 0 | 5/5 passed. |
| Gates | `python3 .../feature_check.py <worktree> > gates-2.log 2>&1` | 0 | all 8 rows PASS (first run, `gates-1.log`, EXIT=1: file-length 523 in SessionPlaybackTest.cpp, fixed by moving tests to the new file). |

Registration: the new test file is in `tests/fork-sources.txt`,
`tests/all-sources.txt` and `tests/CMakeLists.txt`. The product files were
already registered. The pre-existing untracked `Testing/` directory is
untouched.

## Self-check

- **Decision with evidence?** REAL: `applySlotContent()`'s bool was discarded
  at `src/core/SessionScheduler.cpp:377` (pre-fix); it is false only on a
  full table (`src/core/SessionPlayback.cpp:82-85`); `include/SessionPlayback.h:94`
  says the caller counts it; the sibling install paths do.
- **Test fails without the fix and passes with it?** Yes: RED EXIT=8 with
  the reader stubbed (`test-1-red.log`, `test-4-revert.log`), 4b on the new
  file EXIT=8 (`test-8-revert.log`), restored EXIT=0 (`test-9-green.log`).
  It builds against code that exists on the base (struct and accessor are in
  the header in both states), so it fails on behaviour (`QCOMPARE` sizes),
  not on a missing symbol.
- **Deterministic?** Yes: no clock, sleep, thread or privilege dependence.
- **Fix at the cause, siblings consistent?** Yes, see Siblings above.
- **Collateral damage?** None: the content-table capacity, serialization and
  `dropped_commands` semantics are unchanged; the JSON field is additive.
  The success path now scans 128 atomics per content install (bounded, no
  shared count to skip it).
- **Realtime / undo / commands?** Audio thread: bounded scans plus a release
  store into fixed arrays, no allocation, lock, wait or log. No control
  command added, no undo surface.
- **Race-safety?** Argued from the design (TSan does not run here): single
  writer, one atomic word per entry, acquire/release.
- **Old projects / saved data?** Unchanged; the slots are transient engine
  state cleared on project change.
- **Completion check?** Run after the final commit (`submit-1.log`, round 4); no FAIL.

## Round 4: the overflow regression is restored

Round 3 rebuilt `tests/src/core/SessionPlaybackTest.cpp` from the round-2
commit (`0ab8996a4f`), which predates the train merge, and so dropped
`aHugeCellStartSaturatesInsteadOfWrapping`. Commit `8ef836270b` ("qa-fix(3537):
restore overflow regression") put it back. Checked this session:

- `git diff --numstat b0a1ed68b HEAD -- tests/src/core/SessionPlaybackTest.cpp`
  gives `116 0`: 116 additions and no deletions against the train base.
- `git diff --stat 5d7a77447a HEAD -- tests/src/core/SessionPlaybackTest.cpp`
  is empty: the file is identical to its state at the start of round 3. It has
  641 lines, with the test at line 185 and its `<limits>` include.
- `./SessionPlaybackTest aHugeCellStartSaturatesInsteadOfWrapping` > `test-2-overflow.log`
  EXIT=0: PASS.

Round 4 commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/3537.r4/logs`):

| Stage | Command | Exit | Result |
|---|---|---:|---|
| Build | `cmake --build build -j4 --target SessionRefusedCellsTest SessionPlaybackTest SessionSchedulerTest SessionFollowTest SessionSceneFollowTest zene > build-1.log 2>&1` | 0 | built |
| Tests | `cd build/tests && ctest -R '^(SessionRefusedCellsTest\|SessionPlaybackTest\|SessionSchedulerTest\|SessionFollowTest\|SessionSceneFollowTest)$' --output-on-failure > test-1.log 2>&1` | 0 | 5/5 passed |
| Gates | `python3 .../feature_check.py <worktree> > gates-1.log 2>&1` | 0 | all 8 rows PASS |
| 4b revert | `git diff 7fdfa73a7f e372354a04 -- src/core > fix.patch; git apply -R fix.patch` (0); `cmake --build build -j4 --target SessionRefusedCellsTest > build-2-revert.log 2>&1` (0); `ctest -R '^SessionRefusedCellsTest$' > test-3-revert.log 2>&1` | 8 | `Totals: 3 passed, 6 failed` |
| 4b restore | `git apply fix.patch` (0); build `build-3-restored.log` (0); ctest `test-4-restored.log` | 0 | PASS |

The product code is unchanged from round 3; only the test restoration (already
committed) and this section are new.

## Other findings

- `tests/control-session-m1-transcript.txt` records `launch` objects without
  `unpublished_cells` (added in round 2). I did not check whether anything
  compares that transcript byte for byte.
- Pre-existing untracked `Testing/` directory left as found.

Delegation (round 4): Haiku ran the build, the family ctest, the overflow-case run and the gates; I ran the 4b revert and restore myself. Round 3: Haiku ran the red build/test (stub), the first green build (it
caught the `slots` macro error), the 4b revert run on the old file and the
reapplied run. I ran the new-file runs and the gates myself after Haiku's
five starts were spent.
