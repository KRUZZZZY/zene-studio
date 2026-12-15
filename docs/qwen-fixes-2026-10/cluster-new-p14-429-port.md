FIXED

# cluster new-p14-429-port — MIDI events can be processed a period late with a stale offset

## Verdict: REAL (port of the accepted cluster new-p14-429 fix, which is not on this branch)

- `git merge-base --is-ancestor 111f96c98d HEAD` exits 1 on this branch: the accepted fix for this
  finding (commit `111f96c98d`, "fix(carla): retime MIDI that misses its period's drain to the next
  period's first frame") landed on another train (050/m0-train-*) and never reached this branch.
  This unit ports it onto the current tree, where cluster new-p14-428's ordering fix sits in the
  same header — so the port is adapted, not cherry-picked.
- Before the fix, `plugins/CarlaBase/CarlaMidiHandoff.h:117` staged every drained event at
  `native.time = queued.offset` unconditionally, and `processPeriod()` (`:77-98`) drained the queue
  and only then called the plug-in. An event pushed while the period was open (after `drainMidi()`
  returned) stayed queued for the next period and arrived a period late at a frame of a buffer that
  was already rendered. Producer: `CarlaInstrument::handleMidiEvent()` (`plugins/CarlaBase/Carla.cpp:568-575`),
  which forwards the caller's period-relative offset unchanged. Consumer:
  `CarlaInstrument::playImpl()` (`Carla.cpp:554-565`), the only caller of `processPeriod()`.
- The intended contract is that an offset is a frame of the period being rendered. The sibling
  adapter states it verbatim: `plugins/ClapInstrument/ClapInstrument.h:63-67` ("the sample offset LMMS
  already computed, so a note at frame N affects exactly frame N").

## Fix (one product file)

`plugins/CarlaBase/CarlaMidiHandoff.h` — the handoff keeps a period window in the queue's own
position space (render thread only, two `uint64_t` loads and integer arithmetic per period):

- `m_lateFrom` / `m_freshFrom` (`:211-215`): positions queued before the previous period opened vs
  first pushed after it closed. `processPeriod()` samples `enqueued()` before the drain
  (`drainedAtOpen`, `:97`) and after the callback returns (`m_freshFrom`, `:125`), so a push from
  inside the open period counts as missed, and a push after the period closed keeps its offset.
- At the next drain, pops below `m_lateFrom` are carry-over from the emitted cap — they belong to
  the previous period, keep their offset, and are retimed only by the 428 sort. Pops in
  `[m_lateFrom, m_freshFrom)` missed their drain and are retimed to frame 0 (`stageMidiEvent(...,
  late)`, `:147`). This two-boundary form is what the port adds over the original fix: the original
  single-boundary version (`m_periodStart = enqueued()` after the callback) misclassifies a
  cap-carried-over event as late, which this tree's 428 test pins as fresh (`test-7-green.log`:
  `cutStaysBetweenEventsQueuedAroundTheRefusal` failed with the single-boundary form).
- `m_pushFloor` (`:217`): a late event retimed to 0 must not sort ahead of an event queued and
  staged before it. `stageInTimeOrder()` stops its insertion at the staged count the drain had
  reached when the event was popped (`:172`), and `stageCut()` advances it with the cut (`:199`).
  Fresh events keep the 428 behaviour exactly (insertion sort against `m_orderFloor`).
- No allocation, lock, I/O or log is added: the render path gains two atomic loads, a handful of
  integer compares, one bool per event and two scalar members. `MidiHandoffQueue` / `drainMidi`
  are untouched.

## Regression test

In `tests/src/plugins/CarlaMidiHandoffOrderTest.cpp` (already registered; the sibling
`CarlaMidiHandoffTest.cpp` is at the 541-line cap, so per new-p14-428's precedent the slot lives
here). The probe include needs one `rebuild_cache` (the allocation probe links by a configure-time
`file(STRINGS ...)` scan, `tests/CMakeLists.txt:2427-2433`).

- `lateMidiEventLandsAtTheStartOfThePeriodItReaches` (`:130`): an empty period; a note-on queued
  before the drain keeps frame 7; a note-off pushed from inside the process callback (the exact
  missed-drain window) arrives at frame 0 of the next period, not frame 9; a late controller (11)
  and a fresh controller queued after the period closed (5) arrive in push order at 0 then 5.
  The whole sequence runs under `lmms::test::tlCountAllocations` and asserts zero allocations and
  zero frees on the handoff path (QtTest's own reporting allocates while armed, so each assertion
  runs disarmed over values recorded into a fixed array — `test-6-red.log` shows the three
  retiming/order failures with the allocation assertions passing).
- Deterministic: one thread, injected offsets, the late producer injected from inside the process
  callback. No clock, sleep, thread or race; no skip.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-429-port.r2/logs`)

| Step | Command | Log | EXIT |
|---|---|---|---:|
| Baseline (existing OrderTest) | `cmake --build build --target CarlaMidiHandoffOrderTest -- -j4` (worktree root) | `build-1-baseline.log` | 0 |
| Baseline run | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` (`build/tests`) | `test-1-baseline.log` | 0 |
| RED build (test first; first attempt failed to link without probe reconfigure) | `cmake --build build --target rebuild_cache`, then `--target CarlaMidiHandoffOrderTest` | `cmake-1-rebuild-cache.log`, `build-3-red.log` (`build-2-red.log` is the link failure, EXIT 2) | 0, 0 |
| RED | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-6-red.log` | 8 |
| Fix build (first, single-boundary variant) | `--target CarlaMidiHandoffOrderTest` | `build-8-green.log` | 0 |
| First variant run: new slot PASS, 428 cut slot FAIL | `ctest -R '^CarlaMidiHandoffOrderTest$'` | `test-7-green.log` | 8 |
| Two-boundary build | `--target CarlaMidiHandoffOrderTest` | `build-10-green.log` | 0 |
| GREEN | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-9-green.log` | 0 |
| Family build (every header includer) | `--target zene carlabase CarlaMidiHandoffOrderTest CarlaMidiHandoffTest MidiHandoffQueueTest CarlaRenderBuffersTest VestigeMidiHandoffTest` | `build-11-family.log` | 0 |
| Family run | `ctest -R '^(CarlaMidiHandoffOrderTest\|CarlaMidiHandoffTest\|MidiHandoffQueueTest\|CarlaRenderBuffersTest\|VestigeMidiHandoffTest)$'` | `test-10-family.log` (5/5) | 0 |
| 4b revert | `git diff -- plugins/CarlaBase/CarlaMidiHandoff.h > logs/fix.patch && git apply -R logs/fix.patch` | `fix.patch` | 0, 0 |
| 4b red build | `--target CarlaMidiHandoffOrderTest` | `build-12-red4b.log` | 0 |
| 4b RED | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-11-red4b.log` | 8 |
| 4b reapply | `git apply logs/fix.patch` | | 0 |
| 4b green build | `--target zene CarlaMidiHandoffOrderTest` | `build-13-green4b.log` | 0 |
| 4b GREEN | `ctest -R '^CarlaMidiHandoffOrderTest$' --output-on-failure` | `test-12-green4b.log` | 0 |
| RT sweep | `ctest -R 'RtSafety' --output-on-failure` | `test-13-rtsafety.log` (2/2) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1.log` (8/8 PASS) | 0 |

Registration: no new file. `plugins/CarlaBase/CarlaMidiHandoff.h` and
`tests/src/plugins/CarlaMidiHandoffOrderTest.cpp` are already registered fork sources; the
`tests/CMakeLists.txt` probe-scan note above is a configure-time consequence of the new include,
not a registration change.

## Self-check

- **The regression test FAILS without the fix and PASSES with it.** Reverted (4b):
  `test-11-red4b.log` EXIT 8 — `Actual (event.time): 9 / Expected 0` and the late/fresh controller
  order inverted. Restored: `test-12-green4b.log` EXIT 0. Patch commands `git apply -R` / `git apply`
  both EXIT 0 (`fix.patch`).
- **The test is deterministic.** One thread; offsets are literals (7, 9, 11, 5); the missed-drain
  producer is injected from inside the process callback (`runPeriodWithLateEnqueue`), which is the
  exact window the finding describes. No clock, sleep, timer, thread or skip.
- **The fix is at the cause and complete.**
  - Producer unchanged (`Carla.cpp:573` still queues with the caller's offset); consumer unchanged
    (`Carla.cpp:554` is the only `processPeriod()` caller).
  - The 428 sibling inside the same function (`stageInTimeOrder`, `stageCut`) is integrated, not
    bypassed: late events keep push order at the head, cuts keep their 428 placement, and the
    cap-carry-over path keeps its offsets (two-boundary window, above).
  - Siblings outside the finding's file, checked and deliberately unchanged: Vestige
    (`plugins/Vestige/Vestige.cpp:412-424`), ZynAddSubFx (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:387-408`)
    and RemotePlugin (`src/core/RemotePlugin.cpp:834-844`) forward `queued.offset` through their own
    `drainMidi` calls with the same missed-drain shape. `drainMidi` / `MidiHandoffQueue` are untouched,
    so their behaviour is byte-identical; `VestigeMidiHandoffTest` passes (`test-10-family.log`).
    Retiming them needs a per-host period boundary each — outside this finding (the accepted
    new-p14-429 fix left the same note).
  - The concurrent-stress slot (`concurrentMidiStressIsOrderedAndAllocationFree`, producers
    guaranteed to enqueue inside open periods) passes with the fix (`test-10-family.log`).
- **No collateral damage.** No file format, project data, model, undo journal or control command
  changed; no limit or check was added, so no caller can be newly rejected. Events queued before
  their period's drain — the normal path — are staged exactly as before (same offsets, same 428
  sort); only events that missed a drain change, and they were already a period late.
- **Realtime / undo / commands.** Two atomic loads (`enqueued()`/`consumed()`, both lock-free
  `size_t`) and integer arithmetic per period; the render path allocates and frees nothing (asserted
  by the test). No command, handler or schema changed, so undo stays one honest step and the
  ControlCommandsSnapshot canary does not move. Local TSan does not run on this box; the race
  reasoning is from the design: `m_lateFrom`/`m_freshFrom`/`m_pushFloor` are touched only by the
  single consumer in `processPeriod`, and the producers' queue positions are monotonic atomics.
- **Not ALREADY-FIXED / FALSE-POSITIVE on this branch.** The accepted fix `111f96c98d` is not an
  ancestor of HEAD (`git merge-base --is-ancestor` EXIT 1), and the tree's header had no period
  bookkeeping at all before this port.

## Known limits (unchanged from the accepted fix)

- The window is sampled at drain open and after the callback, so a push landing in the few
  instructions between the post-callback sample and the return keeps its offset for the next drain.
  The exposure is that instruction window instead of the whole process callback.

## Files committed

- `plugins/CarlaBase/CarlaMidiHandoff.h`
- `tests/src/plugins/CarlaMidiHandoffOrderTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p14-429-port.md`

## Other findings

- The three sibling handoffs above (Vestige, ZynAddSubFx, RemotePlugin) share the missed-drain
  stale-offset shape. Not fixed here: outside the finding's file, each needs its own period
  boundary, and `drainMidi` is shared. A follow-up unit per host (or a boundary carried by the
  queue) would close them consistently.
