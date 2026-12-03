BLOCKED

# Cluster new-p14-332: loading accepts composites larger than the playback snapshot

new-p14-332: BLOCKED. The bug is REAL, and the fix is committed (ecaf55713a) and proven: RED exits 8, GREEN exits 0, details below. Only the
required gate step, `feature_check.py`, cannot complete from inside this lane.

## Blocker (missing capability)

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exits **1** (rerun this session,
  `23-feature-check.log`). It fails before printing its table:
  `bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane`
  (`CalledProcessError ... returned non-zero exit status 97`). The script computes its ratchet baseline in a checkout
  outside this worktree. The run rules forbid working around a refused command, so I did not hand-write the cache file
  `gate-baselines/23cd3568d9....json`.
- `tests/complexity-gate.sh --check` exits **2**: `complexity-gate: lizard is not installed — run: pip install lizard`
  (`26-gate-complexity.log`).
- What would unblock it: the owner pre-builds the baseline cache for base `23cd3568d9`, or allows the baseline checkout,
  and installs `lizard`. Then rerun `feature_check.py` and `submit_check.py`.
- Every other gate was rerun this session at HEAD 078028df16, directly in the worktree:
  - `fork-sources-gate.sh` exited 0, `all-sources-reproduce.sh` 0, `no-upstream-regression-gate.sh` 0,
    `scripted/check-namespace` 0, `no-tautology-gate.sh` 0, `doc-figures-gate.py` 0 (`26-gate-*.log`).
  - `file-length-gate.sh --check` exited 0, with no REGRESSION line.
- Fresh check at HEAD: `cmake --build build -j4 --target zene TakeLaneCompPlaybackTest TakeLaneTest` exited 0
  (`24-build-head.log`). `ctest -R '^(TakeLaneCompPlaybackTest|TakeLaneTest)$' --output-on-failure` exited 0 with 2/2 passed
  (`25-test-head.log`).

## Finding

`TakeLaneModel::loadSettings()` keeps a composite with more than `TakeLaneModel::MaxCompositeSpansPerLane`
(256) spans on one lane. A play handle snapshots at most 256 spans per lane, so on a project with 513
alternating segments, lane 0's 257th span is silent.

## Decision: REAL, fixed in the playback storage (the finding's third option)

Evidence on this branch, before the fix:

| Where | What |
| --- | --- |
| `src/core/TakeLanePersistence.cpp:146-163` | `loadSettings()` clears, reads every child, then runs `sortSegments(); mergeSegments();` with no budget check. |
| `src/core/TakeLanePersistence.cpp:183-191` | A segment is kept whenever its range is valid and its lane exists. |
| `src/core/SamplePlayHandle.cpp:377` (pre-fix) | `if (segment.laneIndex != lane \|\| m_compSpanCount >= MaxCompSpans) { continue; }` silently drops every span past the 256th. |
| `include/SamplePlayHandle.h:286-296` (pre-fix) | `MaxCompSpans = TakeLaneModel::MaxCompositeSpansPerLane` and a fixed `std::array` of that size. |
| RED run (`logs/02-test-red.log`, `logs/13-test-proof-red.log`) | `LOADED_SPAN_EVIDENCE span0=0.5000 span510(256th)=0.5000 span512(257th)=0.0000`. |

### Why not reject or repair on load

The finding offers two other remedies, rejecting or repairing the file on load. Both are ruled out by the branch's own contract:
- `tests/src/core/TakeLaneTest.cpp:303` `legacyOverBudgetCompositeSurvivesJournalAndFileRoundTrips` requires
  exactly this 513-segment over-budget composite to survive journal restore and file save/load unchanged
  (`verifyLegacyOverBudgetSegments`, `:92-101`). The fix that introduced the budget, `docs/qwen-fixes-2026-10/cluster-new-p9-406-port.md`
  ("`loadSettings()` is unchanged, so legacy over-budget composites still load"), kept loading on purpose.
- Rule 4, collateral damage: old projects must load exactly as before. Repair cannot keep the sound either, because
  alternating disjoint spans cannot be merged without changing the composite.

The defect is therefore the play handle's storage. It cannot represent a composite the model legitimately holds.

## Fix

- `include/CompSlip.h` and `src/core/CompSlip.cpp` (fork-new) get a new `CompSpanWindow`. It is a FIXED window of at
  most `Capacity = MaxCompositeSpansPerLane` contiguous runs of one lane, in output frames from the clip's
  start. `fill(segments, fromFrame)` clamps, converts and folds contiguous same-lane spans on the fly. It stores only
  runs that end after `fromFrame` and appends a run only when it is complete, so the capacity never cuts a stored run
  short. When a further run exists, it records `hasMore`. `needsRefill(at)` is true once playback passes the window's last run
  while more runs remain.
- `SamplePlayHandle`: `m_compSpans` and `m_compSpanCount` are replaced by `m_compWindow`, and the handle keeps
  `m_compModel` (the track's composite, null for an auditioned lane). `snapshotComp()` configures and fills the
  window. The old loop and the in-place fold are now `fill()`, which uses the same arithmetic and the same fold rule.
  `applyComp()` refills the window from `m_compModel->segments()` when `needsRefill(at)` is true, then gates exactly as before.
- For any lane with at most 256 runs, the window is filled once at construction and is the same span list the
  old code produced. `needsRefill` is never true, so the render is unchanged. The existing family tests pass unchanged (below).

### Realtime and concurrency

- `fill()` and `needsRefill()` are `noexcept`, write only the fixed array and read a `const std::vector`. They do not allocate, lock or
  log. The refill runs only for a composite whose lane has more runs than the window holds, and each refill is
  O(segments), bounded.
- The refill reads the composite on the audio thread, as `snapshotComp()` already did: the handle is constructed
  inside `SampleTrack::play` on the audio thread (`src/tracks/SampleTrack.cpp:222`). Every composite mutation runs under the
  AudioEngine change guard (`src/core/TakeLane.cpp` `changeLockForEdit()`, `src/core/TakeLanePersistence.cpp:148`), so it never runs during
  a period. The model is owned by `m_track`, which `play()` already dereferences.
- One behaviour difference applies only to over-budget composites. If the composite is edited while such a handle is still playing, the remainder
  after a refill follows the edited composite. Within budget, a handle still renders the composite it was created with.
  This is reasoning, not a TSan result: local TSan does not run on this machine.

### Test matrix

| Path | Coverage |
| --- | --- |
| Normal (in budget) | Existing `TakeLaneCompPlaybackTest` slots (`everySelectedSpanSoundsEvenPastTheOldThirtySecondCap`, `adjacentSameLaneDifferentSlipSegmentsDoNotDip`, `rebuildMergesFilledGapsIntoTheBaseLaneSoItDoesNotDip`, audition and slip slots) pass unchanged. |
| Failure / exhaustion (the bug) | New `everySpanOfALoadedOverBudgetCompositeSounds`: 513 alternating parts loaded through `loadSettings`. Spans 1, 256 and 257 of lane 0 sound, and the lane-1 part beside them stays silent. |
| Reconfiguration (load keeps the data) | The same test asserts `segments().size() == 513` after load. `TakeLaneTest` (`legacyOverBudgetCompositeSurvivesJournalAndFileRoundTrips`) passes. |
| Authoring refusals unchanged | `refusesSelectionsBeyondThePlaybackSpanBudget` and `refusesRebuildAndLaneRemovalBeyondThePlaybackSpanBudget` pass. |
| Audio thread | No new allocation, lock or log (see above). `AutomationRenderAllocationTest` and `TakeLaneCompPlaybackTest::clipCollectionDoesNotAllocateOnTheAudioThread` pass. |
| Platforms | Standard C++20 only (`std::array`, `std::pair`, `std::vector`); no Qt-6-only API. |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-332.r1/logs`. All ctest runs are from `build/tests`.

| Step | Command | Exit |
| --- | --- | ---: |
| RED build | `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` (`01-build-red.log`) | 0 |
| RED test | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` (`02-test-red.log`): 20 passed, 1 failed, `FAIL! everySpanOfALoadedOverBudgetCompositeSounds ... (the 257th lane-0 span of a loaded composite was dropped by the play handle) Loc: TakeLaneCompPlaybackTest.cpp(630)` | 8 |
| GREEN build | `cmake --build build --target zene TakeLaneCompPlaybackTest TakeLaneTest -j4` (`03-build-green.log`; the first try exited 2 because a helper was named `emit`, a Qt macro, which was then renamed `appendRun`) | 0 |
| GREEN test | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` (`04-test-green.log`) | 0 |
| Family | `ctest -R 'TakeLane\|FrozenTake\|ClipOffsetFade\|ClipFades\|SampleClipWindow\|RangeEdits\|LanesUpconvert\|RecordingPass\|W3Engine\|ClipConsolidate\|SamplePlayHandle\|CompSlip\|AudioBusPlayHandle' --output-on-failure` (`06-test-family.log`): 17/17 passed | 0 |
| Full build | `cmake --build build -j4` (`07-build-all.log`): refused by the guard, "build a named target" | 97 |
| Dependants build | `cmake --build build -j4 --target zene taptempo` plus all 30 test targets whose sources include `SamplePlayHandle.h` (`09-build-deps.log`) | 0 |
| Dependants test | `ctest -R '^(AudioBusPlayHandleQueueTest\|...\|TakeLaneTest)$'` for 30 tests (`10-test-deps.log`): 29 passed, 1 failed (`RecordToolsTest`) | 8 |
| RecordToolsTest rerun | `ctest -R '^RecordToolsTest$'` (`11-rerun-RecordToolsTest.log`) | 8 |
| RecordToolsTest WITHOUT the fix | same, after `git apply -R` (`14-test-recordtools-base.log`): the same single failure, `theRemainingRecordTime() 'left.ok' returned FALSE. (cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio')`, `RecordToolsTestParts1.h(296)`. This is pre-existing and environmental, not caused by this change. | 8 |
| 4b reverse | `git diff -- include/CompSlip.h include/SamplePlayHandle.h src/core/CompSlip.cpp src/core/SamplePlayHandle.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build -j4 --target zene TakeLaneCompPlaybackTest RecordToolsTest` (`12-build-proof-red.log`) | 0 |
| 4b RED test | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` (`13-test-proof-red.log`): the same FAIL at `:630`, `span512(257th)=0.0000` | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build -j4 --target zene TakeLaneCompPlaybackTest` (`15-build-proof-green.log`) | 0 |
| 4b GREEN test | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` (`16-test-proof-green.log`) | 0 |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`17-feature-check.log`) exited **1** and
printed no table. Its ratchet-baseline step runs `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`
outside this worktree, and the guard refused it: "bunny-guard: ... is not allowed in a Bunny lane", exit 97. I did not
work around the guard. Instead I ran the same gate commands that the script lists, directly in this worktree (`19-gate-*.log`):

| Gate | Command | Exit |
| --- | --- | ---: |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| file-length | `bash tests/file-length-gate.sh --check`: "PASS (check mode: no regressions; baseline not written)" | 0 |
| complexity | `bash tests/complexity-gate.sh --check`: "complexity-gate: lizard is not installed" | 2 (BLOCKED: tool missing) |

Complexity was checked by hand because lizard is not installed, and installing it would need a network download. These counts are
from reading the code, not from the tool. `CompSpanWindow::fill` has CCN about 8 (for, 3 ifs, 2 `&&`). `applyComp` is about 7. `segmentFrames`, `appendRun`
and `needsRefill` are about 3 each. `configure` and `setWhole` are 1. All are at or under 10. No new file was created.

## Registration

- `include/SamplePlayHandle.h` and `src/core/SamplePlayHandle.cpp` (inherited) each have a new reason line in
  `tests/upstream-modifications.txt`.
- `include/CompSlip.h` and `src/core/CompSlip.cpp` are already fork-new (`tests/fork-sources.txt`).
  `tests/src/tracks/TakeLaneCompPlaybackTest.cpp` is already registered.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-332` (`21-submit-check.log`) exited 1.
It reported PASS for commits, clean tree, report and tests added, and FAIL for `gates (feature_check.py)`. That FAIL is the
guard refusing the script's baseline `git checkout --detach` outside this worktree (exit 97, `17-feature-check.log`). Every
gate the script runs was run directly in the worktree (table above). All pass except complexity, which cannot run because
`lizard` is not installed; its CCN is counted by hand above. I cannot clear this item from inside the lane. It needs the owner to allow the
baseline checkout or to provide a cached baseline for base `23cd3568d9`. After the commit, `fork-sources-gate.sh` exited 0 and
`all-sources-reproduce.sh` exited 0 (`20-gate-*.log`).

- **Fails without the fix, passes with it.** `git apply -R logs/fix.patch` exited 0. Then the RED build exited 0, and
  `ctest -R '^TakeLaneCompPlaybackTest$'` exited **8** with FAIL at `TakeLaneCompPlaybackTest.cpp(630)`, `span512(257th)=0.0000`
  (`13-test-proof-red.log`). `git apply logs/fix.patch` exited 0. Then the GREEN build exited 0, and the same ctest exited **0** (`16-test-proof-green.log`).
- **Deterministic.** The test renders offline through the real `SamplePlayHandle` with the file's `render()` helper. It uses
  constant-level synthetic takes (0.5 and 0.25), a fixed rate `m_rate`, and a composite injected through `loadSettings()` from
  an in-memory `QDomDocument`: 513 parts of 2 ticks each. It has no wall clock, sleep, thread or audio device.
- **At the cause and complete.** The cause is the play handle's fixed storage (`SamplePlayHandle::snapshotComp`). The loader keeps
  the data by contract (`TakeLaneTest.cpp:303`). Checked siblings:
  - `applyComp` is the only reader of the span storage (`m_compSpans` and `m_compSpanCount` had no other users, per an fff search).
  - The audition branch now uses `setWhole`.
  - `MaxCompSpans` stays equal to `MaxCompositeSpansPerLane`.
  - The authoring refusals in `TakeLane.cpp` (`withinPlaybackSpanBudget`) and the `comp.*` commands are unchanged. They still refuse to
    author an over-budget comp, and their tests pass.
  - Offline renders (`clip.consolidate`, freeze) use the same handle, and `ClipConsolidateTest`, `FrozenTake*` and `FreezeRegionRepairTest` pass.
  - The slipped-read sibling `CompSlipReaders` has its own, different 32-span cap, listed under Other findings.
  - All 30 test targets that include `SamplePlayHandle.h`, plus `zene` and `taptempo`, were rebuilt (exit 0).
- **No collateral damage.** No load path changed: `TakeLanePersistence.cpp` is untouched, and the legacy guard test passes. No limit or
  check was added. The window only adds storage, and a composite within budget fills it once, with the same span list as before.
  29 of 30 dependent tests pass. `RecordToolsTest` fails identically without the fix (`14-test-recordtools-base.log`).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED.

Delegation: Sonnet wrote the RED regression test (`everySpanOfALoadedOverBudgetCompositeSounds`) and ran its RED build and test. A second Sonnet
implemented the fix I designed (`CompSpanWindow` and the SamplePlayHandle changes) and ran the GREEN and family tests. Haiku built the 30
dependent test targets and `taptempo` and ran their tests. I diagnosed the bug, designed the fix, reviewed the diffs, and ran the full-build
attempt, the 4b proof and the gates myself. DeepSeek was not used: no task was mechanical enough to justify a fourth worker.

## Other findings

- `include/CompSlip.h:69`: `CompSlipReaders::MaxSpans = 32` caps SLIPPED spans per clip. `CompSlipReaders::addSpan`
  (`src/core/CompSlip.cpp`) drops the 33rd and later slipped span, which then plays at its own place (unslipped). No authoring path
  bounds the number of slipped spans, so an in-budget comp can hit this too. It is a separate, pre-existing cap and was not changed here.
- `RecordToolsTest::theRemainingRecordTime` fails on this machine with and without this change (it cannot measure the volume
  holding `/home/kruzzzzy/Documents/Zene Studio`). This looks environmental.
- `feature_check.py`'s baseline step is refused by the lane guard (exit 97), and `tests/complexity-gate.sh` needs `lizard`, which
  is not installed here.
