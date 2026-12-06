FIXED

# cluster new-p8-167 — a clamped alignment under-reported the actual mix latency

BUG 7 (Luna patrol): `src/core/Mixer.cpp`, `updateLatencyCompensation()` published
`min(alignment, cap)` when any compensation delay was clamped, which understates the graph's latency.

## The defect in the code

Before this change, `src/core/Mixer.cpp:2494-2503` (the tail of `updateLatencyCompensation()`):

```cpp
const int alignment = m_latencyInputScratch[0];
// ... "a clamped alignment cannot be honoured. Publish what the graph can actually apply"
m_latencyCompensationClamped.store(clamped, std::memory_order_relaxed);
m_totalLatencyFrames.store(
    (clamped ? std::min(alignment, cap) : alignment) + masterChain,
    std::memory_order_relaxed);
```

`cap` is `LatencyCompensation::MaxFrames` (16384, `include/LatencyCompensation.h:57`). The clamp is applied to
the DELAY a compensation edge is given (`LatencyCompensation::setDelayFrames` clamps,
`src/core/LatencyCompensation.cpp:44-54`), and that delay is the distance from the path's own latency UP TO the
receiver's alignment point: `delay = m_latencyInputScratch[receiver] - sendTapLatency(route)`
(`src/core/Mixer.cpp:2458`), the same shape for sidechain taps (`:2466`), direct track handles
(`src/core/AudioBusHandle.cpp:289-290`) and routed output buses (`Mixer.cpp:2288`, `routedBusClamped`).

The path whose own latency IS the alignment point therefore asks for a delay of 0, is never clamped, and keeps
arriving at exactly `alignment`. A clamped edge arrives EARLY (its own latency plus the cap, short of the
alignment) and shortens no path. So the last path to arrive — the graph's latency — is the alignment point, and
`min(alignment, cap)` reported less than the graph really costs. The contract the number carries says exactly
that: `include/Mixer.h:648-649` "total latency from a source entering the mixer to the master output", and
`pdc.report`'s own note `src/core/ControlCommandsPdc.cpp:178-181` "total_latency_frames is the delay from a
source entering the mixer to the master output". A consumer sets a null test's shift and a render's skip from it
(`src/core/ControlCommandsRenderRealtime.cpp:235`), so the shortfall moved real audio.

Measured on rendered audio in the RED run below (`logs/test-01-red.log`): with a chain reporting and really
delaying 16500 frames, the chain's own path arrives at 16500 and the clamped dry path at 16384, while the
published total said 16384 — 116 frames short of the last path.

## The fix

`src/core/Mixer.cpp` (one expression, plus the comment that explains it):

```cpp
m_latencyCompensationClamped.store(clamped, std::memory_order_relaxed);
m_totalLatencyFrames.store(alignment + masterChain, std::memory_order_relaxed);
```

`clamped` keeps its own meaning (`latencyCompensationClamped()`, `pdc.report`'s `delay_line_clamped`): a delay
the graph asked for was clipped. The published total is now the actual last path in every case — the alignment
point plus the master chain's always-applied latency. At or below the cap the value is bit-for-bit what it was,
so no aligned graph changes. `include/Mixer.h:648-657` documents that contract; the statements that described
the old behaviour were corrected in `docs/KNOWN-LIMITATIONS.md:1360-1371`, `docs/050-features/Q050-169.md:56-64`
and `docs/TRACK-FOLDER-DESIGN.md:592-596`.

Siblings checked and kept consistent (all of them read the same number, none re-derives it):

| Caller | Effect |
| --- | --- |
| `pdc.report` `total_latency_frames` (`src/core/ControlCommandsPdc.cpp:158`) | same field, now the later onset; `delay_line_clamped` and `delay_line_capacity_frames` unchanged |
| mixer strip tooltip (`src/gui/MixerStripInfo.cpp:262`) | shows the corrected total (`MixerLatencyTextTest` passes) |
| render skip (`src/core/ControlCommandsRenderRealtime.cpp:235`) | starts the render at the true latency instead of 616 frames early |
| `include/Mixer.h` `totalLatencyFrames()` / `latencyCompensationClamped()` | contract comment corrected; no declaration changed |
| `tests/src/core/InstrumentLatencyPdcTest.cpp:574-583` | the over-capacity case asserted the capped total; it now asserts `OverCapacityLatency` (the measured later onset) |

No transport, undo, recording or GUI behaviour changes; no command, schema or save-format change.

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | a graph below the cap: total = alignment + master chain, unchanged | `PdcMixerTest::parallelNullCancelsOnlyWhenLatencyIsReported`, `::parallelBusStaysPhaseCoherent`, `::sidechainTapIsAlignedWithTheMainInput`, `::handleInputPathIsCompensated` — all pass, EXIT 0 |
| failure (this bug) | a requested delay above the cap: the dry path lands at the cap, the latent path at its own 16500; the published total must be the 16500 path | NEW `PdcMixerTest::thePublishedTotalIsTheLastPathWhenADelayIsClamped` |
| exhaustion (at the cap) | exactly `MaxFrames`: the null still cancels to exact zero, total = alignment | `PdcMixerTest::latencyAboveTheCapIsClampedAndDiagnosed` (second half) |
| reconfiguration | over-cap graph then at-cap graph in one session, both totals read | `PdcMixerTest::latencyAboveTheCapIsClampedAndDiagnosed` |
| a hosted instrument over the cap | measured onsets, the flag and the total | `InstrumentLatencyPdcTest::instrumentLatencyAboveTheCapacityIsClampedAndDiagnosed` (14 passed, 0 skipped) |
| audio thread | the change adds no allocation, free, lock, wait, log or Qt call: integer arithmetic on pre-allocated scratch plus the pre-existing relaxed atomic store | `InstrumentLatencyPdcTest::theAlignmentPassAndTheRoutedBusAllocateNothing` (allocation count 0) |
| platform | plain `int` arithmetic, no new API, Qt 5/6 and MSVC safe; the test uses QtTest and the shared Phase-D harness only | built and run here (gcc, Qt 6) |

Prerequisites confirmed before editing: `tests/src/core/PdcMixerTest.cpp` and
`tests/src/core/PhaseDMixerTestSupport.h` exist and provide `LatentDelayEffect`, `PeriodHarness` and
`residualDb`; the target is configured in the build tree (`build/tests/CMakeFiles/PdcMixerTest.dir`); the
workspace rule that no new product file needs registering holds because the test lives in registered files
(`tests/all-sources.txt:3227`, `tests/CMakeLists.txt:911`).

## Commands and exit codes (all logs under `<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-167.r1/logs`)

RED — the test with the product code unchanged:

```
cmake --build build --target PdcMixerTest InstrumentLatencyPdcTest -j4 > <logs>/build-01-baseline.log 2>&1
EXIT=0
cd build/tests && ctest -R PdcMixerTest --output-on-failure > <logs>/test-01-red.log 2>&1
EXIT=8
```

`test-01-red.log`:

```
PDC_CLAMP_TOTAL cap=16384 over=16500 total=16384 late_path_vs_16500_dbfs=-240.00 early_path_vs_16384_dbfs=-240.00 periods=71
FAIL!  : PdcMixerTest::thePublishedTotalIsTheLastPathWhenADelayIsClamped() 'total == over' returned FALSE.
   (the published total is 16384 frames, but the last path arrives at 16500: the clamp shortens the
    applied delay, not the graph's latency)
```

Both audio measurements pass in RED, so the failure is the report and nothing else: `-240.00 dBFS` residual at
shift 16500 for the latent path and at 16384 for the clamped one.

GREEN — with the fix:

```
cmake --build build --target zene PdcMixerTest InstrumentLatencyPdcTest -j4 > <logs>/build-02-green.log 2>&1
EXIT=0
cd build/tests && ctest -R 'PdcMixerTest|InstrumentLatencyPdcTest' --output-on-failure > <logs>/test-02-green.log 2>&1
EXIT=0
cd build/tests && ./PdcMixerTest > <logs>/test-03-green-verbose.log 2>&1
EXIT=0
cd build/tests && ./InstrumentLatencyPdcTest > <logs>/test-04-green-instr.log 2>&1
EXIT=0
```

`test-03-green-verbose.log`:

```
PDC_CLAMP_TOTAL cap=16384 over=16500 total=16500 late_path_vs_16500_dbfs=-240.00 early_path_vs_16384_dbfs=-240.00 periods=71
PDC_CAP cap=16384 over=16500 total_over_cap=16500 combed_dbfs=-7.75 total_at_cap=16384 cancelled_at_cap_dbfs=-240.00 cancelled_at_cap_rms=0 capacity_warnings=1 warnings_after_over_cap=1
Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 492ms
```

`test-04-green-instr.log`:

```
INST_PDC_EVIDENCE over-cap base=256 reference=16640 latent=20256 total=20000
Totals: 14 passed, 0 failed, 0 skipped, 0 blacklisted, 2626ms
```

4b — the reverse proof (product files only, `src/core/Mixer.cpp` and `include/Mixer.h`):

```
git diff -- src/core/Mixer.cpp include/Mixer.h > <logs>/fix.patch                      EXIT=0
git apply -R <logs>/fix.patch                                                          EXIT=0
cmake --build build --target PdcMixerTest InstrumentLatencyPdcTest -j4 > <logs>/build-03-revert.log 2>&1
EXIT=0
cd build/tests && ctest -R 'PdcMixerTest|InstrumentLatencyPdcTest' --output-on-failure > <logs>/test-05-red-after-revert.log 2>&1
EXIT=8
git apply <logs>/fix.patch                                                             EXIT=0
cmake --build build --target PdcMixerTest InstrumentLatencyPdcTest -j4 > <logs>/build-04-restore.log 2>&1
EXIT=0
cd build/tests && ctest -R 'PdcMixerTest|InstrumentLatencyPdcTest' --output-on-failure > <logs>/test-06-green-restored.log 2>&1
EXIT=0
```

`test-05-red-after-revert.log`: `Totals: 12 passed, 2 failed` and `0% tests passed, 2 tests failed out of 2` —
both `PdcMixerTest` (the new case and the over-cap total) and `InstrumentLatencyPdcTest` (the sibling
assertion) fail without the product change. `test-06-green-restored.log`: `100% tests passed out of 2`.

Family — the other PDC/latency tests, on freshly rebuilt binaries:

```
cmake --build build --target zene PhaseDSidechainTest InstrumentLowLatencyMonitorTest MixerInsertLatencyTest MixerLatencyTextTest RecordingLatencyTest -j4 > <logs>/build-05-family.log 2>&1
EXIT=0
cd build/tests && ctest -R 'PdcMixerTest|InstrumentLatencyPdcTest|PhaseDSidechainTest|InstrumentLowLatencyMonitorTest|MixerInsertLatencyTest|MixerLatencyTextTest|RecordingLatencyTest|ControlPdcCommands|ControlLowLatencyCommands' --output-on-failure > <logs>/test-07-family.log 2>&1
EXIT=0
```

`test-07-family.log`: 9/9 passed.

Final rebuild after the last comment edit in `src/core/Mixer.cpp`, same family, all of them re-run on the
binaries that this commit's source produces:

```
cmake --build build --target zene PdcMixerTest InstrumentLatencyPdcTest -j4 > <logs>/build-06-final.log 2>&1
EXIT=0
cd build/tests && ctest -R 'Pdc|PhaseDSidechainTest|LowLatency|Latency' --output-on-failure > <logs>/test-08-final-family.log 2>&1
EXIT=0
```

`test-08-final-family.log`: 9/9 passed (`PhaseDSidechainTest`, `InstrumentLatencyPdcTest`,
`InstrumentLowLatencyMonitorTest`, `PdcMixerTest`, `RecordingLatencyTest`, `MixerInsertLatencyTest`,
`MixerLatencyTextTest`, `ControlPdcCommands`, `ControlLowLatencyCommands`).

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-01-feature-check.log 2>&1
EXIT=0
```

```
feature-check kads-new-p8-167 (base 8e48d6bd3, 7 changed files)
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures
  PASS  complexity    no new item in your files
  PASS  file-length   no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  (`git apply -R <logs>/fix.patch`, EXIT=0) → build EXIT=0 → `ctest -R 'PdcMixerTest|InstrumentLatencyPdcTest'`
  EXIT=8; restored (`git apply <logs>/fix.patch`, EXIT=0) → build EXIT=0 → the same ctest EXIT=0. Logs
  `test-05-red-after-revert.log` and `test-06-green-restored.log`.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** The signal is the shared integer hash (`PhaseDMixerTestSupport.h:72`, `signalAt`/`frameAt` in
  `PdcMixerTest.cpp:76-85`), fed one period at a time through `PeriodHarness` (`PeriodHarness::render()` takes
  the engine's change guard and calls `prepareMasterMix()`/`masterMix()` synchronously); the assertions are
  exact-shift residuals (`residualDb`, −240 dBFS means exact) and one exact integer comparison on the published
  total. The only injected value is the effect's reported latency (`LatentDelayEffect(chain, over, over)`, a
  compile-time `MaxFrames + 116`). No sleep, no timer, no thread, no wall clock.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** The cause is the published expression in `updateLatencyCompensation()`; the number is read (never
  re-derived) by `pdc.report`, the strip tooltip and the render skip — table above. The second assertion that
  encoded the old behaviour (`InstrumentLatencyPdcTest`) was updated with the measurement that proves the new
  one (`latent − base == OverCapacityLatency == total`). `delay_line_clamped` keeps its meaning, which
  `PdcMixerTest::theClampFlagFollowsTheCompensationDelaysNotTheTotalLatency` still pins.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** No serialization, schema, command or default
  changed: `Mixer::saveSettings`/`loadSettings` are untouched, `pdc.report`'s fields and the commands snapshot
  are untouched (`ControlPdcCommands` passes against the unchanged baseline in
  `tests/control-pdc-commands.py`), and an aligned graph (or one at/below the cap) publishes exactly what it did
  — `PDC_CAP ... total_at_cap=16384` and the exact-cancellation half of that case. Nothing new rejects anything:
  no cap, limit or check was added or moved. Old projects have no stored total (it is recomputed per period).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the RED run above shows
  the defect live in this tree.

## Prevent recurrence

Root cause: the published total was reasoned about as "the alignment the graph can honour" instead of "the
latency of the last path". The clamp is a property of the delay an edge is given, and the edge whose latency is
the alignment point is given none, so the total could never be lowered by it. The regression now measures BOTH
onsets on rendered audio and asserts the total equals the later one; the sibling over-capacity case in
`InstrumentLatencyPdcTest` now asserts the same in terms of its fixture. Both fail without the change.

Narrow follow-up (not done here, by design of this unit): `clamped` is currently a single bool, so a client
cannot tell a 116-frame shortfall from a 20000-frame one. If the audit wants that, a
`delay_line_clamped_frames` figure (max requested delay minus the cap, control thread only) would say how badly
the graph missed its alignment — `pdc.report` already has the place for it next to `delay_line_capacity_frames`.
That is a command-surface change, so it does not belong in a bug-fix unit.

## Other findings

- `docs/050-features/Q050-169.md:57-59` still calls the over-capacity fixture value "17000" in its original
  prose, while the test's constant is `OverCapacityLatency = MaxFrames + 3616` (20000,
  `tests/src/core/InstrumentLatencyPdcTest.cpp:122`; measured here as `latent − base = 20000`). That paragraph
  is the dated Q050-169 record, so it is left as written; the sentence this unit added there names the constant
  instead of a number, and `docs/KNOWN-LIMITATIONS.md:1369` states 20000.
- `updateLatencyCompensation()` still returns early when the latency scratch is smaller than the channel count
  (block-size change), which silently publishes nothing for that period. Pre-existing and out of scope for this
  finding, but it is the other way the total can be stale.
