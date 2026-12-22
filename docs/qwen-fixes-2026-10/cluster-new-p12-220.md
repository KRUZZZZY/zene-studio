FIXED

# Cluster new-p12-220 - "Track playback scans an unbounded comp vector"

new-p12-220: FIXED

## The finding

- where: `src/tracks/SampleTrack.cpp:~105` (`namedByComposite`, today `:124-131`)
- what: it walks every take-lane segment for each scheduled clip on the playback path, and the model has no
  segment-count limit, so a large comp makes callback work grow without a fixed bound
- when: play a track with many comp segments and several clips; each callback repeats the full scan per clip
- suggested fix: "publish a bounded or immutable per-lane composite lookup for playback"

## Decision: REAL

The claim is about WORK on the render callback, not about what the answer means. Two earlier clusters cleared
this same function of different claims - `cluster-new-p14-278` (the admission does not leak audio: the handle
gates itself) and `cluster-new-p15-196` (the read is excluded by the engine change lock). Neither bounded the
walk, and the walk is still there on this branch's base:

- `src/tracks/SampleTrack.cpp:124-131` - `namedByComposite()` ranged over `track.takeLanes().segments()` and
  stopped at the first segment naming the clip's lane.
- `src/tracks/SampleTrack.cpp:216` - it runs once per MUTED clip the pass schedules
  (`if( !st->isMuted() || namedByComposite( *this, *st ) )`), inside `flushScheduledClips`, from
  `SampleTrack::play()`.
- `src/core/AudioEngine.cpp:1226` takes `m_changeMutex` for the whole render period and `:1242` runs stage 0,
  which reaches `Song::processNextBuffer()` -> `track->play()`. So the walk runs on the audio thread once per
  muted clip per period.
- Nothing fixed bounds the segment count:
  - `include/TakeLane.h:169` `MaxCompositeSpansPerLane = 256` is a PER-LANE budget (authoring refusals in
    `src/core/TakeLane.cpp`), not a total.
  - the lane count is limited only by `INT_MAX` (`src/core/TakeLane.cpp:308-313` `canAddLanes`), so authoring
    can reach lanes x 256 segments.
  - a project load does not apply the budget at all: `src/core/TakeLanePersistence.cpp:191-192` keeps every
    valid segment (deliberate - `cluster-new-p14-332`), so a file's comp can be as large as the file.
- Measured this session, before the fix: one muted clip over a 2048-segment comp cost 2048 lookup steps in that
  pass (`test-2-red.log` / `test-5-red-reverted.log`:
  `COMP_LOOKUP_EVIDENCE segments=2048 last-lane probes=2048 bound=6` and
  `COMP_LOOKUP_PATH_EVIDENCE segments=2048 scheduled-clip probes=2048`).

The sibling question on the other track type was already bounded before this cluster: `InstrumentTrack::compPlays`
(`src/tracks/InstrumentTrack.cpp:950-959`) asks "which lane at this tick" through `TakeLaneModel::resolve()` ->
`segmentIndexAt()`, two binary searches (`src/core/TakeLaneLookup.cpp`). Only the track-wide "is this lane comped
at all" question still walked the vector.

## What changed

Seam commit `bfc9803db6` (no behaviour change): the question moved into the model, with the step count visible.

- `include/TakeLane.h:256-263` - `bool laneInComposite(int laneIndex, int* probes = nullptr) const`, documented as
  the question `SampleTrack::play()` asks of each muted take, `probes` being the test seam (the same pattern
  `segmentIndexAt(tick, probes)` already uses).
- `src/core/TakeLaneLookup.cpp:46-54` - the ordered walk moved here unchanged.
- `src/tracks/SampleTrack.cpp:120,124-131,146-155` and `include/SampleTrack.h:61-66` - `namedByComposite()` calls it
  and adds the steps to a process-wide relaxed counter (`compositeLaneLookupProbes()` /
  `resetCompositeLaneLookupProbes()`), so a test can see the cost of the real playback path.

Fix commit `6615267809`:

- `include/TakeLane.h:336-340` - new member `std::vector<int> m_lanesInComposite`: the distinct lane indices the
  composite names, ascending. Not serialised (no saved-data change).
- `src/core/TakeLaneLookup.cpp:65-71` - `reindexSegments()` also builds it (fill, sort, deduplicate).
- `src/core/TakeLaneLookup.cpp:46-54` - `laneInComposite()` is a `std::partition_point` binary search over it: no
  allocation, no lock, no log, reads only.
- `src/core/TakeLane.cpp:579` - `clear()` forgets it with the composite.

Why the index cannot be stale: every write to `m_segments` already ended with `reindexSegments()` under
`changeLockForEdit()` - `removeLane` (`src/core/TakeLane.cpp:341`), `selectSegment` (`:417`), `rebuild` (`:477`,
a `qScopeGuard` covering every return path), `loadSettings` (`src/core/TakeLanePersistence.cpp:163`). `clear()`
was the only writer that bypassed it and now clears the index itself, and `loadSettings()` calls `clear()` first.
`TakeLaneModel` holds a `std::atomic`, so it has no copy constructor or copy assignment to carry a stale index.
Readers: `SampleTrack::play()` is the only caller (`src/tracks/SampleTrack.cpp:127`). Writers take
`AudioEngine::requestChangesGuard()` (`changeLockForEdit`, `src/core/TakeLane.cpp`), the render period holds the
same `m_changeMutex` (`src/core/AudioEngine.cpp:1226`), so the index is never read stale or mid-rebuild. Local
TSan does not run on this box: that is design reasoning, not a TSan result.

Realtime: the render-side call is one binary search over an existing vector, plus a relaxed atomic add of its step
count. Nothing allocates, frees, locks, waits or logs. No limit was added, so nothing that worked before is
refused. No control command was added or changed (no `ControlCommands*` file touched), and undo is unaffected:
the index is derived state rebuilt inside the already-committed mutators, so a comp edit is still one journal step.

## Test matrix

| path | case | expected |
|---|---|---|
| normal | a comp names the take's lane -> the muted take is scheduled, `laneInComposite` true | `play()` true |
| failure | a lane the track never handed out, or a painted-over lane -> false, take not admitted | false |
| exhaustion | 32 lanes / 2048 segments (authoring budget is 256 per lane) -> steps <= ceil(log2(32))+1 | <= 6 steps |
| reconfiguration | paint-over, `removeLane`, `rebuild`, save -> `loadSettings`, `clear` -> lookup equals the ordered scan for every lane index | equal |
| audio thread | the bound is measured on `SampleTrack::play()` itself; the lookup is a read of a vector | <= 6 steps |
| platform | `std::partition_point` (C++11), no Qt API, no Qt-6-only call; the file builds as before for Qt 5 / MSVC | n/a |

## Regression tests (`tests/src/tracks/TakeLaneCompPlaybackTest.cpp`)

- `compositeLaneLookupStaysBounded` (`:953`) - 32 lanes over 2048 one-tick segments; the last lane is named only
  by the final segment, which is the ordered walk's worst case. Requires <= 6 steps (ceil(log2(32))+1) and the
  same bound for an absent lane. GREEN logs `segments=2048 last-lane probes=5 bound=6`; RED logs `probes=2048`.
- `playbackAnswersTheCompositeInBoundedSteps` (`:980`) - the path the finding names: a muted take on that last
  lane, `track.play(...)`; the counter must stay <= 6 while the take is still admitted. RED: 2048.
- `theCompositeLaneIndexFollowsPaintAndRemoval` (`:1002`) and `theCompositeLaneIndexFollowsRebuildLoadAndClear`
  (`:1026`) - behaviour preservation: after every kind of write, the lookup answers exactly as an ordered scan for
  every lane index from -1 to lanes+2. These pass before and after the fix; they exist so a stale index cannot ride
  along.
- Determinism: no sleeps and no wall-clock. The bound is counted by the product's `probes` seam, and the test file's
  `initTestCase` stops device processing, so no audio thread competes with the measurements.

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-220.r1/logs/`. `$L` is that folder; build commands
ran in the worktree, ctest and the binary in `build/tests`.

| step | command | EXIT | log |
|---|---|---|---|
| RED build (seam + tests) | `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` | 0 | `build-1-red.log` |
| RED | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` | 8 | `test-1-red.log` (shell `echo` printed 8), `test-2-red.log` (ctest's own code 8) |
| GREEN build | `cmake --build build --target zene TakeLaneCompPlaybackTest TakeLaneCompTest TakeLaneTest TakeLanesPanelTest InstrumentTrackRenderPathTest RecordToolsTest RecordToolsNoEngineTest MidiCompLaneGuiTest -j4` | 0 | `build-2-green.log` |
| GREEN family | `ctest -R '^(TakeLaneCompPlaybackTest\|TakeLaneCompTest\|TakeLaneTest\|TakeLanesPanelTest\|InstrumentTrackRenderPathTest\|RecordToolsTest\|RecordToolsNoEngineTest\|MidiCompLaneGuiTest)$' --output-on-failure` | 0 (8/8) | `test-3-green-family.log` |
| GREEN detail | `./TakeLaneCompPlaybackTest compositeLaneLookupStaysBounded playbackAnswersTheCompositeInBoundedSteps theCompositeLaneIndexFollowsPaintAndRemoval theCompositeLaneIndexFollowsRebuildLoadAndClear` | 0 (6 passed) | `test-4-green-detail.log` |
| 4b patch | `git diff -- include/TakeLane.h src/core/TakeLaneLookup.cpp src/core/TakeLane.cpp > $L/fix.patch` | 0 (91 lines) | `fix.patch` |
| 4b revert | `git apply -R $L/fix.patch` | 0 | - |
| 4b build | `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` | 0 | `build-3-red-reverted.log` |
| 4b RED | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` | 8 | `test-5-red-reverted.log` |
| 4b re-apply | `git apply $L/fix.patch` | 0 | - |
| 4b build | `cmake --build build --target zene TakeLaneCompPlaybackTest -j4` | 0 | `build-4-green-reapplied.log` |
| 4b GREEN | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` | 0 | `test-6-green-reapplied.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` |

RED output with the fix reverted (`test-5-red-reverted.log`):

```
COMP_LOOKUP_EVIDENCE segments=2048 last-lane probes=2048 bound=6
FAIL!  : TakeLaneCompPlaybackTest::compositeLaneLookupStaysBounded() 'probes <= bound' returned FALSE. (naming the last lane cost 2048 lookup steps over 2048 segments, bound 6)
COMP_LOOKUP_PATH_EVIDENCE segments=2048 scheduled-clip probes=2048
FAIL!  : TakeLaneCompPlaybackTest::playbackAnswersTheCompositeInBoundedSteps() 'probes <= 6' returned FALSE. (scheduling one clip cost 2048 lookup steps over 2048 segments, bound 6)
Totals: 25 passed, 2 failed, 0 skipped, 0 blacklisted, 978ms
```

GREEN output (`test-4-green-detail.log`):

```
COMP_LOOKUP_EVIDENCE segments=2048 last-lane probes=5 bound=6
PASS   : TakeLaneCompPlaybackTest::compositeLaneLookupStaysBounded()
COMP_LOOKUP_PATH_EVIDENCE segments=2048 scheduled-clip probes=5
PASS   : TakeLaneCompPlaybackTest::playbackAnswersTheCompositeInBoundedSteps()
Totals: 6 passed, 0 failed, 0 skipped, 0 blacklisted, 652ms
```

## Gates

`python3 .../feature_check.py <worktree>` (`gate-1.log`) - **EXIT 0**:

```
feature-check kads-new-p12-220 (base 8e48d6bd3, 6 changed files; logs in .../build/feature-check)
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

Every changed file was already registered (`tests/fork-sources.txt`: `include/TakeLane.h`,
`src/core/TakeLaneLookup.cpp`; the inherited ones through `tests/upstream-modifications.txt`), so no list edit was
needed and the registration gate agrees.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED
  `test-5-red-reverted.log` EXIT **8** (2 failed: 2048 steps, bound 6), GREEN `test-6-green-reapplied.log` EXIT
  **0**, and the same pair earlier as `test-2-red.log` (EXIT 8) / `test-3-green-family.log` (EXIT 0, 8/8). The
  revert and re-apply of `logs/fix.patch` are both EXIT 0 and listed above. The reverted hunks are exactly the fix
  (`include/TakeLane.h`, `src/core/TakeLaneLookup.cpp`, `src/core/TakeLane.cpp`); the seam stays, so the test
  compiles in both states and fails on its own assertion, not on a build error.
- **Deterministic.** No sleep, no wall-clock, no timing decision: the test builds a fixed composite, calls the
  product and asserts a step count reported through `TakeLaneModel::laneInComposite(lane, &probes)` (the same
  pattern as `segmentIndexAt(tick, probes)`), and reads the playback path's count through
  `SampleTrack::compositeLaneLookupProbes()` after one `track.play(...)` call with device processing stopped.
- **Cause and complete.** The cause is the walk in `namedByComposite`; it now asks the model, which answers from
  `m_lanesInComposite` built by the one function every `m_segments` writer already ends with. Callers checked:
  `namedByComposite` has exactly one caller (`src/tracks/SampleTrack.cpp:216`). Siblings checked: the same
  "is/which lane is comped" question on `InstrumentTrack` already goes through the bounded `resolve()`
  (`src/tracks/InstrumentTrack.cpp:950-959`), `ClipPreFades`/`ClipAudioLoop` only test `segments().empty()` (O(1)),
  and the comp commands (`src/core/ControlCommandsComp*.cpp`) run on the control thread. The one other scan of the
  composite on the audio thread is a different function (`SamplePlayHandle::snapshotComp`) and is listed under
  Other findings rather than changed here.
- **No collateral damage.** No saved-data shape changed: `saveSettings`/`loadSettings` are untouched and
  `m_lanesInComposite` is not serialised, so old projects load and sound as before (the save/load round-trip test
  passes). No new limit or check was added, so no caller is refused that was accepted before. Behaviour outside the
  bug is unchanged: the answer is compared with the ordered scan after every kind of edit and after a reload.
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is FIXED, and the two earlier verdicts on this same
  function (`cluster-new-p14-278`, `cluster-new-p15-196`) answered different claims; the walk they did not measure
  was still present at this branch's base and is measured RED above.

## Other findings

- `SamplePlayHandle::snapshotComp` (`src/core/SamplePlayHandle.cpp:614-645`) and the refill in `applyComp`
  (`:650`) still walk `comp.segments()` on the audio thread - once per handle construction, and again whenever the
  fixed window (`MaxCompositeSpansPerLane` runs) is exhausted. It is a different lookup (the spans of ONE lane, not
  membership) and bounding it needs a per-lane span index or a per-lane segment start, i.e. a change to the comp
  gate's snapshot shape. Out of this unit's scope; worth its own cluster.
- Not touched, noticed while reading: `ControlCompSupport.cpp` rebuilds per-lane summaries by walking the composite,
  but it is a control-thread result builder, not a render path.
