ALREADY-FIXED

# Cluster new-p14-67-port: restoring a removed track can lose its arrangement position

**Verdict: ALREADY-FIXED on this branch.** The product code already captures the
removed track's container index and reinserts the restored track at that index.
No product file was changed by this unit. The ported change is the deterministic
in-process regression test plus this report.

## The finding and the code that answers it (this tree)

The finding points at `control::restoreTrackFromXml()`
(`src/core/ControlEditSupport.cpp:505-515`), whose last step is
`Track::create(element, container)` at `:514`; that factory appends the new track
to the container. The position is deliberately the removal inverse's job, and the
inverse carries it:

- `src/core/ControlStructuralSupport.cpp:273` —
  `const int index = trackIndexIn(song, track);` captures the track's index in
  the song container before the delete.
- `src/core/ControlStructuralSupport.cpp:289-291` — the undo lambda calls
  `if (restored != nullptr) { moveTrackToIndex(restored, index); }`
  (`// ... and where it was, not at the end: the restore path appends`).
- The lane-group sibling carries the same placement:
  `src/core/ControlStructuralSupport.cpp:340-350` (`restoreGroup()`), at `:346`
  `moveTrackToIndex(restored, capture.index);`, fed in ascending captured-index
  order by `journalTrackRemovalWithLanes()` (`:363-384`, sort at `:375-376`).
- The intended contract is explicit in `include/ControlStructuralSupport.h:113-117`:
  the structural step's undo "recreates the track ... at the index it was removed
  from" (and `:128-139` for the owner-plus-lanes group).
- Both production deletion paths reach `journalTrackRemoval` /
  `journalTrackRemovalWithLanes` and nothing else:
  `src/core/ControlCommandsArrangement.cpp:350-356` (`track.remove`) and
  `src/gui/tracks/TrackOperationsWidget.cpp:397-402` (the arranger's delete).
- Provenance: the reinsertion came with branch commit `3c803aaf88`, an ancestor
  of HEAD (`git merge-base --is-ancestor 3c803aaf88 HEAD` -> EXIT=0).

Every other production caller of `restoreTrackFromXml()` preserves position too:
`ControlCommandsRenderBounce.cpp:263-265` and
`ControlCommandsTrackFlatten.cpp:126-128` both call `moveTrackToIndex(back, index)`;
`ControlCommandsTrackRole.cpp:218-221` calls `moveTrackToIndex(replacement, index)`;
`ControlCommandsDawProject.cpp:216-226` rebuilds the whole song in the captured
`snapshot.trackXml` order. The only non-positional caller is
`tests/src/core/UnclaimedTrackTypeTest.cpp:419` (a refusal check).

## Test matrix

| Case | Coverage |
| --- | --- |
| normal path: remove the middle track of A, B, C, undo | `ControlEditCommandsTest::theRemovedTrackComesBackAtItsIndex` asserts `track.remove` reports index 1, container becomes A, C, and one `control.undo` restores A, B, C in order |
| failure path: restore returns null / reinsertion omitted | the same slot fails with the reinsertion removed: `the removed track was APPENDED, not restored at index 1: trk-3,trk-5,trk-4` |
| exhaustion / reconfiguration | not in this unit (the bug is container ordering; no limit or config participates) |
| audio-thread constraints | test only; no product code and no audio-thread path changed |
| supported platforms | C++20/QtTest code using existing APIs only, compiled and run on this Linux/Qt 6.12 box |

## Regression test added

- `tests/src/core/ControlEditCommandsTest.cpp:45-52` — file-local `trackOrder()`
  helper reading the song's track ids in container order.
- `tests/src/core/ControlEditCommandsTest.cpp:220-227` — slot declaration
  `theRemovedTrackComesBackAtItsIndex()`.
- `tests/src/core/ControlEditCommandsTestParts2.h:336-381` — the deterministic
  slot: adds A, B, C through `track.add`, removes B (the middle) through
  `track.remove`, checks the reported index and the post-removal order, runs one
  `control.undo`, and compares the full container order with A, B, C.

Deterministic: only synchronous command calls on the UI thread inside
`QTEST_GUILESS_MAIN`; no clock, sleep, timer or thread.

## Commands and results (this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-67-port.r2/logs`.

| Step | Command | Result |
| --- | --- | --- |
| build test target (fix present) | `cmake --build build -j4 --target ControlEditCommandsTest > .../logs/build-1-green.log 2>&1` | BUILD_EXIT=0 |
| run new slot (fix present) | `cd build/tests && ./ControlEditCommandsTest theRemovedTrackComesBackAtItsIndex > .../logs/test-1-green-slot.log 2>&1` | TEST_EXIT=0; `Totals: 3 passed, 0 failed` |
| create RED mutation patch | temporarily replace `ControlStructuralSupport.cpp:291` with `if (restored != nullptr) { (void)index; }`; `git diff -- src/core/ControlStructuralSupport.cpp > .../logs/red-revert.patch` | DIFF_EXIT=0 |
| build mutated (RED) | `cmake --build build -j4 --target ControlEditCommandsTest > .../logs/build-2-red.log 2>&1` | BUILD_EXIT=0 |
| run new slot (RED) | `cd build/tests && ./ControlEditCommandsTest theRemovedTrackComesBackAtItsIndex > .../logs/test-2-red-slot.log 2>&1` | **TEST_EXIT=1**; `FAIL! ... 'trackOrder() == before' returned FALSE. (the removed track was APPENDED, not restored at index 1: trk-3,trk-5,trk-4)` at `ControlEditCommandsTestParts2.h(378)`; `Totals: 2 passed, 1 failed` |
| restore product line, rebuild zene + test | restore line 291; `git diff --stat` shows only the two test files; `cmake --build build -j4 --target zene ControlEditCommandsTest > .../logs/build-3-restored.log 2>&1` | BUILD_EXIT=0 |
| run new slot (GREEN) | `cd build/tests && ./ControlEditCommandsTest theRemovedTrackComesBackAtItsIndex > .../logs/test-3-green-slot.log 2>&1` | TEST_EXIT=0; `Totals: 3 passed, 0 failed` |
| family ctest | `cd build/tests && ctest -R '^ControlEditCommandsTest$' --output-on-failure > .../logs/test-4-family.log 2>&1` | CTEST_EXIT=0 |
| gates | `FEATURE_CHECK_LOG_DIR=.../logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` | **GATES_EXIT=0**, `RESULT: PASS` |

Gate table (`logs/gates-1.log`):

```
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

## Files changed

- `tests/src/core/ControlEditCommandsTest.cpp` — `trackOrder()` helper and slot
  declaration.
- `tests/src/core/ControlEditCommandsTestParts2.h` — regression slot body.
- `docs/qwen-fixes-2026-10/cluster-new-p14-67-port.md` — this report.

Both test files already existed and were registered; no new product file, no
control command added.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** With `ControlStructuralSupport.cpp:291` replaced by
  `(void)index;` (the reinsertion removed; `logs/red-revert.patch`), the rebuilt
  slot exits **1** (`logs/test-2-red-slot.log`: `the removed track was APPENDED,
  not restored at index 1: trk-3,trk-5,trk-4`). With the branch's line restored
  and rebuilt it exits **0** (`logs/test-3-green-slot.log`, 3 passed, 0 failed),
  and the target's ctest exits **0** (`logs/test-4-family.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It makes
  three `track.add` calls, one `track.remove` and one `control.undo` on the UI
  thread in `QTEST_GUILESS_MAIN` (`Engine::init(true)` and
  `ControlRegistry::setReady(true)` in `initTestCase`,
  `ControlEditCommandsTestParts1.h:27-30`). The only seam is the song's own
  container order (`Engine::getSong()->tracks()` read by `trackOrder()`).
- **The fix is at the cause and complete: every caller and sibling checked.**
  `restoreTrackFromXml()` is the appending primitive; both removal inverses carry
  the index (`ControlStructuralSupport.cpp:273`/`:291` and
  `:346`/`:375-376`). Both production deletion paths use those helpers
  (`ControlCommandsArrangement.cpp:350-356`,
  `TrackOperationsWidget.cpp:397-402`). All other production callers of the
  primitive are positional or whole-song ordered, listed above.
- **No collateral damage.** No product file is changed by this unit, so project
  save/load, model formats, command schemas, undo depth/semantics and limits are
  byte-for-byte as before. Only an existing test fixture and this report changed;
  both test files are within the 500-line file-length gate and the new slot is
  within the complexity gate (`logs/gates-1.log`). No audio-thread code touched.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)
  or the intended contract that shows it.** `src/core/ControlStructuralSupport.cpp:273`
  (`trackIndexIn(song, track)`) and `:291` (`moveTrackToIndex(restored, index)`),
  matching the contract in `include/ControlStructuralSupport.h:113-117`; the lane
  sibling is `:340-350` and the fresh red/green proof above shows the behaviour.

## Other findings

- `src/core/ControlCommandsArrangement.cpp:363-365` still has a stale comment
  saying "the restored track would be appended" when explaining why
  `track.remove` returns `index`. The index reply is still useful; the wording
  describes the pre-`3c803aaf88` state. Documentation only, not changed here.
