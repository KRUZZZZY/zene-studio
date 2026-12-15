FIXED

# Cluster new-p22-92 — `slipAccepted` accepted a nonzero `srcpos` with no track

Log folder for every command below:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-92.r1/logs` (referred to as `$LOGS`).

## Verdict and evidence

**REAL, and FIXED at the helper.** The finding's line numbers are historical; the guard moved to
`src/core/ControlCompSupport.cpp:76` on this branch, and it read:

```cpp
if (srcpos != 0 && track != nullptr && track->type() != Track::Type::Sample)
```

That `track != nullptr &&` is the defect: when the caller hands in no track, the whole audio-track
restriction is skipped, and the function falls through to `return true` (`:82` in the pre-fix file).
The helper therefore answered "accepted" to its own question — *is this a slip the track's comp can
play?* — for a request that has no track to play it. A null track is not a sample track, and the
absence of one cannot satisfy a rule that is about the sample read.

- Pre-fix guard: `src/core/ControlCompSupport.cpp:76` (the finding says 68-82; the function still
  starts at `:68` and the guard is the line that moved).
- Pre-fix accept: `src/core/ControlCompSupport.cpp:82` (`return true` after both checks).
- Intended contract, `include/ControlCompSupport.h:70-72` before the fix (declaration at `:73`): *"whether `srcpos` is a slip
  `track`'s comp can play: non-negative (invalid_args), and 0 on a track that is not a sample track
  (refused: a MIDI take is gated per note and has no slipped read)"*. A slip is a **sample track's**
  read; the helper's answer must not be "yes" when there is no such track.

**Reachability, stated plainly.** No control command reaches the null case today. Both callers
resolve the track first and return a typed error when it is missing:

- `src/core/ControlCommandsCompEdits.cpp:139-140` — `resolveTrack(...)`, then
  `if (track == nullptr) { return error; }` before `slipAccepted(track, srcpos, &error)` at `:157`.
- `src/core/ControlCommandsCompGroup.cpp:202-204` — `groupTracks()` pushes a track only after the
  same null test, and `selectGroup()` calls `slipAccepted` at `:222` over that vector.

So the defect is at the exported helper (`LMMS_EXPORT`, `include/ControlCompSupport.h:74`) and is
reachable only by calling `control::slipAccepted` directly. This fix takes the position that such a
helper is the cause — the same position `docs/qwen-fixes-2026-10/cluster-new-p10-354.md` took for
`sampleops::generate` — because it returns a wrong answer for an input its own contract does not
exclude. The command boundary is left exactly as it is.

## The fix (smallest change at the cause)

`src/core/ControlCompSupport.cpp:79-84` — a slip with no track is now refused, before the type check:

```cpp
if (srcpos != 0 && track == nullptr)
{
	*error = ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("a slip ('srcpos' %1) plays on an audio "
		"track's takes only; none was given").arg(srcpos));
	return false;
}
```

- `srcpos == 0` is unchanged: no slip is asked for, so nothing is checked, with or without a track.
- The sample-track acceptance is unchanged (`:85-90`), and the non-sample refusal keeps its exact
  text (`%2 is not one, and its takes are comped by note`) — the message a null track would have
  printed (an empty `trackIdOf(nullptr)`) now has its own sentence.
- The header's contract comment is updated in the same commit (`include/ControlCompSupport.h:70-73`:
  "… and 0 when no track is given at all (refused: a slip is a sample track's read, so a missing
  track cannot satisfy it)").

Diff: 3 files, +39/−3 (`include/ControlCompSupport.h`, `src/core/ControlCompSupport.cpp`,
`tests/src/core/TakeLaneCompTest.cpp`).

## Regression test

`tests/src/core/TakeLaneCompTest.cpp:363`, slot
`aSlipWithoutATrackIsRefusedAndASampleTrackStillTakesOne` (the existing test file for the comp.*
group, next to its sibling `aSlipOnAnInstrumentTrackIsRefused`). It asserts, in one slot:

1. `control::slipAccepted(nullptr, 10, &error)` is false, `errorKind == Refused`, message non-empty —
   **this is the assertion that fails without the fix**.
2. `control::slipAccepted(nullptr, 0, &noSlip)` is true — a zero slip is not a slip, so it stays
   accepted (no over-rejection).
3. `control::slipAccepted(sampleTrack, 10, &onAudio)` is true with `errorKind == None` — the caller
   the rule exists for keeps its acceptance.

No skip, no `QEXPECT_FAIL`, no wall-clock timing, no thread, no file beyond the fixture WAV the
shared `taketest::makeTakeTrack` already writes.

## Commands and exit codes (copied from the logs)

| # | command | log | EXIT |
|---|---------|-----|------|
| 1 | `cmake --build build --target TakeLaneCompTest --parallel 4 > $LOGS/build-1.log 2>&1` (test added, product code untouched) | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-1-red.log 2>&1` | `test-1-red.log` | **8** — `Totals: 16 passed, 1 failed`, the failure is the new slot: `FAIL!  : TakeLaneCompTest::aSlipWithoutATrackIsRefusedAndASampleTrackStillTakesOne() '!control::slipAccepted(nullptr, 10, &error)' returned FALSE.` (RED) |
| 3 | `cmake --build build --target zene TakeLaneCompTest --parallel 4 > $LOGS/build-2.log 2>&1` (after the fix; `zene` rebuilt because the header changed) | `build-2.log` | 0 |
| 4 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-2-green.log 2>&1` | `test-2-green.log` | 0 — `1/1 Test #265: TakeLaneCompTest ... Passed` |
| 5 | `cmake --build build --target TakeLaneTest TakeLaneCompPlaybackTest RecordToolsTest LanesUpconvertTest ClipConsolidateTest --parallel 4 > $LOGS/build-3-family.log 2>&1` | `build-3-family.log` | 0 |
| 6 | `cd build/tests && ctest -R '^(TakeLaneCompTest\|TakeLaneTest\|TakeLaneCompPlaybackTest\|RecordToolsTest\|LanesUpconvertTest\|ClipConsolidateTest)$' --output-on-failure > $LOGS/test-3-family.log 2>&1` | `test-3-family.log` | 0 — `100% tests passed out of 6` (TakeLaneCompTest, TakeLaneTest, LanesUpconvertTest, ClipConsolidateTest, RecordToolsTest, TakeLaneCompPlaybackTest) |
| 7 | `git diff -- src/core/ControlCompSupport.cpp include/ControlCompSupport.h > $LOGS/fix.patch` | `fix.patch` (38 lines) | 0 |
| 8 | `git apply -R $LOGS/fix.patch` | — | 0 |
| 9 | `cmake --build build --target zene TakeLaneCompTest --parallel 4 > $LOGS/build-4-reverted.log 2>&1` | `build-4-reverted.log` | 0 |
| 10 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-4-red-reverted.log 2>&1` (step 4b: product change reverted, test in place) | `test-4-red-reverted.log` | **8** — `Totals: 16 passed, 1 failed`; the failing assertion is the same new slot (RED) |
| 11 | `git apply $LOGS/fix.patch` | — | 0 |
| 12 | `cmake --build build --target zene TakeLaneCompTest --parallel 4 > $LOGS/build-5-restored.log 2>&1` | `build-5-restored.log` | 0 |
| 13 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-5-green-restored.log 2>&1` | `test-5-green-restored.log` | 0 — `1/1 Test #265: TakeLaneCompTest ... Passed` (GREEN) |
| 14 | `FEATURE_CHECK_LOG_DIR=$LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gates-1.log 2>&1` | `gates-1.log` | 0 — table below |

The same round trip, re-run after the commit and against the commit's own diff — this is the pair
`proof.json` names, and it is the one anyone can replay:

| # | command | log | EXIT |
|---|---------|-----|------|
| 15 | `git diff 34b5e30a24 0de5f67f1b -- src/core/ControlCompSupport.cpp include/ControlCompSupport.h > $LOGS/fix-committed.patch` (38 lines, identical to `fix.patch`) | `fix-committed.patch` | 0 |
| 16 | `git apply -R $LOGS/fix-committed.patch` | — | 0 |
| 17 | `cmake --build build --target zene TakeLaneCompTest --parallel 4 > $LOGS/build-6-red-committed.log 2>&1` | `build-6-red-committed.log` | 0 |
| 18 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-6-red-committed.log 2>&1` | `test-6-red-committed.log` | **8** — `Totals: 16 passed, 1 failed`; the failure is the new slot (RED) |
| 19 | `git apply $LOGS/fix-committed.patch` | — | 0 |
| 20 | `cmake --build build --target zene TakeLaneCompTest --parallel 4 > $LOGS/build-7-green-committed.log 2>&1` | `build-7-green-committed.log` | 0 |
| 21 | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > $LOGS/test-7-green-committed.log 2>&1` | `test-7-green-committed.log` | 0 — `1/1 Test #265: TakeLaneCompTest ... Passed` (GREEN); `git status --porcelain` afterwards is empty |

Gate table (`gates-1.log`, unpiped exit code 0):

```
feature-check kads-new-p22-92 (base 34b5e30a2, 3 changed files; logs in .../logs/feature-check)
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

## Caller and sibling check

- `comp.select` — `src/core/ControlCommandsCompEdits.cpp:157`, one of the two `slipAccepted` calls.
  Unchanged; it cannot pass a null track (`:140`).
- `comp.select_group` — `src/core/ControlCommandsCompGroup.cpp:222`, the other call; it refuses the
  whole group on the first track that cannot take the choice, and its tracks come from
  `groupTracks()` (`:202-204`), which never stores a null. Unchanged.
- `comp.move_edge` — `moveEdge()` (`ControlCommandsCompGroup.cpp:151`) takes no `srcpos` argument at
  all: it moves an existing boundary and inherits the segment's own slip, so it never asks this
  helper whether a *new* slip is allowed. Unchanged, and its family test
  (`TakeLaneCompPlaybackTest`, `RecordToolsTest`) passes.
- `TakeLaneModel::canSelect` still refuses a negative slip; the helper's own `srcpos < 0` branch
  (`:70-74`) is untouched.
- Whole-tree search for the name (`mcp_fff grep slipAccepted`): the definition
  (`ControlCompSupport.cpp:68`), the declaration (`include/ControlCompSupport.h:74`), and exactly
  the two callers above. No other caller exists.
- Registration: no file added. `include/ControlCompSupport.h` and `src/core/ControlCompSupport.cpp`
  are already fork sources (`tests/fork-sources.txt:1135`, `:2001`) and
  `tests/src/core/TakeLaneCompTest.cpp` is already in `tests/all-sources.txt:3362`; the
  `fork-sources` gate is PASS, so nothing had to be registered.

## No collateral damage

- **Saved data:** the predicate decides whether a request is accepted, before any checkpoint, and
  writes nothing. Project files are untouched by the change; `LanesUpconvertTest` (the file-format
  layer for take lanes and composites) passes, and nothing in `TakeLanePersistence.cpp` reads this
  helper.
- **No new limit:** nothing is capped or bounded. The only new refusal is "a nonzero slip with no
  track"; a zero slip is still accepted for every track type and for no track, and a slip on a
  sample track is still accepted (asserted in the new slot; `comp.select` with `srcpos` 24 on an
  audio track is exercised by `RecordToolsTestParts1.h:90`, and `RecordToolsTest` passes).
- **Undo:** no command added or changed; the refusal returns before `addJournalCheckPoint()` in both
  callers, so a refused request still leaves no undo step. `RecordToolsTest` (the comp.* A16 rows)
  passes.
- **Realtime:** `slipAccepted` is called from command handlers only, which run on the UI thread
  (`include/ControlRegistry.h`: "Handlers always run on the UI thread"). It reads `Track::type()`
  and builds a `QString` refusal; the new branch adds two comparisons and one `QStringLiteral`
  message on the control path. Nothing on the audio thread allocates, locks, waits or logs, and no
  audio-path file changed.
- **Commands:** none added, so `ControlCommandsSnapshot`/canary are untouched (`doc-figures`,
  `fork-sources`, `no-upstream-regression` all PASS).

## Self-check

1. **The regression test fails with the product change reverted and passes with it (exit codes).**
   Reverted: `git apply -R $LOGS/fix.patch` EXIT 0, rebuild `build-4-reverted.log` EXIT 0,
   `ctest -R '^TakeLaneCompTest$'` → `test-4-red-reverted.log` **EXIT 8** (1 failed: the new slot).
   Restored: `git apply $LOGS/fix.patch` EXIT 0, rebuild `build-5-restored.log` EXIT 0,
   `ctest -R '^TakeLaneCompTest$'` → `test-5-green-restored.log` **EXIT 0**. The same RED appears in
   step 2 (`test-1-red.log`, EXIT 8) before the fix was written at all, and the pair was re-run
   against the commit itself: reverted `test-6-red-committed.log` **EXIT 8**, restored
   `test-7-green-committed.log` **EXIT 0** (rows 15-21, the pair `proof.json` names).
2. **The test is deterministic.** It calls a pure predicate with literal arguments (`nullptr`/`10`,
   `nullptr`/`0`, one fixture `SampleTrack`/`10`), on one thread, with no sleeps, no wall-clock
   reads and no injected timestamps needed. The only I/O is the fixture WAV that
   `taketest::makeTakeTrack` writes into the test's own `QTemporaryDir`.
3. **The fix is at the cause and complete.** The cause is the helper's own guard; it now refuses a
   nonzero slip when no track is given. Every caller (two, listed above) was checked and is
   unchanged; `comp.move_edge`, the third comp command that could move a slip, does not take a slip
   argument and is unaffected. No other caller of the name exists in the tree.
4. **No collateral damage.** Old projects and saved data load as before (`LanesUpconvertTest`,
   `TakeLaneTest` pass); no limit or check was added for any other caller — zero slips and audio-track
   slips are still accepted, proved in the new slot and by `RecordToolsTest` /
   `TakeLaneCompPlaybackTest`.
5. **ALREADY-FIXED / FALSE-POSITIVE ask:** not applicable — the verdict is FIXED.

The pre-submit check (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
<worktree> new-p22-92`) exits 0 on the committed tree: PASS for commits on the branch, working tree
clean, the report, tests changed and the gates; its five ASK items are the five answers above
(log `submit-check-2.log`).

## Other findings

- None that this job did not fix. Worth noting for the patrol, not changed here and not verified as
  a defect: `TakeLaneModel::loadSettings` reads a segment's `slip` without consulting the track's
  type (`src/core/TakeLanePersistence.cpp:98-106`), so a hand-edited or foreign project file could
  carry a slip on a non-sample track. No supported writer produces one (this helper now refuses to
  create it), and changing the load path would alter how existing files sound, so it is out of
  scope for this finding.
