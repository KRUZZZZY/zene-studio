FIXED

new-p11-24: FIXED

# Cluster new-p11-24 — `comp.select` / `comp.rebuild` left the project clean

The finding is real. `comp.select` (`src/core/ControlCommandsCompEdits.cpp`, the
`selectSegment` call) and `comp.rebuild` (the `rebuild` call) wrote the
composite and never called `Song::setModified()`, while every other composite
handler on this branch does: `comp.move_edge`
(`src/core/ControlCommandsCompGroup.cpp:183`), `comp.select_group` (`:241`),
`comp.split_passes` (`:303`), `comp.take_select` (`:358`) and
`comp.play_all_takes` (`:407`). The composite is saved state — `Track::saveTrack`
writes the `<takelanes>` element holding the lane list and the segments
(`src/core/Track.cpp:766-769`) — so an edit made with either command could be
closed without a save prompt: `MainWindow` decides from `Song::isModified()`
(`src/gui/MainWindow.cpp:791`).

Fix: one decision for both handlers — `markCompositeChange()` in the file's
anonymous namespace (`src/core/ControlCommandsCompEdits.cpp:115`).

- `comp.select`: `src/core/ControlCommandsCompEdits.cpp:184`
  (`markCompositeChange(before, after);`), with the after-state reused for the
  reply instead of being computed a second time.
- `comp.rebuild`: `src/core/ControlCommandsCompEdits.cpp:262`, the same call.
- `Engine.h` included for `Engine::getSong()`
  (`src/core/ControlCommandsCompEdits.cpp:41`); no header declaration changed.

The conditional is deliberate: a selection that paints the choice already there,
and a spanless `comp.rebuild` of a composite that is already well formed (the
command's own documented idempotent case), change no saved field. `comp.select`
and `comp.rebuild` never wrote the sound and still do not; the take half
(`comp.lane_add` / `comp.lane_remove` / `comp.assign`) is untouched — see Other
findings.

## Round 2 — the complexity ratchet

Round 1 put the comparison inline in both handlers, and the external check sent
the work back:
`RATCHET REGRESSION: new function over target: lmms::registerCompRebuild@196-273@src/core/ControlCommandsCompEdits.cpp (CCN 11)`.
Measured with the gate's own tool (`python3 -m lizard --csv`):

| Tree | `registerCompRebuild` | `registerCompSelect` | helper |
|---|---|---|---|
| round-1 commit `ba84f1d5` | CCN 11 (over the target of 10) | 7 | — |
| repaired (this round) | CCN 10 | 6 | `markCompositeChange` CCN 2 |

The behaviour is unchanged; the decision moved to the helper, so the handler is
back at its baseline complexity and the new function is inside the target. No
baseline, target or gate was edited. `bash tests/complexity-gate.sh --check` on
the repaired tree ends `PASS (check mode: no regressions; baseline not written)`,
EXIT=0 (`complexity-gate-3.log`), with no `REGRESSION` line naming this file.

The same external check that sent round 1 back now passes on the committed tree:
`kads_submit_extra.py --worktree <worktree>` prints `kads_submit_extra:
weakening, registration and ratchet checks pass against base 3436a808b6`,
EXIT=0 (`kads-submit-extra-1.log`), run with the lizard venv on PATH so its
ratchet step really executes — `lizard` is not installed system-wide on this
box, so the venv lives under the run's `tmp/` and nothing in the repository or
the shared environment changed.

## Regression test

`tests/src/core/TakeLaneCompTest.cpp:496`, slot
`aCompositeChangeMarksTheProjectModified`. It uses the file's existing
`revtest::run` harness (the same `ControlRegistry::invoke` the other slots use)
and `Song::noteProjectSaved(QString())` to make the project clean, the idiom
`tests/src/core/ControlVcaEditGroupsTest.cpp:321-350` already uses for this
exact flag. No timing, sleeps or threads: the flag is read straight after each
synchronous command.

| Case | Assertion | Line |
|---|---|---|
| Refusal writes nothing (unknown lane) | stays clean | `TakeLaneCompTest.cpp:519-521` |
| Normal path: `comp.select` paints a new choice | modified | `:528` |
| Same choice painted twice | stays clean | `:534` |
| `comp.rebuild` over a span pads the composite | modified | `:544` |
| Spanless rebuild of a well-formed composite | stays clean | `:555` |

Exhaustion path: the model refusal (`canSelect` refusing past
`TakeLaneModel::MaxCompositeSpansPerLane = 256`, `include/TakeLane.h:169`) is
reached only through 256 disjoint spans, so the test covers the refusal branch
that is cheap and deterministic (unknown lane, refused before the checkpoint)
instead of synthesising 256 spans. The larger claim — that a refused command
never dirties the project — is what the case above measures. Audio thread: this
is command-thread code; nothing new allocates, locks or logs on the audio
thread, and no control command was added. Build requirements: only
`QJsonObject::operator!=` (Qt 5 and Qt 6) and `Engine::getSong()`, both already
used by the group's other handlers.

## Commands and exit codes

Every command ran in the worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-24`
and wrote a new numbered file in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-24.r1/logs`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target TakeLaneCompTest -j4` (test added, no product change) | 0 | `build-1.log` |
| 2 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`) | 8 | `test-1.log` |
| 3 | `cmake --build build --target zene TakeLaneCompTest -j4` (with the fix) | 0 | `build-2.log` |
| 4 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`) | 0 | `test-2.log` |
| 5 | `cmake --build build --target TakeLaneTest TakeLaneCompPlaybackTest RecordToolsTest RecordingPassTest ClipConsolidateTest -j4` | 0 | `build-3.log` |
| 6 | `ctest -R "TakeLane\|RecordTools\|RecordingPass\|ClipConsolidate" --output-on-failure` (cwd `build/tests`) | 8 | `test-3.log` |
| 7 | `cmake --build build --target RecordToolsNoEngineTest TakeLanesPanelTest MidiCompLaneGuiTest ItemListPanelTest -j4` | 0 | `build-4.log` |
| 8 | `ctest -R "TakeLane\|RecordTools\|RecordingPass\|ClipConsolidate\|ItemListPanel\|MidiCompLane" --output-on-failure` (cwd `build/tests`) | 8 | `test-4.log` |
| 9 | `git diff -- src/core/ControlCommandsCompEdits.cpp > .../logs/fix.patch` | 0 | `apply-revert.log` |
| 10 | `git apply -R .../logs/fix.patch` | 0 | `apply-revert.log` |
| 11 | `cmake --build build --target TakeLaneCompTest RecordToolsTest -j4` (product fix reversed) | 0 | `build-5.log` |
| 12 | `ctest -R "^TakeLaneCompTest$\|^RecordToolsTest$" --output-on-failure` (cwd `build/tests`, fix reversed) | 8 | `test-5.log` |
| 13 | `git apply .../logs/fix.patch` | 0 | `apply-reapply.log` |
| 14 | `cmake --build build --target zene TakeLaneCompTest -j4` | 0 | `build-6.log` |
| 15 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`, fix restored) | 0 | `test-6.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

The evidence those runs printed:

- Run 2 (RED, before any product change) and run 12 (RED, product fix reverted):
  `FAIL!  : TakeLaneCompTest::aCompositeChangeMarksTheProjectModified()
  'song->isModified()' returned FALSE. (comp.select left the project clean)` at
  `../../tests/src/core/TakeLaneCompTest.cpp(528)`; ctest `EXIT=8` both times.
- Run 4 and run 15 (GREEN, fix in place): `1/1 Test #256: TakeLaneCompTest ...
  Passed`; `100% tests passed out of 1`; ctest `EXIT=0`.
- Run 8 (family): `9/10` passed — `TakeLaneCompTest`, `TakeLaneTest`,
  `RecordingPassTest`, `ClipConsolidateTest`, `RecordToolsNoEngineTest`,
  `ItemListPanelTest`, `TakeLanesPanelTest`, `TakeLaneCompPlaybackTest`,
  `MidiCompLaneGuiTest`. The one failure is
  `RecordToolsTest::theRemainingRecordTime` — `'left.ok' returned FALSE. (cannot
  measure the volume holding '/home/kruzzzzy/Documents/Zene Studio')`, a disk
  measurement of the default project directory. Run 12 reproduces the identical
  failure with the product fix reverted, so it pre-dates this change.
- Run 16: `RESULT: PASS` with `PASS` on fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity
  and file-length.

### Round 2 runs (log folder `.../new-p11-24.r2/logs`)

The product change is now the two commits `0eb958743d` + this round's, so the
reverse proof diffs the product file against the branch base `3436a808b6`: that
patch is the whole change, and reversing it restores the pre-fix handler.

| # | Command | EXIT | Log |
|---|---|---|---|
| 17 | `cmake --build build --target zene TakeLaneCompTest -j4` (repaired tree) | 0 | `build-1.log` |
| 18 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`) | 0 | `test-1.log` |
| 19 | `git diff 3436a808b6 -- src/core/ControlCommandsCompEdits.cpp > .../logs/fix.patch` | 0 | `apply-revert.log` |
| 20 | `git apply -R .../logs/fix.patch` | 0 | `apply-revert.log` |
| 21 | `cmake --build build --target TakeLaneCompTest -j4` (product change reversed) | 0 | `build-2.log` |
| 22 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`, reversed) | 8 | `test-2.log` |
| 23 | `git apply .../logs/fix.patch` | 0 | `apply-reapply.log` |
| 24 | `cmake --build build --target zene TakeLaneCompTest -j4` (restored) | 0 | `build-3.log` |
| 25 | `ctest -R "^TakeLaneCompTest$" --output-on-failure` (cwd `build/tests`, restored) | 0 | `test-3.log` |
| 26 | `cmake --build build --target TakeLaneTest TakeLaneCompPlaybackTest RecordToolsTest RecordingPassTest ClipConsolidateTest RecordToolsNoEngineTest TakeLanesPanelTest MidiCompLaneGuiTest ItemListPanelTest -j4` | 0 | `build-4.log` |
| 27 | `ctest -R "TakeLane\|RecordTools\|RecordingPass\|ClipConsolidate\|ItemListPanel\|MidiCompLane" --output-on-failure` (cwd `build/tests`) | 8 | `test-4.log` |
| 28 | `PATH=<lizard venv>/bin:$PATH bash tests/complexity-gate.sh --check` | 0 | `complexity-gate-3.log` |
| 29 | `python3 -m lizard --csv <HEAD copy> / src/core/ControlCommandsCompEdits.cpp` (CCN per function) | 0 | measured: 11 → 10, helper 2 |
| 30 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

What runs 17-27 printed: run 22 is the RED —
`FAIL!  : TakeLaneCompTest::aCompositeChangeMarksTheProjectModified()
'song->isModified()' returned FALSE. (comp.select left the project clean)`, ctest
`EXIT=8`; run 25 is the GREEN — `1/1 Test #256: TakeLaneCompTest ... Passed`,
`EXIT=0`; run 27 is the family — the same `9/10` with only
`RecordToolsTest::theRemainingRecordTime`'s environmental volume-measurement
failure. Runs 18 and 21 show the test binary built cleanly in both directions, so
the RED is the assertion, not a build break.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** Reverted: run 10 `git apply -R` EXIT=0, run 11 build EXIT=0,
  run 12 ctest EXIT=8 with the assertion above. Restored: run 13 `git apply`
  EXIT=0, run 14 build EXIT=0, run 15 ctest EXIT=0. The same test also failed
  before the fix was ever written (round-1 runs 1-2, `test-1.log` in the r1 log
  folder), and again in round 2 with the whole product change reversed (run 22).
- **The test is deterministic.** No wall clock, sleeps, threads or timers. It
  calls the commands through `revtest::run` (`ControlRegistry::invoke`) and
  reads `Song::isModified()` immediately after each synchronous return; the
  clean starting state is injected with `Song::noteProjectSaved(QString())`, the
  same seam `ControlVcaEditGroupsTest` uses, because `setModified(bool)` is
  private. Segment counts and ranges are fixed integers derived from the fixture
  WAV's length, not from elapsed time.
- **The complexity ratchet stays inside its target without an edit to any gate.**
  The round-1 inline comparison made `registerCompRebuild` CCN 11; lizard on the
  round-1 commit measures 11, on this tree 10, and the extracted
  `markCompositeChange` 2 (`registerCompSelect` 7 → 6). `bash
  tests/complexity-gate.sh --check` ends `PASS (check mode: no regressions;
  baseline not written)` with EXIT=0 (run 28). `tests/complexity-baseline.tsv`,
  `tests/complexity-gate.sh` and every limit are untouched — `git status` after
  the commit shows only the product file, the test file and this report.
- **The fix is at the cause and complete.** Both reported handlers now mark the
  change; their siblings were checked one by one: `comp.move_edge` (`:183`),
  `comp.select_group` (`:241`), `comp.split_passes` (`:303`),
  `comp.take_select` (`:358`), `comp.play_all_takes` (`:407`) in
  `src/core/ControlCommandsCompGroup.cpp` already call `setModified()`, and the
  other path into the same model call — `moveEdge` also calls
  `TakeLaneModel::selectSegment` — is consistent with the fixed `comp.select`.
  `comp.get_state` and `comp.audition` write nothing and correctly stay
  read-only/monitoring.
- **No collateral damage.** No serialisation, load or schema code changed; old
  projects load through the same `Track::loadTrack` path. No limit or check was
  added or tightened. Behaviour outside the bug is unchanged except that a
  composite write now sets the flag it should have set: the reply objects, the
  transaction payloads, the undo steps and the take audio are byte-for-byte what
  they were (`comp.select`'s reply still carries the same composite object, now
  from the single post-write read).
- **Sibling commands in the command files changed (all 14 `comp.*` ids in
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`).**
  - Write saved state and mark it: `comp.select` and `comp.rebuild` (fixed
    here), `comp.move_edge` (`src/core/ControlCommandsCompGroup.cpp:183`),
    `comp.select_group` (`:241`), `comp.split_passes` (`:303`),
    `comp.take_select` (`:358`), `comp.play_all_takes` (`:407`).
  - Write nothing, correctly unchanged: `comp.get_state` and `comp.lane_list`
    (read-only), and `comp.audition`, which changes monitoring state only -
    "not serialized, not journalled" (`include/TakeLane.h:274-283`), so marking
    the project there would be a false dirty.
  - Write saved state and do not mark it — pre-existing, outside this finding and
    unchanged here: `comp.lane_add` (`src/core/ControlCommandsComp.cpp:136`),
    `comp.lane_remove` (`:209`), `comp.assign` (`:333`), `comp.cycle`
    (`src/core/ControlCommandsRecordingPass.cpp:133`). Same defect class as this
    one, reported in Other findings for its own job.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  FIXED, and the RED runs above show the defect on this branch before the
  change.

## Other findings

- The same missing mark exists in four comp handlers this finding does not name
  and this job does not change: `comp.lane_add`
  (`src/core/ControlCommandsComp.cpp:136`), `comp.lane_remove` (`:209`),
  `comp.assign` (`:333`) and `comp.cycle`
  (`src/core/ControlCommandsRecordingPass.cpp:133`). All four write saved
  Track/Clip state (the lane list, the clip's lane tag, and - for `comp.cycle` -
  the same segment list `comp.select` writes) without calling
  `Song::setModified()`. Worth its own finding; a test in
  `TakeLaneCompTest`'s style fails on the current tree.
- `RecordToolsTest::theRemainingRecordTime` fails on this box before and after
  this change: `cannot measure the volume holding '/home/kruzzzzy/Documents/Zene
  Studio'` (`tests/src/core/RecordToolsTestParts1.h:296`). Environment, not this
  cluster.
