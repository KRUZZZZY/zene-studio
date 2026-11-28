FIXED

# Cluster new-p8-235: composite lookup has unbounded work on playback paths

new-p8-235: FIXED

## Decision: REAL

- `TakeLaneModel::resolve()` (was `src/core/TakeLane.cpp:523-534` on this branch's base) scanned `m_segments` from
  the front on every call.
- It runs on the audio thread. `InstrumentTrack::play` calls `compPlays()` once per clip per period and once per
  note that starts (`src/tracks/InstrumentTrack.cpp:1040-1041` and `:1081-1082`), and `compPlays()` calls
  `comp.resolve()` (`src/tracks/InstrumentTrack.cpp:908`).
- The segment count has no bound. The per-lane budget `MaxCompositeSpansPerLane = 256` (`include/TakeLane.h:169`)
  applies per lane only. The lane count is limited only by `INT_MAX` (`TakeLaneModel::canAddLanes`,
  `src/core/TakeLane.cpp:307-312`). `loadSettings()` does not apply the budget at all: it pushes every valid
  segment, then sorts and merges (`src/core/TakeLanePersistence.cpp:146-193`).
- So per-note lookup cost on the render thread grew linearly with the composite, as the finding says.

## Fix (at the cause, bounded and allocation-free on the audio thread)

- `src/core/TakeLaneLookup.cpp:27-39` (new file): `TakeLaneModel::segmentIndexAt(tick, probes)` is now two
  `std::partition_point` binary searches.
  - The first search finds `starts`, the prefix of segments that begin at or before the tick. `m_segments` is
    always sorted by `beginTick` (`segmentBefore`, `src/core/TakeLane.cpp:73-76`).
  - The second search runs over `m_coverEnd`, the running maximum of `endTick`. It finds the first segment whose
    own end passes the tick.
  - The answer is that index if it lies inside `starts`, otherwise -1.
- The answer is exactly the old scan's answer: the first segment, in vector order, with `begin <= tick < end`.
  That holds even for a loaded composite with overlapping segments, where `endTick` alone is not monotone. That is
  why the index is a running maximum and not a plain binary search on `beginTick`. Old projects resolve exactly
  as before, and no saved data changes.
- `include/TakeLane.h:250-254` declares `segmentIndexAt`, `:317-318` declares `reindexSegments()`, and `:323-325`
  adds `m_coverEnd`.
- `src/core/TakeLaneLookup.cpp:41-50`: `reindexSegments()` rebuilds `m_coverEnd`. It runs on the main thread,
  under the `changeLockForEdit()` RequestChangesGuard that every writer already holds. Every writer of
  `m_segments` ends with it:
  - `removeLane` `src/core/TakeLane.cpp:341`
  - `selectSegment` `:417`
  - `rebuild` `:477`: a `qScopeGuard` covers every return path, including the restore of `original` and the
    private `fillGaps` it calls. `qScopeGuard` is Qt 5.12+, so Qt 5 and Qt 6 both build it.
  - `clear` `:578`
  - `loadSettings` `src/core/TakeLanePersistence.cpp:163`
  - `canRebuild` only rebuilds a local preview, and that preview's `rebuild()` reindexes it.
  - `TakeLaneModel` has no copy constructor or copy assignment, because it holds a `std::atomic`, so no copy can
    carry a stale index.
- `resolve()` (`src/core/TakeLane.cpp:528-536`) answers through `segmentIndexAt`. `resolveSource()` and `takeAt()`
  call `resolve()`, so every caller gets the bounded lookup.
- Realtime: the audio-thread path is two binary searches over existing vectors. Nothing allocates, frees, locks
  or logs there.
- Thread safety: `m_coverEnd` is written only where `m_segments` is written, under the same change lock that pauses
  rendering, so it follows the same reader/writer contract as `m_segments`. Local TSan does not run on this box;
  this is design reasoning, not a TSan result.
- No limit was added, so nothing that worked before is refused.

## Regression tests (`tests/src/core/TakeLaneCompTest.cpp`)

- `compositeLookupStaysLogarithmic` (`:282`) builds 512 alternating segments, which is the full 256-per-lane
  budget on two lanes. Every tick must resolve within `2 * (bit_width(512) + 1) = 22` lookup steps, counted through
  the `probes` seam. There is no timing.
  - With the old linear scan it fails: `tick 225 took 23 steps, bound 22`.
- `compositeLookupMatchesTheOrderedScan` (`:319`) checks behaviour preservation. After every composite edit, every
  tick must answer exactly as the old ordered scan does. The edits are:
  - 4 overlapping `selectSegment` calls with slips
  - `rebuild(0,500)` and `rebuild()`
  - `canRebuild`
  - `removeLane`
  - a `loadSettings` of OVERLAPPING segments, such as lane0 [0,100) and lane1 [10,20), where tick 50 must still
    answer lane 0
  - `clear`
  - The run with the fix in place passes it.

Commit `e26c1e2dfc` holds the test seam and the tests, with `resolve()`'s linear scan moved unchanged into
`segmentIndexAt`. The fix commit holds the bounded lookup.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-235.r2/logs/`)

| Step | Command | EXIT |
|---|---|---|
| RED (seam, linear scan) | `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED | `cd build/tests && ctest -R '^TakeLaneCompTest$' --output-on-failure > logs/test-1.log 2>&1` | 8 (`compositeLookupStaysLogarithmic`: `tick 225 took 23 steps, bound 22`; 17 passed, 1 failed) |
| GREEN | `cmake --build build --target zene TakeLaneCompTest TakeLaneTest TakeLaneCompPlaybackTest -j4 > logs/build-2.log 2>&1` | 0 |
| GREEN | `ctest -R 'TakeLane' --output-on-failure > logs/test-2.log 2>&1` | 8, only because `TakeLanesPanelTest` was not built yet (Not Run). `TakeLaneCompTest`, `TakeLaneTest` and `TakeLaneCompPlaybackTest` passed. |
| 4b revert | `git diff -- include/TakeLane.h src/core/TakeLane.cpp src/core/TakeLaneLookup.cpp src/core/TakeLanePersistence.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b revert | `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-3.log 2>&1` | 0 |
| 4b RED | `ctest -R '^TakeLaneCompTest$' --output-on-failure > logs/test-3.log 2>&1` | 8 (`FAIL! : TakeLaneCompTest::compositeLookupStaysLogarithmic() 'probes <= bound' returned FALSE. (tick 225 took 23 steps, bound 22)`) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b re-apply | `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-4.log 2>&1` | 0 |
| 4b GREEN | `ctest -R '^TakeLaneCompTest$' --output-on-failure > logs/test-4.log 2>&1` | 0 (1/1 passed) |
| Full build | `cmake --build build -j4 > logs/build-5.log 2>&1` | 97: refused by the build guard ("build a named target"), so there was no compile |
| Includers of `TakeLane.h` | `cmake --build build --target zene TakeLanesPanelTest RecordToolsTest RecordToolsNoEngineTest InstrumentTrackRenderPathTest MidiCompLaneGuiTest TakeLaneTest TakeLaneCompPlaybackTest TakeLaneCompTest -j4 > logs/build-6.log 2>&1` | 0 |
| Family run | `ctest -R '^(TakeLanesPanelTest\|RecordToolsTest\|RecordToolsNoEngineTest\|InstrumentTrackRenderPathTest\|MidiCompLaneGuiTest\|TakeLaneTest\|TakeLaneCompPlaybackTest\|TakeLaneCompTest)$' --output-on-failure > logs/test-6.log 2>&1` | 8: 7 of 8 passed. The one failure is `RecordToolsTest::theRemainingRecordTime` ("cannot measure the volume holding '/home/kruzzzzy/Documents/Zene Studio'"), which is environmental; see Other findings. |

## Gates

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1`
  gave **EXIT=1**. The script never reached its checks. The environment's guard refused its own baseline step:
  `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`.
  I did not work around the guard. I ran the gates it wraps (`feature_check.py:23-30`) directly in the worktree:

| Gate | Command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` (after adding `src/core/TakeLaneLookup.cpp` to `tests/all-sources.txt`, which is the recipe's own output) | 0 (`logs/gate-fork-sources-2.log`) |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 (`logs/gate-all-sources-2.log`: "REPRODUCES") |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 ("0 errors.") |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| file-length | `bash tests/file-length-gate.sh --check` | 0 (no `REGRESSION:` lines) |
| complexity | `bash tests/complexity-gate.sh --check` | 2: `lizard is not installed`. **Not measured.** I did not install packages on the shared machine. |

The DeepSeek worker ran the first fork-sources and all-sources runs and the last six rows of this table. Its
sandbox could not write the log folder, which is read-only for it, so it logged to its own run-scoped delegate
folder. The fork-sources and all-sources reruns after the fix were mine, logged as above.

Hand-counted CCN for the new and changed functions (lizard counts lambdas as their own functions):

- `segmentIndexAt`: 3 (base 1, the `if`, and the `?:`)
- `reindexSegments`: 2
- each partition lambda: 1
- `resolve`: 2
- `rebuild`: unchanged; the guard lambda is a separate function with CCN 1
- `removeLane`, `selectSegment`, `clear` and `loadSettings`: unchanged, since only straight-line calls were added

All are at most 10.

## Registration

- `src/core/TakeLaneLookup.cpp` is a fork-NEW file. It is registered in `tests/fork-sources.txt`,
  `tests/all-sources.txt` and `src/core/CMakeLists.txt`.
- The other files changed are fork-NEW already: `src/core/TakeLane.cpp`, `src/core/TakeLanePersistence.cpp`,
  `include/TakeLane.h` and the test. The no-upstream-regression gate passes.
- No control command was added. Undo is unaffected: `m_coverEnd` is derived state rebuilt by `loadSettings` on a
  journal restore, and it is not serialized.

## Self-check

- Verdict backed by evidence: REAL. See the file:line citations above.
- Test fails without the fix and passes with it: `test-3.log` EXIT=8, `test-4.log` EXIT=0.
- The test is deterministic: it counts lookup steps through the `probes` seam, with no clock, sleep or thread.
- Every caller and sibling was checked:
  - `resolve` → `resolveSource`/`takeAt` → `ControlCompSupport.cpp:189`
  - `InstrumentTrack::compPlays`
  - every `m_segments` writer, listed above
  - `snapshotComp` reads `segments()` directly (unchanged)
- Old data loads exactly as before: there is no data change, and an overlapping loaded composite resolves
  identically (tested).
- Audio thread: nothing new allocates, frees, locks or logs on it.
- Gates: the gate driver is BLOCKED by the guard, as shown above. Every wrapped gate it can run passes. The
  complexity gate is not measured because lizard is missing; the hand count is above.
- `git status` is clean after the commit.
- ALREADY-FIXED or FALSE-POSITIVE evidence: not applicable, because the verdict is REAL/FIXED.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-235
  > logs/submit-1.log 2>&1` gave **EXIT=1**.
  - Passing items: commits on the branch, working tree clean, report present, and tests added or changed.
  - The only FAIL is `gates (feature_check.py)`.

## BLOCKED step: the gate driver

`feature_check.py` cannot run in this lane. The environment's guard refuses the driver's own baseline step
(`feature_check.py:60`), as recorded in `logs/gates-2.log`:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12).
subprocess.CalledProcessError: ... returned non-zero exit status 97.
```

The checkout runs outside this worktree, in a shared cache, so I did not work around the guard. What is missing is
permission for that baseline checkout (or a pre-populated baseline tree) in the lane. The gates the driver wraps
were run directly; the table above shows every one passing except complexity, which is unmeasured because
`lizard` is not installed. The fix itself is verified by the red/green runs.

Delegation:
- Sonnet #1 wrote the seam, the new file, the registrations and both test slots, built them and ran the RED test.
- Sonnet #2 implemented the `m_coverEnd` index and `reindexSegments` calls I designed, and ran the GREEN build and
  test.
- Haiku #1 ran the 4b revert/red/re-apply/green sequence and the attempted full build.
- Haiku #2 built the `TakeLane.h` includer test targets, ran the family, and tried the gate driver (guard-refused).
- DeepSeek ran the eight wrapped gate scripts.
- I diagnosed the bug, designed the fix and tests, reviewed every diff, made the `all-sources.txt` one-line
  registration, and wrote the commits and the report.

## Other findings

- `RecordToolsTest::theRemainingRecordTime` fails on this machine because
  `/home/kruzzzzy/Documents/Zene Studio` does not exist. It is environmental and unrelated to this change. It is
  already recorded in `docs/qwen-fixes-2026-10/cluster-new-p17-140.md:58` and `cluster-new-p12-223.md:179`.
- The broad `ctest -R 'TakeLane|Comp|InstrumentTrack|RecordTools'` run (`logs/test-5.log`) also matched
  `NoteCanvasComplexityGate`, `MmpzGitToolsComplexity` and `NoFfmpegVideoClipsCompileCheck`
  (`VideoClipsTest.moc: No such file or directory`). All three fail for reasons unrelated to take lanes. Not
  investigated.
- `SamplePlayHandle::snapshotComp` (`src/core/SamplePlayHandle.cpp:375`) still walks every segment once per handle
  construction. That is O(n) per handle, not per period, and its output is capped at 256 spans. Out of scope here.
