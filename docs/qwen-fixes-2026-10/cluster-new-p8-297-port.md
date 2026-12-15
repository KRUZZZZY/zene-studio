FIXED

# Cluster new-p8-297-port: comp slip rendering silently ignores spans after the first 32

## Decision: REAL, fixed

Evidence on this branch before the fix:

| Where | What |
| --- | --- |
| `include/CompSlip.h:108` (pre-fix) | `CompSlipReaders::MaxSpans = 32` and a fixed `std::array<Span, MaxSpans>` at `:147`. |
| `src/core/CompSlip.cpp:153` (pre-fix) | `addSpan()` returned at once when `m_spanCount >= MaxSpans`, silently dropping the 33rd and later slipped span; it then played at its own place (unslipped). |
| `src/core/SamplePlayHandle.cpp:634` | The handle's only comp-slip construction: `CompSlipReaders::create(comp, *clip, m_window.sourceIn, fpt)` in `snapshotComp()`. |
| `src/core/SamplePlayHandle.cpp:1010` | The only render caller: `m_compSlip->render(...)` in `renderResampled()`, before the comp gate. |
| `include/TakeLane.h:169` | Authoring allows `MaxCompositeSpansPerLane = 256` spans per lane, and no path bounds the number of slipped spans on a lane at 32, so an in-budget comp hits the cap. |
| `src/core/TakeLanePersistence.cpp:146-163,191-192` | `loadSettings()` keeps every segment of a loaded composite (legacy over-budget composites load unchanged, by the contract proven in `cluster-new-p14-332`), so a loaded comp can carry far more than 32 slipped spans as well. |

This is the sibling cap left noted in `docs/qwen-fixes-2026-10/cluster-new-p14-332.md` ("Other findings"): the gate window there was fixed, the slipped-read cap was not.

## Fix

- `include/CompSlip.h`: `MaxSpans` and the fixed span array are gone. The spans live in a `std::vector<Span>` (`:148`), sized from the composite; `spanCount()` (`:125`) returns its size.
- `src/core/CompSlip.cpp`: `create()` reserves the vector once from `comp.segments().size()` (`:128`) — the place that already allocates the readers object itself. `addSpan()` now appends every span (`:162`) instead of returning at 32. The empty check uses `m_spans.empty()` (`:138`); `copySpans()` iterates `spanCount()` (`:228`).
- Nothing else changed: span order (composite segment order), frame conversion (`framesFromTicks`), and reader assignment (`readerFor`, first four distinct slips) are untouched, so a comp with at most 32 slipped spans stores exactly the spans it stored before. `MaxReaders = 4` stays: it is the header's stated bound ("a further slip plays unslipped", `include/CompSlip.h:91`), each reader is a resampler playing every period, and this finding is about the span count, not the distinct-slip count.
- Why a vector and not the gate's refill window: unlike the slab-allocated play handle's inline gate array, `CompSlipReaders` is already a heap object allocated in `create()` (`include/CompSlip.h`, Threading paragraph: "create() runs where the handle is constructed (it allocates the readers...)"). A refill window would also read the model mid-render, where `render()` replays each period once per reader. A snapshot vector preserves the snapshot semantics for every composite size, in-budget or legacy.

### Realtime, undo, commands

- `render()` and `copySpans()` only read the finished vector: no allocation, lock, logging or model access was added to the audio thread. The one allocation is the reserve in `create()`, beside the readers allocation that already ran there. Destruction is unchanged: a handle with `m_compSlip` set owns heap-backed state (`include/SamplePlayHandle.h:133-136`), so the existing retire-on-realtime-disposal path frees the readers (and now the vector inside them) off the render path.
- No control command was added or changed, no save/load path changed, and no undo surface exists here: the spans are a construction-time snapshot of the composite, as before.
- Local TSan does not run on this box; the concurrency argument is the snapshot one above (the vector is written only in `create()` before the handle plays, and read-only afterwards).

## Regression tests (new)

| Test | What it proves |
| --- | --- |
| `TakeLaneCompPlaybackTest::everySlippedSpanReadsSlippedPastTheFirstThirtyTwo` (`tests/src/tracks/TakeLaneCompPlaybackTest.cpp:507`) | End-to-end through the real `SamplePlayHandle`: 80 parts alternating slipped-by-half-the-take (even parts, 40 slipped spans) and unslipped. A step take (0.5 then 0.25) makes the read visible: slipped parts must measure 0.25. The 32nd slipped span (part 62), the 33rd (part 64) and the 40th (part 78) must all read 0.25; the unslipped part 65 must read 0.5. |
| `CompSlipNonFiniteScaleTest::everySlippedSpanOfALoadedCompositeIsKept` (`tests/src/core/CompSlipNonFiniteScaleTest.cpp:104`) | Direct: a composite loaded through `loadSettings()` (600 one-tick parts alternating slipped/unslipped on the clip's lane) keeps all 300 slipped spans, not 32. |

Test matrix: normal path = the existing slipped/comp slots in both files pass unchanged (family below); failure/exhaustion = spans 33+ above; reconfiguration = the loaded-composite test goes through `loadSettings()`, which is untouched, and authoring refusals at the 256 budget pass unchanged in the family; audio thread = `render()` reads only, and the family's allocation-free render slots pass; platforms = standard C++20 (`std::vector`), no Qt-6-only API. No wall clock, sleep, thread or audio device in either test: constant-level synthetic takes, a fixed rate, and offline rendering through the real handle.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-297-port.r2/logs`. All ctest runs are from `build/tests`.

| Step | Command | Exit |
| --- | --- | ---: |
| RED build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-1-red.log`) | 0 |
| RED test | `ctest -R '^(TakeLaneCompPlaybackTest\|CompSlipNonFiniteScaleTest)$' --output-on-failure` (`test-1-red.log`): `SLIPPED_SPAN_EVIDENCE span32(part62)=0.2500 span33(part64)=0.5000 span40(part78)=0.5000` and FAIL at `TakeLaneCompPlaybackTest.cpp(533)` | 8 |
| RED test (loaded, first form) | same ctest (`test-1-red.log`): `spanCount()` actual 32, expected 112 in that draft | 8 |
| RED build/test (loaded, 600 parts) | `cmake --build build --target CompSlipNonFiniteScaleTest -j4` (`build-2-red.log`) then `ctest -R '^CompSlipNonFiniteScaleTest$' --output-on-failure` (`test-2-red.log`): actual `readers->spanCount()` 32, expected 300, at `CompSlipNonFiniteScaleTest.cpp(132)` | 0 / 8 |
| GREEN build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-3-green.log`) | 0 |
| GREEN test | `ctest -R '^(TakeLaneCompPlaybackTest\|CompSlipNonFiniteScaleTest)$' --output-on-failure` (`test-3-green.log`): 2/2 passed | 0 |
| Family (first) | `ctest -R 'TakeLane\|FrozenTake\|ClipOffsetFade\|ClipFades\|SampleClipWindow\|RangeEdits\|LanesUpconvert\|RecordingPass\|W3Engine\|ClipConsolidate\|SamplePlayHandle\|CompSlip' --output-on-failure` (`test-4-family.log`): 18 Not Run (executables not yet built), the 2 above passed | 8 |
| Family build | `cmake --build build --target zene ClipFadesRenderTest ClipOffsetFadeTest ClipOffsetFadePairTest FrozenTakeHandoffTest FrozenTakeRoundTwoTest FrozenTakeCapacityTest FrozenTakeWindowBoundsTest TakeLaneCompTest TakeLaneTest LanesUpconvertTest RecordingPassTest ClipConsolidateTest RangeEditsTest SamplePlayHandleRetireTest W3EngineTest TakeLanesPanelTest SampleClipWindowTest SampleClipWindowRemainderTest -j4` (`build-4-family.log`) | 0 |
| Family test | same family ctest (`test-5-family.log`): 20/20 passed | 0 |
| 4b reverse | `git diff -- include/CompSlip.h src/core/CompSlip.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-5-proof-red.log`) | 0 |
| 4b RED test | `ctest -R '^(TakeLaneCompPlaybackTest\|CompSlipNonFiniteScaleTest)$' --output-on-failure` (`test-6-proof-red.log`): both new slots FAIL, `span33(part64)=0.5000`, `spanCount()` 32 vs 300 | 8 |
| 4b reapply | `git apply .../logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene TakeLaneCompPlaybackTest CompSlipNonFiniteScaleTest -j4` (`build-6-proof-green.log`) | 0 |
| 4b GREEN test | same ctest (`test-7-proof-green.log`): 2/2 passed | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`feature-check.log`, rerun as `feature-check-2.log` after the registration lines): RESULT PASS, all eight gates PASS | 0 |

## Registration

- `include/CompSlip.h` (`tests/fork-sources.txt:1165`), `src/core/CompSlip.cpp` (`:1787`) and `tests/src/core/CompSlipNonFiniteScaleTest.cpp` (`:833`) were already registered; no new product file was created.
- Reason lines in `tests/upstream-modifications.txt` (appended at the end, file still ends with a newline): one each for `include/CompSlip.h`, `src/core/CompSlip.cpp`, `tests/src/core/CompSlipNonFiniteScaleTest.cpp` and `tests/src/tracks/TakeLaneCompPlaybackTest.cpp`, naming cluster new-p8-297-port.

## Self-check

`submit-check-1.log` (before commit) reported FAIL only for commits, clean tree and tests-added — all three are the not-yet-committed state — PASS for the report and `feature_check.py`, and the five ASK items below.

- **Fails without the fix, passes with it.** 4b proof: `git diff -- include/CompSlip.h src/core/CompSlip.cpp > logs/fix.patch && git apply -R logs/fix.patch` exited 0; rebuild exited 0 (`build-5-proof-red.log`); `ctest -R '^(TakeLaneCompPlaybackTest|CompSlipNonFiniteScaleTest)$' --output-on-failure` exited **8** (`test-6-proof-red.log`: `span33(part64)=0.5000`, `spanCount()` 32 vs 300). `git apply logs/fix.patch` exited 0; rebuild exited 0 (`build-6-proof-green.log`); the same ctest exited **0** (`test-7-proof-green.log`, 2/2). The original RED runs before any fix gave the same failures (`test-1-red.log`, `test-2-red.log`, exit 8).
- **Deterministic.** No wall clock, sleep, thread or audio device. The audio test renders offline through the real `SamplePlayHandle` in fixed 512-frame blocks (`render()` helper), with a synthetic step take (0.5 for the first second, 0.25 after) at the engine's fixed rate `m_rate`, and a composite built through the model's own `selectSegment()` API. The loaded-composite test injects its composite through `loadSettings()` from an in-memory `QDomDocument` and calls `CompSlipReaders::create()` with a fixed scale (100.0). The only injected values are those fixed levels/scales.
- **At the cause and complete.** The cause is the storage cap in `CompSlipReaders` itself (`include/CompSlip.h` pre-fix `:108`/`:147`, `src/core/CompSlip.cpp` pre-fix `:153`), so the fix changes that storage, not a caller. Checked siblings: the only construction caller is `SamplePlayHandle::snapshotComp` (`src/core/SamplePlayHandle.cpp:634`) and the only render caller is `renderResampled` (`:1010`), both unchanged and exercised by the audio test; `prepareConverterMode`/`adopt`/`discard` touch only the readers, which are unchanged (family includes `SamplePlayHandleRetireTest`, easing the heap-free path, and it passes); offline renders (consolidate/freeze) use the same handle and `ClipConsolidateTest` passes in the family; the comp gate's `CompSpanWindow` in the same header is a different span list (gate runs, refilled) and is untouched; authoring budgets and refusals in `TakeLane` are untouched and their tests pass; an fff search for `MaxSpans`/`m_spanCount` after the fix finds only historical docs, no other user of the removed constant. The one remaining bound, `MaxReaders = 4` distinct slips, is the header's stated contract (`include/CompSlip.h:91`) and is listed under Other findings.
- **No collateral damage.** No load, save or journal path changed (`TakeLanePersistence.cpp` untouched; the loaded-composite test loads through it unchanged and `TakeLaneTest` passes in the family). No limit was added — the 32 cap was removed, and the vector is sized from the composite that legitimately exists, so in-budget comps (at most 256 spans per lane) and legacy over-budget comps are both fully kept; nothing that legitimately exceeds a remaining bound is newly rejected (the 4-reader bound predates this change and is unchanged). For composites with at most 32 slipped spans the stored spans (order, frames, reader assignment) are identical to before, and the full family (20/20, `test-5-family.log` exit 0) passes.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED, on the RED evidence above (`span33=0.5000`, `spanCount()=32` before the fix; `feature-check-2.log` RESULT PASS after it).

## Other findings

- The distinct-slip bound remains as documented: `MaxReaders = 4` (`include/CompSlip.h:108`), so a fifth distinct slip on one lane plays unslipped. It is stated in the header as a bound (each reader is a per-period resampler read), unlike the silent 32-span cut, and is outside this finding.
