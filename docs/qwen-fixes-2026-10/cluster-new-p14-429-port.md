FIXED

# cluster new-p14-429-port — MIDI events can be processed a period late with a stale offset

## Round 3 (this round): the reviewer's carry-over counterexample, and the single-boundary form

Round 2's two-boundary design (`m_lateFrom`/`m_freshFrom`/`m_pushFloor`) was sent back: after a
recovery cut left a positive-offset event queued (the emitted cap carried it over), an event
enqueued during the next period was retimed to frame 0 but appended *after* the carried-over event
(`CarlaMidiHandoff.h:172` forbade it to sort ahead), so Carla received decreasing times. The
reviewer's deterministic four-slot carry-over test failed round 2's code with
"events reached the plug-in out of time order".

This round replaces the two-boundary machinery with the single-boundary form proven in `111f96c98d`
and integrated with the insertion sort in `95fe0491f9` (both already in this repository's object
store; `95fe0491f9`'s header diff is the reference):

- `m_periodStart = m_queue.enqueued()` sampled **after** the process callback returns. At the next
  drain, every popped event below `m_periodStart - consumedAtOpen` is retimed to frame 0 — cap
  carry-over *and* open-period pushes alike. Both missed their own period's drain, so both offsets
  name rendered buffers; retiming both to 0 keeps the staged times non-decreasing by construction
  (the late events lead in push order, fresh events sort after them).
- `m_orderFloor` / `m_floorTime` cut placement is unchanged from new-p14-428: a cut stages after
  everything staged so far, at the latest staged time, and later events never move ahead of it.
- `cutStaysBetweenEventsQueuedAroundTheRefusal` period-3 expectations change from
  H@20/cut@20/I,J@20 to H@0/cut@0/I@1/J@2: H was carried over by the emitted cap, so frame 20 is a
  stale offset for a missed event; the old pin encoded it. The test comment says so.
- Two new deterministic Capacity-4 regressions cover the reviewer's sequence:
  `carriedOverEventAndLateEventKeepTimeOrder` (cut pending → H carried over → late event enqueued
  inside the callback → period 3 asserts H@0, late@0, fresh@6 with non-decreasing times) and
  `carriedOverEventCutAndLateEventKeepTimeOrder` (second channel's cut pending → H@0, cut@0,
  late@0 in that order). `lateMidiEventLandsAtTheStartOfThePeriodItReaches` is retained unchanged.

RED on round-2 HEAD (`test-1-red.log`, exit 8 — both new slots fail: "events reached the plug-in
out of time order", H at frame 20), GREEN with this round's header (`test-2-green.log`, exit 0).

## Verdict: REAL (port of the accepted cluster new-p14-429 fix, which is not on this branch)

- `git merge-base --is-ancestor 111f96c98d HEAD` exits 1 on this branch: the accepted fix for this
  finding (commit `111f96c98d`, "fix(carla): retime MIDI that misses its period's drain to the next
  period's first frame") landed on another train (050/m0-train-*) and never reached this branch.
  This unit ports it onto the current tree, integrated with cluster new-p14-428's ordering fix in
  the same header (the `95fe0491f9` form).
- Before the fix, `plugins/CarlaBase/CarlaMidiHandoff.h:117` staged every drained event at
  `native.time = queued.offset` unconditionally, and `processPeriod()` drained the queue and only
  then called the plug-in. An event pushed while the period was open (after `drainMidi()` returned)
  stayed queued for the next period and arrived a period late at a frame of a buffer that was
  already rendered. Producer: `CarlaInstrument::handleMidiEvent()` (`plugins/CarlaBase/Carla.cpp:568-575`),
  which forwards the caller's period-relative offset unchanged. Consumer:
  `CarlaInstrument::playImpl()` (`Carla.cpp:554-565`), the only caller of `processPeriod()`.
- The intended contract is that an offset is a frame of the period being rendered. The sibling
  adapter states it verbatim: `plugins/ClapInstrument/ClapInstrument.h:63-67` ("the sample offset LMMS
  already computed, so a note at frame N affects exactly frame N").

## Fix (one product file)

`plugins/CarlaBase/CarlaMidiHandoff.h` — single period boundary in the queue's own position space
(render thread only, two `uint64_t` loads and integer arithmetic per period):

- `m_periodStart` (`:209`): first queue position of the period whose drain has not run yet.
  `processPeriod()` computes `lateCount = m_periodStart - consumed()` at drain open (`:97-100`) and
  samples `m_periodStart = enqueued()` after `process()` returns (`:118`), so every push made while
  the period was open — and every event the emitted cap carries over — is below the boundary in the
  next drain and retimed to frame 0 by `stageMidiEvent(..., late)` (`:139`).
- `stageInTimeOrder()` (`:150`) is the plain 428 insertion sort against `m_orderFloor`, with
  `m_floorTime` raising earlier offsets to the latest cut's time. Late events stage at 0 and lead
  the list in push order; the sort never has to move one behind a fresh event.
- `stageCut()` (`:171`) is unchanged from 428: the cut stages after everything staged so far, at
  the latest staged time, and becomes the ordering floor. With the single boundary, a carried-over
  predecessor stages at 0, so the cut stages at 0 behind it (`H@0, cut@0, late@0`).
- No allocation, lock, I/O or log is added: the render path gains two atomic loads, a handful of
  integer compares, one bool per event and one scalar member. `MidiHandoffQueue` / `drainMidi`
  are untouched.

## Regression tests

In `tests/src/plugins/CarlaMidiHandoffOrderTest.cpp` (already registered; the sibling
`CarlaMidiHandoffTest.cpp` is at the 541-line cap, so per new-p14-428's precedent the slots live
here).

- `lateMidiEventLandsAtTheStartOfThePeriodItReaches` (`:130`, retained from round 2): a note-on
  queued before the drain keeps frame 7; a note-off pushed from inside the process callback arrives
  at frame 0 of the next period, not frame 9; a late controller (11) and a fresh controller queued
  after the period closed (5) arrive in push order at 0 then 5. Runs under
  `lmms::test::tlCountAllocations`, asserting zero allocations and zero frees.
- `carriedOverEventAndLateEventKeepTimeOrder` (`:189`) and
  `carriedOverEventCutAndLateEventKeepTimeOrder` (`:214`): the reviewer's four-slot sequences
  (pending cut, cap-carried-over H@20, late event enqueued inside the callback), asserting
  `verifyNonDecreasingTimes` and the exact orders above.
- `cutStaysBetweenEventsQueuedAroundTheRefusal` period 3 now pins H@0/cut@0/J@1/I@2 (see above).
- Deterministic throughout: one thread, injected offsets (1..25), the late producer injected from
  inside the process callback. No clock, sleep, thread or skip.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-429-port.r3/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---:|
| RED build (new slots + updated 428 pin, round-2 product) | `cmake --build build --target CarlaMidiHandoffOrderTest -- -j4` (worktree root) | `build-1-red.log` | 0 |
| RED | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` (`build/tests`) | `test-1-red.log` | 8 |
| GREEN build | `--target CarlaMidiHandoffOrderTest` | `build-2-green.log` | 0 |
| GREEN | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-2-green.log` | 0 |
| Family build (every header includer) | `--target zene carlabase CarlaMidiHandoffOrderTest CarlaMidiHandoffTest MidiHandoffQueueTest CarlaRenderBuffersTest VestigeMidiHandoffTest` | `build-3-family.log` | 0 |
| Family run | `ctest -R '^(CarlaMidiHandoffOrderTest\|CarlaMidiHandoffTest\|MidiHandoffQueueTest\|CarlaRenderBuffersTest\|VestigeMidiHandoffTest)$'` | `test-3-family.log` (5/5) | 0 |
| RtSafety | `ctest -R 'RtSafety' --output-on-failure` | `test-4-rtsafety.log` (2/2) | 0 |
| 4b revert | `git diff -- plugins/CarlaBase/CarlaMidiHandoff.h > logs/fix.patch && git apply -R logs/fix.patch` | `fix.patch` | 0, 0 |
| 4b red build | `--target CarlaMidiHandoffOrderTest` | `build-4-red4b.log` | 0 |
| 4b RED | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-5-red4b.log` | 8 |
| 4b reapply | `git apply logs/fix.patch` | | 0 |
| 4b green build | `--target zene CarlaMidiHandoffOrderTest` | `build-5-green4b.log` | 0 |
| 4b GREEN | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-6-green4b.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` (8/8 PASS) | 0 |

Round-2 commands and logs are in the r2 log folder and quoted in round 2 of this report's history
(commit `d4692c0701`); this round's red/green above supersede them.

Registration: no new file. `plugins/CarlaBase/CarlaMidiHandoff.h` and
`tests/src/plugins/CarlaMidiHandoffOrderTest.cpp` are already registered fork sources.

## Self-check

- **The regression tests FAIL without the fix and PASS with it.** Reverted (4b): `test-5-red4b.log`
  EXIT 8 — both carry-over slots ("out of time order", H at 20) and the updated 428 pin fail; the
  retained basic late-event slot still passes, as it did in round 2. Restored: `test-6-green4b.log`
  EXIT 0. Patch commands `git apply -R` / `git apply` both EXIT 0 (`fix.patch`).
- **The tests are deterministic.** One thread; offsets are literals; the missed-drain producer is
  injected from inside the process callback (`runPeriodWithLateEnqueue`), which is the exact window
  the finding describes. No clock, sleep, timer, thread or skip.
- **The fix is at the cause and complete.**
  - Producer unchanged (`Carla.cpp:573` still queues with the caller's offset); consumer unchanged
    (`Carla.cpp:554` is the only `processPeriod()` caller).
  - The 428 sibling inside the same function is integrated, not bypassed: insertion sort against
    `m_orderFloor`, `m_floorTime` raising, `stageCut` as ordering floor — all as in `95fe0491f9`.
  - The reviewer's carry-over sequence is covered in both shapes (with and without a second cut
    pending); the emitted-cap and queue-full paths are covered by
    `cutStaysBetweenEventsQueuedAroundTheRefusal`, `overflowCutReachesNativeProcessAfterAcceptedEvents`
    and `exhaustedStampUpdateNeverCutsBeforeAcceptedEvents` (family run, `test-3-family.log`).
  - Siblings outside the finding's file, checked in round 2 and deliberately unchanged: Vestige
    (`plugins/Vestige/Vestige.cpp:412-424`), ZynAddSubFx (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:387-408`)
    and RemotePlugin (`src/core/RemotePlugin.cpp:834-844`) forward `queued.offset` through their own
    `drainMidi` calls. `drainMidi` / `MidiHandoffQueue` are untouched, so their behaviour is
    byte-identical; `VestigeMidiHandoffTest` passes.
  - The concurrent-stress slot (producers guaranteed to enqueue inside open periods) passes with
    the fix (`test-3-family.log`).
- **No collateral damage.** No file format, project data, model, undo journal or control command
  changed; no limit or check was added, so no caller can be newly rejected. Events queued before
  their period's drain — the normal path — keep their offsets and the 428 sort exactly; only events
  that missed a drain change (open-period pushes and cap carry-overs), and they were already a
  period late at a stale frame. Delivery order is unchanged (push order; the 428 sort only orders
  within a period).
- **Realtime / undo / commands.** Two atomic loads (`enqueued()`/`consumed()`, both lock-free) and
  integer arithmetic per period; the render path allocates and frees nothing (asserted by the
  retained slot). No command, handler or schema changed, so undo stays one honest step and the
  ControlCommandsSnapshot canary does not move. Local TSan does not run on this box; the race
  reasoning is from the design: `m_periodStart` is touched only by the single consumer in
  `processPeriod`, and the producers' queue positions are monotonic atomics.
- **Not ALREADY-FIXED / FALSE-POSITIVE on this branch.** The accepted fix `111f96c98d` is not an
  ancestor of HEAD (`git merge-base --is-ancestor` EXIT 1), and round 2's own header failed the
  reviewer's carry-over sequence (`test-1-red.log`).

## Known limits (unchanged)

- The boundary is sampled at the end of `processPeriod()`, so a push landing in the few instructions
  between that sample and the return keeps its offset for the next drain. The exposure is that
  instruction window instead of the whole process callback.

## Files committed

- `plugins/CarlaBase/CarlaMidiHandoff.h`
- `tests/src/plugins/CarlaMidiHandoffOrderTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p14-429-port.md`

## Other findings

- The three sibling handoffs (Vestige, ZynAddSubFx, RemotePlugin) share the missed-drain
  stale-offset shape. Not fixed here: outside the finding's file, each needs its own period
  boundary, and `drainMidi` is shared. A follow-up unit per host (or a boundary carried by the
  queue) would close them consistently.
- The pre-existing untracked `Testing/` directory remains untouched, as in round 2.
