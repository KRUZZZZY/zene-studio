FIXED

# Cluster 3672: Crossfades overwrite fades when several clips overlap

3672: FIXED

## Decision: REAL (in Crossfade mode; the finding's "Free mode" is a mislabel)

- `src/core/ArrangementEdits.cpp:466` (`applyOverlap`): `if (effectiveMode == Overlap::Free) { return 0; }`. Free mode
  writes no fades at all, so the defect cannot happen there. It happens in **Crossfade** mode (the `overlap: crossfade`
  arrangement mode, and the explicit container gesture).
- `applyOverlap` loops over every clip the moved clip overlaps (`:472-478`) and calls `overlapOne` → `crossfade`.
  Before the fix, `crossfade(earlier, later)` assigned the moved clip's `fadeInTicks` (when the moved clip was the
  later one) or `fadeOutTicks` (when it was the earlier one) outright from that one pair's overlap. With a clip moved
  across two earlier clips, only the overlap processed last (in `getClips()` order) survived on the moved clip.
  If that overlap was the shorter one, the other earlier clip kept sounding at full level after the moved clip's
  fade-in had finished, so that pair was not really crossfaded. The same applied to the fade-out with several later
  clips.
- RED evidence (fix reverted, log `20-test-reverted.log`):
  `Actual (moved->clipEdits().fadeInTicks): 50 / Expected (100): 100 / Loc: tests/src/core/ArrangementModesTest.cpp(169)`.

## Fix (design decision as code owner)

In one gesture, the moved clip's fade-in covers its **longest** overlap with an earlier clip, and its fade-out
covers its longest overlap with a later clip. All overlaps on a side share the moved clip's start (or end) anchor,
so the longest ramp is the only single fade that spans every one of them. Each other clip still gets the fade of
its own pair, as before.

- `src/core/ArrangementEdits.cpp:372-379`: new `MovedFades { in, out }` in the file's anonymous namespace,
  accumulated for the duration of one `applyOverlap` call.
- `:383-392`: `crossfade(earlier, later, moved, combined)` writes `max(combined, overlap)` on the moved side and the
  pair overlap on the other side.
- `:416-417, :426`: `overlapOne` passes the accumulator through. `:470` and `:476`: `applyOverlap` owns it.
- Only fades written in the current gesture are combined. A moved clip's older fade from an earlier gesture is
  still replaced, so dragging a clip to a smaller overlap still shortens its fade, the same as before.
- Callers and siblings: `applyOverlap` is the only entry point (`afterUserMove` `:310`, and the tests), so drag and
  command moves both get the fix. The Trim path and `crossfadeContainer` (the contained V) are unchanged. With one
  overlap the values are exactly the same as before: the existing ArrangementModesTest, ClipOffsetFadeTest,
  ClipOffsetFadePairTest and LinkedClipGroupEditsTest cases all pass.
- No serialisation change, so old projects load exactly as before. GUI/edit thread only: no audio-thread code is
  touched, no allocation is added, no lock. Undo is still one step, because `afterUserMove` checkpoints and merges as
  before. No control commands were added.
- `src/core/ArrangementEdits.cpp` is a fork file (`tests/fork-sources.txt:1679`), so no registration change is needed.

## Regression test

`tests/src/core/ArrangementModesTest.cpp:159-175`, `aClipMovedAcrossSeveralClipsCrossfadesWithAllOfThem`. Clips
A[0,300) and B[0,250) are earlier than the moved clip; C[450,800) and D[550,900) are later; moved is [200,600). The
test expects 4 changes, moved fadeIn 100 and fadeOut 150 (its longest overlaps), A fadeOut 100, B fadeOut 50,
C fadeIn 150 and D fadeIn 50. The clips are created so that the shorter overlap is processed last on each side.
The test is deterministic, with no timing.

Test matrix: the normal path (several overlaps on both sides) is the new test. The single-overlap path and the
contained-clip / container-V paths are the existing tests, which still pass. The failure path (locked clips are
skipped, `:474`) is unchanged. There is no exhaustion or reconfiguration path. Audio-thread constraints: none
touched. Platform: plain C++20 with std::max, no Qt-6-only API.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3672.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ArrangementModesTest -j4 > $L/build-14.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure > $L/test-15.log 2>&1` | 8 (new test failed: fadeInTicks 50, expected 100; other 19 passed) |
| GREEN build | `cmake --build build --target zene ArrangementModesTest ClipOffsetFadeTest ClipOffsetFadePairTest LinkedClipGroupEditsTest -j4 > $L/16-build-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure > $L/17-test-green.log 2>&1` | 0 (100% of 1) |
| Family | `cd build/tests && ctest -R 'ArrangementModesTest\|ClipOffsetFade\|LinkedClipGroupEdits\|ArrangementEdits' --output-on-failure > $L/18-test-family.log 2>&1` | 0 (100% of 4) |
| 4b revert | `git diff -- src/core/ArrangementEdits.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| 4b build | `cmake --build build --target ArrangementModesTest -j4 > $L/19-build-reverted.log 2>&1` | 0 |
| 4b test (no fix) | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure > $L/20-test-reverted.log 2>&1` | 8 |
| 4b reapply | `git apply $L/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene ArrangementModesTest -j4 > $L/21-build-reapplied.log 2>&1` | 0 |
| 4b test (fix) | `cd build/tests && ctest -R ArrangementModesTest --output-on-failure > $L/22-test-reapplied.log 2>&1` | 0 |
| Gates | `python3 -I /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/23-feature-check.log 2>&1` | 0, RESULT: PASS (all 8 rows PASS; complexity and file-length: no new item) |

Logs 01-12 in the folder are from an earlier attempt on this cluster and were not used as evidence here.

Delegation: Sonnet wrote the regression test I designed and ran the RED build and test. Haiku ran the GREEN build
and test, the family run, the 4b revert/reapply proof and the feature-check gates. I made the diagnosis, the design,
the product fix (a ~20-line single-file change, smaller than a request), the review of each diff and log, the report
and the commit. DeepSeek was not used.

## Other findings

- The finding text says "In Free mode". Free mode writes no fades (`ArrangementEdits.cpp:466`); the defect is in
  Crossfade mode.
- When a moved clip overlaps clips on both sides, its fade-in plus fade-out can exceed its length (e.g. moved [100,300),
  earlier [0,250), later [150,400)). This was already possible with single overlaps before this fix, and it is not
  changed here.

## Self-check

- **The test fails with the product change reverted and passes with it.** Yes. With
  `git apply -R $L/fix.patch` (EXIT 0) and a rebuild (EXIT 0), `ctest -R ArrangementModesTest` gave EXIT 8 with
  `Actual (moved->clipEdits().fadeInTicks): 50, Expected 100` (`20-test-reverted.log`). After `git apply $L/fix.patch`
  (EXIT 0) and a rebuild (EXIT 0), it gave EXIT 0, "100% tests passed out of 1" (`22-test-reapplied.log`).
- **Deterministic.** Yes. The test calls `arrangement::applyOverlap` directly on clips at fixed tick positions
  (0/300, 0/250, 450/350, 550/350, 200/400). It has no clock, sleep, thread or audio engine playback. The processing
  order is the fixed creation order of `Track::getClips()`.
- **At the cause and complete.** Yes. The overwrite came from `crossfade()` (`ArrangementEdits.cpp:383-404`), and that
  is where it is fixed. Its only caller is `overlapOne` (`:426`), whose only caller is `applyOverlap` (`:476`).
  `applyOverlap`'s callers are `afterUserMove` (`:310`, the drag/command path) and the tests (fff search for
  `applyOverlap` / `overlapOne(`). All of them now combine fades. The siblings are consistent: the Trim path writes
  no fades, and `crossfadeContainer` (`:349-370`, the contained V) writes both clips from one containment and is
  unchanged. The `ClipOffsetFadeTest`, `ClipOffsetFadePairTest` and `LinkedClipGroupEditsTest` callers still pass
  (`18-test-family.log`, 4/4).
- **No collateral damage.** Yes. No save format, loader or `ClipEdits` field changed, so old projects load exactly as
  before. No limit or check was added. A single overlap produces exactly the old values, because max over one value
  is that value; the existing crossfade tests pass unchanged. Fades are combined only within one `applyOverlap` call
  (a fresh `MovedFades` at `:470`), so a clip's fade from an earlier gesture is still replaced as before. No
  audio-thread code changed.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED. The defect was real
  (RED output above).
