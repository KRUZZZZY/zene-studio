FIXED

# Cluster 4929-port: Playlist reports success when follow plans fail to arm

Verdict: REAL on this branch, FIXED by porting cluster 4929 (`9decd7ca88` +
`17a37b3193`, neither an ancestor of this branch: `git merge-base --is-ancestor`
checked, both NO). `session.set_playlist` wrote each scene's chain, then armed
every plan through `session.scene_follow_set` and discarded each refusal, so a
full scheduler command queue produced a success reply for a playlist whose steps
the engine never received.

## Evidence for REAL (this branch, before the fix)

- `src/core/ControlCommandsSessionPerform.cpp:105-116` (HEAD before fix):
  `armScenes()` called `invoke("session.scene_follow_set", ...)` once per scene
  and discarded the `ControlResult`.
- `src/core/ControlCommandsSessionSceneFollow.cpp:113-118`: that command refuses
  with `Refused`, "the session command queue is full: the plan was dropped", when
  `SessionScheduler::requestSceneFollowPlan` cannot enqueue.
- `include/SessionScheduler.h:225`: `CommandQueueCapacity = 256`;
  `src/core/SessionScheduler.cpp:266-276`: `enqueue()` drops a push when the
  bounded queue is full and counts it in `m_dropped`.
- `src/core/ControlCommandsSessionPerform.cpp:186` (before fix): `arm();` was the
  last statement before `return ControlResult::success(...)` — the outcome had
  nowhere to go, so the reply was unconditional.
- The command's own contract is "The chains are the scenes' own
  (session.set_scene follow_actions), armed at once"
  (`src/core/ControlCommandsSessionPerform.cpp:336-338`), and the cell-level twin
  already reports the same refusal
  (`src/core/ControlCommandsSessionFollow.cpp:431-437`); `session.launch_group`
  in the same file also reports its per-cell refusals. The scene twin silently
  dropped what they report.

## Fix (`src/core/ControlCommandsSessionPerform.cpp`)

Ported from cluster 4929, adapted only to keep this branch's later negative-`bars`
validation (cluster 2981) in the same position:

1. `armScenes()` now returns how many plans the scheduler refused.
2. `playlistFitsQueue()` counts the room first: one queue entry per scene's plan
   (arming and disarming alike), and the model thread is the queue's only
   producer, so room seen there is room for every plan. When short, `setPlaylist`
   returns `Refused` BEFORE the `<session>` block is written — nothing written,
   no undo step, nothing dropped. `Refused` is the kind every other queue-full
   refusal of this group uses (`release`/`jump`, `session.follow_set`,
   `session.scene_follow_set`).
3. The arming result is checked afterwards via `armRefusal()`: a plan the engine
   did not take is never reported as armed. With the room counted in (2) that
   branch is out of reach today; it exists so the defect cannot come back through
   a future producer, and its message says the chains are written and
   `control.undo` takes them off.

Scene validation was extracted to `playlistScenes()` (same messages, same order)
to keep `setPlaylist` under the complexity target, as in the original port.

Not changed: the command description, args schema, undo step, the scheduler, and
no new control command. Nothing runs on the audio thread (two model-thread reads:
`commandQueueSpace()` and per-scene `ControlResult::ok`); no allocation, lock,
wait or logging added anywhere.

## Regression tests (`tests/src/core/SessionPerformTest.cpp`)

- `aPlaylistTheQueueCannotTakeIsRefused`: fills the bounded queue
  (`fillCommandQueue`), calls `session.set_playlist` with two scenes, asserts
  `Refused`, a message naming `2 queue entries`, no chain written to either
  scene, no undo step (`control.undo_depth`) and no command dropped. The fixture
  first clears the chains `aNegativePlaylistLengthIsRefused` leaves on scenes
  0 and 1 (that test postdates the original 4929 base, which had no such
  predecessor), so the "nothing written" asserts read on empty chains.
- `aPlaylistNeedsOneQueueEntryPerScene`: with exactly two free entries a
  two-scene playlist lands and uses both; one entry short refuses it (arming and
  clearing alike) with existing chains kept; one `control.undo` then takes the
  landed chains back off.

The queue is filled and drained by direct scheduler calls at a fixed injected
clock (`clockAt(0)`); no wall-clock timing, sleeps or races. The test binary
drives periods by hand; `Engine::init(true)` starts the dummy device thread, but
every queue-space assert is taken while no period runs between fill and call,
and the drain helper asserts the queue returns to full capacity — the same idiom
as `SessionPlaybackRenderTest` and `SessionAudioRecordTest` on this branch.

## Evidence table (commands and EXIT codes, logs in the run log folder)

| Check | Exact command | Exit / result |
| --- | --- | --- |
| Build (fix + tests) | `cmake --build build --target SessionPerformTest -j4 > logs/build-1.log 2>&1` | `EXIT=0` |
| Build `zene` (header-affecting? none — product `.cpp` only) | `cmake --build build --target zene -j4 > logs/build-zene-1.log 2>&1` | `EXIT=0` |
| First GREEN run | `ctest -R SessionPerformTest --output-on-failure > logs/test-green-1.log 2>&1` (from `build/tests`) | `EXIT=8` — two new tests failed at the empty-chain asserts because `aNegativePlaylistLengthIsRefused` leaves chains on scenes 0/1; fixture clear added (test-only) |
| Rebuild after fixture fix | `cmake --build build --target SessionPerformTest -j4 > logs/build-2.log 2>&1` | `BUILD_EXIT=0` |
| GREEN | `ctest -R SessionPerformTest --output-on-failure > logs/test-green-2.log 2>&1` | `EXIT=0`, 1/1 target passed (19 test cases) |
| 4b reverse | `git diff -- src/core/ControlCommandsSessionPerform.cpp > logs/fix.patch && git apply -R logs/fix.patch` | `DIFF_EXIT=0`, `APPLY_REVERSE_EXIT=0` |
| 4b rebuild (no fix) | `cmake --build build --target SessionPerformTest -j4 > logs/build-red.log 2>&1` | `BUILD_EXIT=0` |
| 4b RED | `ctest -R SessionPerformTest --output-on-failure > logs/test-red.log 2>&1` | `EXIT=8` — `aPlaylistTheQueueCannotTakeIsRefused` at `SessionPerformTest.cpp:237` (expected `Refused`, got success) and `aPlaylistNeedsOneQueueEntryPerScene` at `:264`, exactly the finding |
| 4b re-apply | `git apply logs/fix.patch` | `APPLY_EXIT=0` |
| 4b rebuild + GREEN | `cmake --build build --target SessionPerformTest zene -j4 > logs/build-green2.log 2>&1`; `ctest -R SessionPerformTest --output-on-failure > logs/test-green3.log 2>&1` | `BUILD_EXIT=0`; `EXIT=0`, 100% tests passed |
| Related family | `cmake --build build --target SessionFollowTest SessionSceneFollowTest SessionSchedulerTest SessionPlaybackTest SessionPlaybackRenderTest SessionAudioRecordTest SessionTransitionsTest ControlSessionRecordLandTest SessionCommandArgsTest SessionPerformTest -j4 > logs/build-family.log 2>&1`; `ctest -R "SessionFollowTest\|SessionSceneFollowTest\|SessionSchedulerTest\|SessionPlaybackTest\|SessionPlaybackRenderTest\|SessionAudioRecordTest\|SessionTransitionsTest\|ControlSessionRecordLandTest\|SessionCommandArgsTest" --output-on-failure > logs/test-family2.log 2>&1` | `BUILD_FAMILY_EXIT=0`; `EXIT=0`, **9/9 passed** |
| Broad `ctest -R Session` | same filter, all 43 targets | `EXIT=8` — 36 "Not Run" (binaries not built in this tree; the guard refuses a full build) plus `ControlSessionTransitions` failing on pre-existing missing-instrument causes (`tripleoscillator ... could not be created`); none is `SessionPerformTest`, which passed in the same run. The 9 built family targets above are the honest cover |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` | `GATE_EXIT=0`, **RESULT: PASS** — all eight rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/4929-port.r2/logs/`.

## Files changed

- `src/core/ControlCommandsSessionPerform.cpp` — the fix (above). Already
  registered in `tests/fork-sources.txt:2009`; no new file, no registration
  change.
- `tests/src/core/SessionPerformTest.cpp` — the two regression tests, the
  `fillCommandQueue`/`drainCommandQueue`/`undoDepth` helpers. Already registered
  (`tests/CMakeLists.txt:1222`); no new file.
- `docs/qwen-fixes-2026-10/cluster-4929-port.md` — this report.

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it
(exit codes).**
`git apply -R logs/fix.patch` (product file only), rebuild `BUILD_EXIT=0`,
`ctest -R SessionPerformTest` -> `EXIT=8` with both new tests failing at the
`Refused` asserts (the finding's exact symptom: success reported). Re-applied,
rebuild `BUILD_EXIT=0`, `EXIT=0`. See the evidence table.

**The test is deterministic: no wall-clock timing, sleeps or races.**
The clock is injected (`clockAt(0)`, `ticksPerBar` 192). The queue is filled and
drained by direct `SessionScheduler` calls on the test thread; no period runs
between fill and the asserted call, and `drainCommandQueue` asserts the queue
returns to `CommandQueueCapacity`. No sleeps, timers or concurrent producers
touch the space asserts (same idiom as `SessionPlaybackRenderTest`).

**The fix is at the cause and complete: every caller and sibling checked.**
Callers of `armScenes`: only `setPlaylist` (direct, checked) and the undo/redo
`arm` closure recorded by `recordSessionEdit` (re-arms from whatever model
undo/redo restores; a refusal there cannot be reported, as before — its contract
is best-effort re-arm, and the pre-check plus the direct check cover the
reported path). Siblings in the same file: `release`/`jump` already report
queue-full as `Refused`; `launchGroup` already reports per-cell refusals;
`captureScene`/`setlist` queue nothing. The scene twin
`session.scene_follow_set` and cell twin `session.follow_set` already refuse
with the same kind and message shape. No other caller discards a follow-plan
result: `SessionScheduler::applyCommand` counts a refused cell plan in
`m_dropped` (`src/core/SessionScheduler.cpp:366-369`) and `applySceneCommand`
does the same for scene plans (`src/core/SessionSceneFollow.cpp:172`).

**No collateral damage.**
No saved-data or format change; the refusal happens only when the bounded queue
provably cannot take one entry per named scene — a playlist that fits arms
exactly as before (asserted: two free entries, two scenes, lands, uses both).
Old projects load unchanged (chains are model data, untouched by this change).

**Realtime, undo and commands.**
Nothing new on the audio thread: `commandQueueSpace()` is an atomic read on the
model thread; no allocation, lock, wait or logging added. Undo stays one honest
step (the refusal writes nothing and records nothing; a landed playlist is still
one `recordSessionEdit` step, asserted by the undo in
`aPlaylistNeedsOneQueueEntryPerScene`). No control command added or changed;
`tools/mcp-zene-control/zene_control/commands_snapshot.json` untouched, and the
command description is unchanged.

**Registration and gates.**
Both changed files were already registered (`tests/fork-sources.txt:2009`,
`tests/CMakeLists.txt:1222`); no new product file, so no `upstream-modifications`
entry is owed (the gate confirms: `fork-sources` PASS, `complexity` PASS —
"no new item in your files"). Full gate table above: RESULT PASS, `GATE_EXIT=0`.

**REAL verdict evidence.**
Cited above with file:line on this branch before the fix, plus the RED run
(`EXIT=8`) showing success reported where `Refused` was expected.

## Other findings

- The broad `ctest -R Session` run shows `ControlSessionTransitions` failing
  because the `tripleoscillator` instrument module is missing in this build
  environment, and 36 session targets "Not Run" because their binaries were not
  built in this tree. Pre-existing/environmental, unrelated to this change; not
  fixed here.
