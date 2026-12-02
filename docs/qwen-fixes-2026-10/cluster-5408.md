ALREADY-FIXED

# Cluster 5408 — Tempo map snapshot has a C++ data race

## Verdict

ALREADY-FIXED on this branch (`bugs/qwen-5408`) by commit `540c43a686` ("Fix bounded tempo
map snapshots (cluster new-p10-412-port-port)"). `git merge-base --is-ancestor 540c43a686 HEAD` → EXIT=0.

The finding describes the old seqlock. In that design `snapshot()` copied the non-atomic `m_map` while
an `m_version` odd/even counter guarded it (`copy = m_map;` inside a `do … while (version …)` loop).
`git show 540c43a686 -- include/TempoMap.h` shows that loop and `m_version` being removed.
`include/TempoMap.h` no longer has an `m_version` member. The fff search for `m_version` finds it only in
`ModulationLayer.h`, `CompressorKeyFilter.h` and unrelated QString members.

## Evidence (current code)

- `include/TempoMap.h:339-347`: `snapshot()` never reads `m_map`. It increments `m_snapshotReaders`, loads
  `m_publishedSnapshot` and copies `m_snapshots[published]`, a complete map that is already published.
  Then it decrements the counter. All of these atomics are `seq_cst`.
- `include/TempoMap.h:303-329`: `edit()` changes `m_map` only on the control thread. It writes the
  copy into `m_snapshots[1 - published]`, the buffer that is not published, and does so only after it has
  seen `m_snapshotReaders == 0` (`:314-317`). Then it publishes with a `seq_cst` store (`:319`).
- **Why the buffer copy is free of data races.** There is exactly one writer, so `m_publishedSnapshot`
  changes only in `edit()`. Suppose a reader's `fetch_add` comes after the writer's `readers == 0` load in
  the single total order of `seq_cst` operations. Then the reader's later load of `m_publishedSnapshot`
  can only see the value from before the store at `:319`. That value is the other buffer, not `target`.
  Now suppose a reader's `fetch_add` comes earlier. Then the writer's wait at `:314` keeps it from writing
  until that reader has done its `fetch_sub`. In both cases the write to `m_snapshots[target]` and a
  reader's copy of the same buffer are ordered by happens-before. Neither the writer nor a reader
  writes a buffer while another thread copies it, so the old "benign" race is gone.
- `include/TempoMap.h:355-371` / `:386-396`: the realtime pinned path (`withRealtimeMap`,
  `publishRealtime`) uses the same pattern with per-slot reader counts and a re-check of `m_rtLive`.
  The writer writes only the slot that is not live, after its reader count reaches 0. A reader that
  pinned a stale slot sees the change at the re-check (`:362`) and backs off. It never reads that slot.
- Audio-thread callers use only these two paths: `src/core/Song.cpp:1545` and `src/core/Track.cpp:1591`
  (`withRealtimeMap`). The direct `tempoMap().map()` readers that fff found are control-command and GUI
  code (`src/core/ControlCommands*.cpp`, `SongSections.cpp` save, `BatchFreeze.cpp`, `BounceInPlace.cpp`).
- Existing regression coverage, added by `540c43a686`:
  `tests/src/core/TempoMapTest.cpp:554-612`, `thePublisherSnapshotIsBoundedWhileAnEditIsInFlight`. It holds a
  writer paused inside `edit()` and checks that `snapshot()` answers in one attempt with the last
  published map (`QCOMPARE(state.attempts, 1)`, `observed.size() == published.size()`).
  `tests/src/core/FreezeRegionRepairTest.cpp:425-430` uses the pin probe to drive a publication between a
  realtime pin and its re-check.

Limit: TSan does not run on this machine. The argument for no data race above rests on the design and the
C++ `seq_cst` total order. No tool observed it.

No product code was changed, so the brief's RED/GREEN step (4b) does not apply. The manifest carries a
`code-reference` (`include/TempoMap.h:339`).

## Commands run

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5408.r1/logs/`.

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `git merge-base --is-ancestor 540c43a686 HEAD` | 0 | (shell) |
| 2 | `cmake --build build --target zene TempoMapTest -j4` | 0 | `build-1.log` |
| 3 | `cd build/tests && ctest -R TempoMap --output-on-failure` | 8 | `test-1.log`. The pattern also matched sibling tests whose executables were not built in this tree ("Not Run": ControlTempoMapCommandsTest, TempoMapPersistenceTest, TempoMapPanelTest). Not a failure of the code under review |
| 4 | `cd build/tests && ctest -R '^TempoMapTest$' --output-on-failure` | 0 | `test-2.log`: "1/1 Test #448: TempoMapTest ... Passed", "100% tests passed out of 1" |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 | `gates-1.log`: **refused by the environment, not a gate result.** The script's own `git -C …/gate-baselines/tree checkout -q --detach 23cd3568d9…` was blocked by bunny-guard ("is not allowed in a Bunny lane"), and the script died with `CalledProcessError … exit status 97` before printing its table. Per the brief, I did not work around a refused command. This commit changes no product code (it adds only this report), so no gate input changed |

## Other findings

- `include/ModulationLayer.h:389-393, 471-478` still uses the seqlock pattern that `540c43a686` removed
  here: a non-atomic value copy bracketed by an `m_version` odd/even counter. The comment at `:340` points
  back to the "honest limits" of `TempoMapPublisher`, which no longer exist. By the letter of the
  standard this is the same data race. It is out of scope for this cluster and not changed here.
- `plugins/Compressor/CompressorKeyFilter.h:99-122` is a versioned (seqlock-style) hand-off of the
  same kind. Not inspected in depth.

## Self-check

- **Regression test fails with the product change reverted and passes with it.** Not applicable.
  The verdict is ALREADY-FIXED and this session changed no product code, so there is nothing to revert
  (step 4b). The existing guard test `TempoMapTest::thePublisherSnapshotIsBoundedWhileAnEditIsInFlight`
  (`tests/src/core/TempoMapTest.cpp:554-612`) came in with the fix `540c43a686`. It passes on this branch:
  `ctest -R '^TempoMapTest$'` → EXIT=0 (`test-2.log`). I did not re-run its RED against the old seqlock
  this session.
- **Determinism.** No test was added. The existing test uses the `setSnapshotProbeForTest` seam
  (`include/TempoMap.h:383`, called at `:341`) to count copy attempts, and `testsupport::Latch` to hold
  the writer inside `edit()`. Its 30 s `wait_for` is a deadlock guard only; the verdict comes from
  `attempts == 1` (`TempoMapTest.cpp:598-611`).
- **At the cause and complete.** No change was made. Siblings checked: the second hand-off
  (`withRealtimeMap` / `publishRealtime`, `include/TempoMap.h:355-396`) is the same pinned double buffer and
  has no unsynchronised read. The audio-thread callers (`src/core/Song.cpp:1545`, `src/core/Track.cpp:1591`)
  use only that path. The other `tempoMap().map()` readers are control-thread or GUI code (see Evidence).
  The same seqlock pattern still exists in `include/ModulationLayer.h`; it is listed under Other findings.
- **No collateral damage.** No product, data-format or test file changed. The commit adds only this
  report, so project loading is untouched.
- **ALREADY-FIXED evidence.** `include/TempoMap.h:339-347` (`snapshot()` copies `m_snapshots[published]`
  under a `seq_cst` reader count and never reads `m_map`). `include/TempoMap.h:309-319` (the writer fills only
  the buffer that is not published, after readers drain). Fixing commit `540c43a686` is an ancestor of HEAD
  (EXIT=0).
- **Gates: BLOCKED by the environment.** `feature_check.py` → EXIT=1 (`gates-1.log`). The script stopped
  before its table because bunny-guard refused its own `git -C …/gate-baselines/tree checkout -q --detach
  23cd3568d9…` ("is not allowed in a Bunny lane"; `CalledProcessError … exit status 97`). That tree is already
  at that commit (`git rev-parse HEAD` there → `23cd3568d9a36b46186ada831ed4f536e29749f2`), so the refused
  checkout would have been a no-op. I did not work around it, per the brief. `submit_check.py` reports
  `FAIL gates` for the same reason (`submit-1.log`). This branch adds only a Markdown report, so no gate
  input in product code changed.

Delegation: Haiku built `zene TempoMapTest` (EXIT=0) and ran `ctest -R TempoMap` (EXIT=8: siblings Not Run,
not built). I re-ran the exact `^TempoMapTest$` myself (one short command) and wrote the
diagnosis, report and manifest. No Sonnet or DeepSeek task was started: there was no fix or test to write.
