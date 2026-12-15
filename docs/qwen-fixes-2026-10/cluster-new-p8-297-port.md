FIXED

# Cluster new-p8-297-port: comp slip rendering silently ignores spans after the first 32

## Decision: REAL, fixed

Evidence on the base (`c0482f9ec4`) before the fix:

| Where | What |
| --- | --- |
| `include/CompSlip.h:108` (base) | `CompSlipReaders::MaxSpans = 32` and a fixed `std::array<Span, MaxSpans>`. |
| `src/core/CompSlip.cpp:153` (base) | `addSpan()` returned at once when 32 spans were stored, silently dropping the 33rd and later slipped spans; they then played at their own place (unslipped). |
| `src/core/SamplePlayHandle.cpp:634` | The only comp-slip construction: `CompSlipReaders::create(comp, *clip, m_window.sourceIn, fpt)` in `snapshotComp()`, reached from handle construction in `src/tracks/SampleTrack.cpp:223` on the audio-thread scheduling path. |
| `src/core/SamplePlayHandle.cpp:1010` | The only render caller: `m_compSlip->render(...)` in `renderResampled()`, before the comp gate. |
| `include/TakeLane.h:169` | Authoring allows `MaxCompositeSpansPerLane = 256` spans per lane; no path bounds slipped spans at 32. |
| `src/core/TakeLanePersistence.cpp:146-163,191-192` | `loadSettings()` keeps every segment of a loaded composite (legacy over-budget composites load unchanged, per `cluster-new-p14-332`), so loaded comps can also exceed any fixed span window. |

Round history: the first attempt replaced the fixed array with a `std::vector` reserved in `create()`. Review sent it back: that reserve allocates on the audio thread during handle construction for every eligible nonempty composite, including composites with no slipped spans (measured: 2 allocations for scheduling a no-slip composite, `test-2-red.log` in the round-3 logs). This revision removes the vector entirely and adapts the gate's window design (`CompSpanWindow`, `include/CompSlip.h:49-79`) instead.

## Fix

- `include/CompSlip.h`: `MaxSpans = TakeLaneModel::MaxCompositeSpansPerLane` (`:117`, 256) as a fixed `std::array<Span, MaxSpans>` window (`:163`) with a window count (`:164`), a `hasMore` flag and the settled total (`:167`); `spanCount()` returns the settled total (`:135`), so it counts every qualifying span, not only those currently in the window. The refill context (model pointer, lane, clip start/end ticks, frames per tick) is stored at `:169-175`.
- `src/core/CompSlip.cpp`: `create()` first runs a no-allocation settle pass (`settleSlips`, `:75`, with `claimSettledSlip`, `:64`) over `comp.segments()`, using the same `framesFromTicks` guard as before (a span whose bounds do not convert is dropped before it claims a reader — the new-p16-342 non-finite behaviour is preserved, and its test passes unchanged). If the settled total is zero, `create()` returns nullptr having allocated nothing (`:173-175`). Only then does it allocate the pre-existing readers object, copy the settled slips (`:176-178`), store the refill context, `openReaders()`, and `fill(0)`.
- `fill(fromFrame)` (`:208`) refills the window with qualifying spans ending after `fromFrame`, in composite order, at most `MaxSpans`, setting `hasMore` when a further qualifying span exists. `spanFrames()` (`readerOf` is lookup-only; neither creates a reader) mirrors `CompSpanWindow::segmentFrames`. `refillIfShort(at, frames)` (`:229`) refills once per chunk when the chunk reaches past the window's last span. Refill reads `m_model->segments()` under the same change-guard contract the gate's refill relies on (`src/core/SamplePlayHandle.cpp:646-652`: every composite mutation takes the AudioEngine change guard, so the segment list cannot change mid-period; the model is owned by the clip's track).
- `render()` is restructured chunk-outer/reader-inner (`:279`): per `DEFAULT_BUFFER_SIZE` chunk it refills if short, then plays each reader (each reader still sees its own chunks in the same order, lockstep with the handle) and `copySpans()` copies that reader's window spans (`:299`). Nothing in `render()`, `fill()` or `refillIfShort()` allocates, frees, locks or logs: they index the fixed array and read the segment vector.
- `MaxReaders = 4` distinct slips stays: it is the header's stated bound ("a further slip plays unslipped"), each reader is a resampler playing every period, and this finding is about the span count. Span order, frame conversion and settle order (first four distinct slips, in composite order) are unchanged, so a comp with at most 256 qualifying slipped spans renders exactly as a full snapshot did.
- Destruction is unchanged: a handle with `m_compSlip` set owns heap-backed state (`include/SamplePlayHandle.h:133-136`), so the retire-on-realtime-disposal path frees the readers object off the render path. No control command, save/load path or undo surface changed.
- Local TSan does not run on this box. The concurrency argument is the gate's own: refill reads the composite on the audio thread exactly as `applyComp` already does for the gate window, under the period's change guard.

## Regression tests

| Test | What it proves |
| --- | --- |
| `TakeLaneCompPlaybackTest::everySlippedSpanReadsSlippedPastTheFirstThirtyTwo` (`:525`) | 40 authored slipped spans through the real handle: 32nd, 33rd and 40th read slipped (0.25), unslipped neighbour 0.5. On the base code: `span33=0.5000` (`test-8-original.log`). |
| `CompSlipNonFiniteScaleTest::everySlippedSpanOfALoadedCompositeIsKept` (`CompSlipNonFiniteScaleTest.cpp:104`) | A loaded composite of 600 parts keeps all 300 slipped spans in `spanCount()`. On the base: 32 vs 300. |
| `TakeLaneCompPlaybackTest::the257thSlippedSpanOfALoadedCompositeReadsSlipped` (`:564`) | Loaded over-budget behaviour: 513 parts, 257 slipped spans slipped by a third of the take. The 256th and 257th slipped spans read 0.25, the unslipped part between them 0.5, with **zero allocations and zero frees** across the render periods that cross the window refill (AllocationProbe armed from the 256th span's start, after warm-up periods). On the base: both measure 0.5000 (`test-8-original.log`). |
| `TakeLaneCompPlaybackTest::schedulingACompositeWithNoSlippedSpansDoesNotAllocate` (`:641`) | Real scheduling (`SampleTrack::play` under `RealtimeScope` + AllocationProbe) of a comped clip whose composite has a whole-clip unslipped segment: scheduled, 0 allocations, 0 frees. Self-validating control: a raw `::operator new(64)` in the probe window counts > 0. On the base it measured 1 allocation (the readers object, allocated before the empty check); on the round-2 vector code it measured 2 (object + reserve). |

Test matrix: normal path = existing slipped/comp slots in both files and the 20-test family pass; failure/exhaustion = spans 33/40, the refilled 257th span, and the settled 300 count; reconfiguration = loaded composites through the untouched `loadSettings()`, authoring refusals at 256 unchanged in the family; audio thread = the two AllocationProbe slots above plus the family's allocation-free render slots; platforms = standard C++20 (`std::array`), no Qt-6-only API. No wall clock, sleep, thread or audio device: constant-level synthetic takes at a fixed rate, offline rendering through the real handle, composites injected via `selectSegment()` or an in-memory `QDomDocument` through `loadSettings()`.

## Commands and exit codes (round 3)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-297-port.r3/logs`. All ctest runs are from `build/tests`. `build-1-red.log` (exit 2) was a sign-compare compile error in the new test lambda, fixed before `build-2-red.log`.

| Step | Command | Exit |
| --- | --- | ---: |
| RED (round-2 code) build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-2-red.log`) | 0 |
| RED (round-2 code) test | `ctest -R '^(TakeLaneCompPlaybackTest\|CompSlipNonFiniteScaleTest)$' --output-on-failure` (`test-1-red.log`): loaded behavioural slot passed on the vector code; scheduling slot failed at its (elided) control, fixed next | 8 |
| RED (round-2 code) test 2 | `ctest -R '^TakeLaneCompPlaybackTest$' --output-on-failure` (`test-2-red.log`): `scheduling...` Actual `tlAllocationCount` 2, expected 0 | 8 |
| GREEN build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-4-green.log`) | 0 |
| GREEN test | `ctest -R '^(TakeLaneCompPlaybackTest\|CompSlipNonFiniteScaleTest)$' --output-on-failure` (`test-3-green.log`): 2/2 | 0 |
| GREEN direct evidence | `./TakeLaneCompPlaybackTest the257th... scheduling... everySlippedSpan...` (`test-4-direct-green.log`): `LOADED_SLIP_EVIDENCE span256=0.2500 span257=0.2500 unslipped=0.5000 allocations=0 frees=0`, `SLIPPED_SPAN_EVIDENCE span33=0.2500 span40=0.2500` | 0 |
| Family build | `cmake --build build --target zene <18 family targets> -j4` (`build-5-family.log`) | 0 |
| Family test | `ctest -R 'TakeLane\|FrozenTake\|ClipOffsetFade\|ClipFades\|SampleClipWindow\|RangeEdits\|LanesUpconvert\|RecordingPass\|W3Engine\|ClipConsolidate\|SamplePlayHandle\|CompSlip' --output-on-failure` (`test-5-family.log`): 20/20 | 0 |
| 4b reverse (to round-2 code) | `git diff -- include/CompSlip.h src/core/CompSlip.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b RED build/test | rebuild (`build-6-proof-red.log` 0); same ctest (`test-6-proof-red.log`): `scheduling...` Actual allocations 2 | 0 / 8 |
| 4b reapply + GREEN | `git apply .../logs/fix.patch` (0); rebuild (`build-7-proof-green.log` 0); same ctest (`test-7-proof-green.log`): 2/2 (0) | 0 |
| Original-code (base) RED | `git checkout c0482f9ec4 -- include/CompSlip.h src/core/CompSlip.cpp`; rebuild (`build-8-original.log` 0); same ctest (`test-8-original.log`): span33=0.5000, span256/257=0.5000, `spanCount()` 32 vs 300, scheduling allocations 1 | 8 |
| Restore + GREEN | `git checkout HEAD -- include/CompSlip.h src/core/CompSlip.cpp && git apply .../logs/fix.patch` (0); rebuild (`build-9-restored-green.log` 0); same ctest (`test-9-restored-green.log`): 2/2 (0) | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`feature-check.log`): RESULT PASS, all eight gates PASS | 0 |

## Registration

- `include/CompSlip.h` (`tests/fork-sources.txt:1165`), `src/core/CompSlip.cpp` (`:1787`) and `tests/src/core/CompSlipNonFiniteScaleTest.cpp` (`:833`) were already registered; no new product file was created.
- The four reason lines appended at the end of `tests/upstream-modifications.txt` in round 2 (`:6683-6686`) were corrected in this round: they no longer claim a reserve or an off-audio-thread allocation; they describe the settle-then-allocate window design and name all four regression slots.

## Self-check

- **Fails without the fix, passes with it.** Three layers, all in the round-3 logs: (1) original base code (`c0482f9ec4`): rebuild exit 0, ctest exit **8** — span33 and span257 measure 0.5000 (unslipped), `spanCount()` 32 vs 300, scheduling allocations 1 (`test-8-original.log`). (2) Round-2 vector code restored by `git apply -R fix.patch` (exit 0): rebuild 0, ctest exit **8** — `schedulingACompositeWithNoSlippedSpansDoesNotAllocate` Actual allocations 2 vs 0 (`test-6-proof-red.log`). (3) With the window fix (`git apply fix.patch` exit 0): rebuild 0, ctest exit **0** (`test-7-proof-green.log`, reconfirmed after the base-code excursion in `test-9-restored-green.log`).
- **Deterministic.** No wall-clock timing, sleeps, threads or audio devices. Seams/injected values: constant-level synthetic takes (step and three-band) at the fixed rate `m_rate`; composites built through `selectSegment()` or injected as an in-memory `QDomDocument` through `loadSettings()`; offline rendering through the real `SamplePlayHandle` in fixed 512-frame periods; allocation measurement with the existing `AllocationProbe` (raw `::operator new` control proves the probe counts) armed only around the refill-crossing periods after warm-up, with the output vector pre-reserved so the test's own bookkeeping cannot allocate inside the window.
- **At the cause and complete.** The cause is `CompSlipReaders`' span storage, and the fix replaces exactly that: settle pass, fixed window, refill, chunk-outer render. Callers checked: construction only from `SamplePlayHandle::snapshotComp` (`SamplePlayHandle.cpp:634`, via `SampleTrack.cpp:223` scheduling), render only from `renderResampled` (`:1010`), converter prepare/adopt/discard unaffected (readers unchanged; `SamplePlayHandleRetireTest` passes in the family). Siblings checked: the gate's `CompSpanWindow` (same header, untouched, its refill contract reused); the round-2 loaded `spanCount()` test (still 300, now via the settled total); the non-finite-scale guard (settle uses the same `framesFromTicks` before claiming a reader; `CompSlipNonFiniteScaleTest` passes); offline renders use the same handle (`ClipConsolidateTest` in the family passes). An fff search confirms no remaining `reserve`/`push_back` span storage or `readerFor`/`addSpan` users in product code.
- **No collateral damage.** No load/save/journal path changed; `loadSettings()` is untouched and the loaded-composite tests load through it. No limit was added: the window (256) is a refillable cache, not a cap — settled totals above it (300) are counted and the 257th span renders. Composites with no qualifying span now allocate strictly less than before (nothing, instead of the readers object). For composites within the window the rendered spans are the same frames in the same order with the same reader assignment as a full snapshot; the 20-test family passes (exit 0, `test-5-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: verdict FIXED, on the three-layer RED/GREEN evidence above.

## Other findings

- The distinct-slip bound remains as documented: `MaxReaders = 4`, so a fifth distinct slip on one lane plays unslipped. It is stated in the header as a bound (each reader is a per-period resampler read), unlike the silent span cut, and is outside this finding.
