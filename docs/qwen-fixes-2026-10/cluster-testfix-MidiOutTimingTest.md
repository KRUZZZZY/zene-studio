FIXED

# cluster testfix-MidiOutTimingTest — the case measured host scheduling, not the product's due points

## Verdict: REAL (a defect in the test), fixed at the cause

`MidiOutTimingTest::thirtySecondNotesKeepTheirSpacingThroughAnAlsaLoopback` (the old name) asserted an
end-to-end wall-clock bound: kernel delivery stamps from a real ALSA sequencer loopback had to keep
1/32-note intervals (62.5 ms at 120 BPM) within 1 ms of the requested intervals. That bound depends on
host scheduling in two places the product does not control, and on this host it did not even run: with
`/dev/snd/seq` absent the old case QSKIPped (`test-2-direct.log`: "ALSA sequencer is unavailable"),
while on the train it failed 4 of the last 40 runs under load and passed alone. No product file's
shipped behaviour changes; the product-owned quantity Q050-246 fixes — the due point handed to the ALSA
queue — is now asserted directly and deterministically, with the same bounds.

## Cause, with the code (file:line)

1. **A second renderer wrote the period clock the test drives.** The old case called `Engine::init(true)`,
   which starts processing (`src/core/Engine.cpp:91`, `s_audioEngine->startProcessing()`). With the dummy
   device that starts `AudioDummy::run()` (`include/AudioDummy.h:115`), which renders a period per
   real-time period on its own thread; every such period marks the shared clock
   (`src/core/AudioEngine.cpp:1230`, `RenderPeriodClock::markPeriodStart()`). The old test also marked
   periods from the test thread and read `RenderPeriodClock::periodStart()` twice per note — once for its
   own expected due point, once inside the product (`MidiPort::processOutEvent`
   `src/core/midi/MidiPort.cpp:222` → `MidiAlsaSeq::processOutEventAt`
   `src/core/midi/MidiAlsaSeq.cpp:348-361`, which reads `inPeriod() ? periodStart() : now()`). A dummy
   period landing between those two reads (or its `markPeriodEnd()` clearing `inPeriod`) replaced the
   period start the product used with an arbitrary phase, so the requested-vs-delivered interval error
   exceeded 1 ms. Under load the test thread is descheduled in exactly that window far more often; alone
   it essentially never lands there. This is the same seam `TrackSynthesisLoadTest` fixed by stopping the
   dummy device (`docs/qwen-fixes-2026-10/cluster-testfix-TrackSynthesisLoadTest.md`).
2. **The sequencer worker's wake latency is inside the measured bound.** The worker runs at
   `QThread::IdlePriority` (`src/core/midi/MidiAlsaSeq.cpp:223`) and must wake from its poll, pop the
   queue and schedule the event before its due point; a due point already passed is scheduled at delay 0
   (`src/core/midi/MidiAlsaSeq.cpp:453-457`), i.e. late by the wake-up — the documented known limit
   (`docs/050-features/Q050-246.md:45`). The old driver's busy-spin pacing
   (`sleep_until(deadline - 300us)` then spin) also competed for the cores. Under train load the wake
   latency varies by more than 1 ms, which leaks straight into the asserted interval error. That latency
   is a property of the host scheduler, not of the due-point computation under test.

I could not split the train's 4/40 between the two mechanisms from this host: there is no
`/dev/snd/seq` here, so the old loopback case never ran (it skipped). Both mechanisms are removed by the
rewrite, and the first is pinned by a deterministic assertion (below).

## The fix

- `tests/src/core/MidiOutTimingTest.cpp` (rewritten measurement, same case bounds):
  - `initTestCase()` stops the dummy device and asserts it is stopped
    (`Engine::audioEngine()->audioDev()->stopProcessing()`, `tests/src/core/MidiOutTimingTest.cpp:267-268`),
    so the test thread is the sole writer of the period clock it drives.
  - The pattern is driven through a `PipeOnlyForTesting` `MidiAlsaSeq` (the existing test seam whose
    thread does not run; no ALSA device needed) and the queued commands are read back with
    `drainOutputForTesting` (`:212`), collecting each `MidiOutQueue::Command::dueNs` — the exact value
    `processQueuedOutEvent` turns into the ALSA real-time delay (`MidiAlsaSeq.cpp:453-457`).
  - Successive 256-frame periods start at synthetic instants (`T0 + p * periodDuration`) on an injected
    clock (`RenderPeriodClock::markPeriodStartForTesting`, `:183`); the requested due points are
    `periodStart + frameOffset/rate` per note, computed by the test from the same decomposition the
    engine produces. No sleep, spin, thread, device or kernel stamp is involved.
  - The assertions are the old ones, unchanged in bound: whole-tick legacy path
    `outputMaxAbsMs > 1.0` (`:297`), product path `outputMaxAbsMs <= 1.0` (`:300`),
    `|meanMs - 62.5| < 0.1` (`:301`), plus note counts (33 on / 33 off), note-off dues equal to their
    note-on dues, and zero queue overflow.
- `include/RenderPeriodClock.h`: a test-only seam `markPeriodStartForTesting`
  (`:52-61`, under `LMMS_TESTING`) that marks a period beginning at an injected instant. `markPeriodStart()`
  and the seam share one private `markStart()` (`:91-97`) with identical stores; no shipped code path
  changes and the seam does not exist in a production build. The header was already a registered fork
  source (`tests/fork-sources.txt:3415`), and the test file was already registered
  (`tests/fork-sources.txt:3887`, `tests/upstream-modifications.txt:32`), so no list changed — the gates
  pass as recorded below.

Measured on this host (`test-5-direct-green.log`, EXIT 0): legacy path output error 62.517 ms, product
path 0.0000 ms, product mean interval 62.5000 ms, 0 skipped. The old case skipped here; the new one runs
with no ALSA device whenever ALSA support is compiled in.

Kernel delivery of a queued event (the part no longer measured end-to-end here) remains covered by
`MidiOutQueueTest::queuedEventReachesAnAlsaSequencerClientPromptly`, which passed in the family run
below.

## Test matrix (procedure step 3)

| Path | Covered by | State |
| --- | --- | --- |
| normal: 33 repeated 1/32 notes over synthetic 256-frame periods, frame-offset path | `thirtySecondNotesAreScheduledAtTheirFrameOffset` | PASS, output error 0.0000 ms, mean 62.5000 ms (`test-5-direct-green.log`) |
| failure (the report): pre-fix whole-tick path and a product regression dropping the offset | legacy run asserts > 1 ms (`:297`); drop-offset experiment | legacy 62.517 ms PASS; experiment FAILs at 4.467 ms, EXIT 8 (`test-8-experiment-drop-offset.log`), reverted |
| exhaustion: queue capacity / overflow | 66 commands, `overflow == 0` asserted for both paths | PASS |
| reconfiguration: notes across many period boundaries (onset mod 256 varies), note-offs | per-period synthetic marks; off dues == on dues asserted | PASS |
| audio thread: nothing added runs on it | seam is three atomic stores called from the test thread; `processOutEventAt` itself unchanged | PASS (family build of `zene` EXIT 0) |
| supported platforms: Qt 5/6, MSVC, no-ALSA builds | `<chrono>` only in the seam; case keeps the pre-existing non-ALSA `QSKIP` (`:280`, unchanged) | build EXIT 0 here |

## Commands and EXIT codes (logs in `.../testfix-MidiOutTimingTest.r1/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build, baseline (old test) | `cmake --build build --target MidiOutTimingTest -j4` | 0 | build-1.log |
| run, baseline on this host | `ctest -R '^MidiOutTimingTest$' --output-on-failure` (cwd `build/tests`) | 0 (skipped: no `/dev/snd/seq`) | test-1-baseline.log, test-2-direct.log |
| RED: new test, dummy device not stopped | build / `ctest -R '^MidiOutTimingTest$'` | 0 / **8** | build-3-red.log, test-3-red.log |
| GREEN | build / `ctest -R '^MidiOutTimingTest$'` | 0 / 0 | build-4-green.log, test-4-green.log, test-5-direct-green.log |
| family (header rebuilt into `zene` and every includer) | build `zene MidiOutQueueTest CarlaVst2EffectExportTest`; `ctest -R '^(MidiOutTimingTest\|MidiOutQueueTest\|CarlaVst2EffectExportTest)$'` | 0 / 0 (3/3) | build-5-family.log, test-6-family.log |
| determinism | `ctest -R '^MidiOutTimingTest$' --repeat until-fail:20` (cwd `build/tests`) | 0 (20/20) | test-7-repeat20.log |
| product-regression experiment (offset dropped in `processOutEventAt`, then reverted) | build / `ctest` | 0 / **8** (4.467 ms > 1 ms) | build-7-experiment.log, test-8-experiment-drop-offset.log, experiment-drop-offset.patch |
| experiment reverted, restored green | `git apply -R .../experiment-drop-offset.patch`; build / `ctest` | 0 / 0 / 0 | build-8-restored.log, test-9-restored-green.log |
| 4b reverse | `git apply -R .../logs/fix.patch`; build; `ctest -R '^MidiOutTimingTest$'` | 0 / 0 / **8** | apply-reverse-final.log, build-9-4b-red.log, test-10-4b-red.log |
| 4b forward | `git apply .../logs/fix.patch`; build; `ctest -R '^MidiOutTimingTest$'` | 0 / 0 / 0 | apply-forward-final.log, build-10-4b-green.log, test-11-4b-green.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | gate-1-feature-check.log |

`fix.patch` is the red→green diff of the one behavioural line of this fix — the `stopProcessing()` call
at `tests/src/core/MidiOutTimingTest.cpp:267` — with the sole-writer regression assertion (`:268`) present
in both states, the same construction as the earlier testfix clusters. The only product-file change is
the `LMMS_TESTING`-only seam in `include/RenderPeriodClock.h`, test infrastructure present in both
states (like the existing `PipeOnlyForTesting` seam it complements); reverting that header alone would
break compilation of the test rather than run it, so it is not the 4b patch. The scheduling assertion's
power against a product regression is proved separately by the drop-offset experiment above: with
`processOutEventAt` ignoring the frame offset the case fails deterministically at 4.467 ms (the original
Q050-246 whole-tick signature, 4.5–4.7 ms in `docs/050-features/Q050-246.md:26-28`), and passes again
once the experiment is reverted.

## Self-check

1. **The regression test FAILS with the change reverted and PASSES with it.** `git apply -R logs/fix.patch`
   (EXIT 0, `apply-reverse-final.log`) removes the `stopProcessing()` line; build EXIT 0
   (`build-9-4b-red.log`), `ctest -R '^MidiOutTimingTest$'` EXIT **8** (`test-10-4b-red.log`:
   `initTestCase() '!...audioDev()->isRunning()' returned FALSE`); `git apply logs/fix.patch` (EXIT 0),
   build EXIT 0, ctest EXIT **0** (`test-11-4b-green.log`). The scheduling half additionally fails
   deterministically when the product drops the frame offset (EXIT 8, `test-8-experiment-drop-offset.log`).
2. **Deterministic: no wall-clock timing, sleeps or races.** Period starts are injected instants
   (`markPeriodStartForTesting`, `include/RenderPeriodClock.h:56`); the only writer is the test thread
   after the dummy device is stopped and asserted stopped (`:267-268`); no thread, device, sleep or
   kernel stamp participates. `--repeat until-fail:20` passes 20/20 (`test-7-repeat20.log`).
3. **At the cause and complete: every caller and sibling checked.** The cause is the measurement fixture,
   not a product caller: `MidiPort::processOutEvent` (`src/core/midi/MidiPort.cpp:222`) forwards to
   `MidiAlsaSeq::processOutEventAt`, whose due-point computation is unchanged and now asserted at the
   queue boundary it feeds (`src/core/midi/MidiAlsaSeq.cpp:453-457` consumes `dueNs`).
   `RenderPeriodClock`'s includers (`AudioEngine.cpp`, `RemotePlugin.cpp`, `MidiAlsaSeq.cpp`,
   `CarlaVst2EffectExportTest`) were all rebuilt and the family passes 3/3 (`test-6-family.log`); the
   refactor of `markPeriodStart()` into the shared `markStart()` keeps its three stores identical.
4. **No collateral damage.** Shipped behaviour is unchanged: the seam exists only under `LMMS_TESTING`
   and no product `.cpp` changed in the final tree. No project/save format, limit or command surface is
   touched, so the `ControlCommandsSnapshot` canary cannot move. The one pre-existing `QSKIP` (builds
   without ALSA, `:280`) is unchanged, not added; on ALSA builds the case no longer skips when
   `/dev/snd/seq` is missing, which strengthens rather than weakens it.
5. **ALREADY-FIXED / FALSE-POSITIVE not claimed.** The verdict is FIXED: the train failure is a real
   defect in the test fixture (second renderer on the shared clock plus a wall-clock bound that includes
   host wake latency), evidenced at `src/core/Engine.cpp:91`, `include/AudioDummy.h:115`,
   `src/core/AudioEngine.cpp:1230` and `src/core/midi/MidiAlsaSeq.cpp:223`.
6. **Every acceptance criterion proven by a test I ran.** Q050-246's two criteria (a repeated 1/32-note
   measurement reporting jitter, and the product path holding 1 ms where the whole-tick path does not)
   are asserted by the rewritten case on the due points: legacy 62.517 ms > 1 ms, product 0.0000 ms
   <= 1 ms, mean 62.5000 ms (`test-5-direct-green.log`).
7. **One undo step / no new command.** No command, undo step or reversibility class is added or changed.
8. **Nothing added runs on the audio thread.** The seam is test-thread-only stores; `processOutEventAt`
   on the audio path is byte-identical to before. No allocation, lock, wait or log was added to any
   render-path function.
9. **Registration and gates.** Both changed files were already registered (`tests/fork-sources.txt:3415`
   and `:3887`); `feature_check.py` prints `RESULT: PASS`, EXIT 0, complexity and file-length included
   (`gate-1-feature-check.log`).

## Other findings (not fixed here)

- `docs/050-features/Q050-246.md:23-24` still describes the acceptance test as an ALSA loopback under its
  old name; it is the historical record of the original measurement and was left as written.
- The sequencer worker's `IdlePriority` (`src/core/midi/MidiAlsaSeq.cpp:223`) plus the
  due-point-already-passed behaviour (`:453`) remain a real, documented limit for notes due immediately
  at a period start; it is not what this job's bound can assert deterministically, and changing worker
  priority is a product decision outside this test fix.
- On hosts without `/dev/snd/seq` the old case silently skipped, so a whole class of machines never
  exercised Q050-246 at all; the rewritten case runs there.
