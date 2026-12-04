FIXED

# cluster new-p16-342: non-finite frame scale reaches `llround` (src/core/CompSlip.cpp)

## Verdict evidence (REAL)
- `src/core/CompSlip.cpp:111` (before the fix) rejected only `outputFramesPerTick <= 0.0`. NaN compares false against
  every ordering, so a NaN scale passed; +infinity passed too. `addSpan()` (old lines 143-144) then stored
  `static_cast<f_cnt_t>(std::llround(tick * scale))` - `f_cnt_t` is `std::uint64_t` (include/LmmsTypes.h:43), and the
  `llround` result of NaN/inf/out-of-range is unspecified.
- Sibling with the same defect: `CompSpanWindow::segmentFrames()` (old lines 62-63) converted the gate's runs with the same
  unchecked `llround`.
- The only production caller, `SamplePlayHandle::snapshotComp` (src/core/SamplePlayHandle.cpp:634), passes
  `Engine::framesPerTick(...)` unchecked, so `create()`'s own contract has to hold the check.

## Fix
One file-local helper `framesFromTicks()` (CompSlip.cpp, anonymous namespace): the product must be finite, >= 0 and
< 2^62 before it is rounded and converted. `create()` also refuses a non-finite scale up front; `addSpan()` computes both
bounds first and drops the span (before it claims a reader) when either is unusable; `segmentFrames()` uses the helper.
A finite sane scale behaves as before. No header change, no allocation/lock added (the helper is `noexcept`, pure math; `segmentFrames` is on the audio-thread refill path).

## Regression test
`tests/src/core/CompSlipNonFiniteScaleTest.cpp` (registered in tests/CMakeLists.txt, fork-sources.txt, all-sources.txt; CompSlip.cpp is
already in upstream-modifications.txt). It drives `CompSlipReaders::create` and `CompSpanWindow::fill` (code that exists on the base).
Cases: finite scale still builds 1 span/1 reader (control); NaN, +inf, -inf, 1e300 build no readers; gate window holds 1 run at a sane scale and 0 with NaN.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-342.r1/logs)
- RED (fix reverted via `git apply -R fix.patch`): `cmake --build build --target CompSlipNonFiniteScaleTest -j4` EXIT=0 (red-build-1.log);
  `cd build/tests && ctest -R CompSlipNonFiniteScaleTest --output-on-failure` EXIT=8 (red-test-1.log): FAIL aNonFiniteScaleBuildsNoReaders(nan),
  (+inf), anOutOfRangeProductBuildsNoReaders, theGateWindowHoldsNoRunForANonFiniteScale.
- GREEN (`git apply fix.patch`): build EXIT=0 (green-build-5.log); ctest EXIT=0, 1/1 passed (green-test-2.log).
- `cmake --build build --target zene -j4` EXIT=0 (green-build-zene.log).
- Family: built TakeLaneCompPlaybackTest, SamplePlayHandleRetireTest, TakeLaneCompTest, TakeLaneTest (all EXIT=0);
  `ctest -R "CompSlip|TakeLaneCompTest|TakeLaneTest|SamplePlayHandleRetire|TakeLaneCompPlayback"` EXIT=0, 5/5 passed (family-test-2.log).
- Gates: `feature_check.py` EXIT=0, RESULT: PASS, all 8 rows PASS (gates-3.log; the first two runs failed fork-sources/all-sources-reproduce because the new test was untracked/misplaced; fixed by sorted placement and `git add`).
- Not verified: TSan (not available locally); `-Wconversion` etc. beyond what the build showed.

## Self-check
- RED/GREEN: with the fix reverted the test FAILED (ctest EXIT=8, red-test-1.log); with it applied it PASSED (EXIT=0, green-test-2.log). Both builds exit 0, so the red is a behaviour failure, not a build failure.
- Deterministic: no clock, sleep, thread or race; fixed doubles (NaN, +-inf, 1e300, 100.0) injected straight into `create()`/`configure()`, a temp WAV fixture, offscreen engine.
- Complete: callers of `create()` = SamplePlayHandle.cpp:634 only; siblings of the same `llround` conversion in CompSlip.cpp (`addSpan`, `segmentFrames`) share one helper; `configure`/`setWhole` store values only. SamplePlayHandle.cpp:630 is listed under Other findings.
- No collateral: no saved data or project format touched; the check only rejects a scale that is non-finite, <= 0 (already rejected) or whose tick product is >= 2^62 or negative, which no real clip reaches (ticks are int, scale is frames per tick); a sane scale is covered by the control case and the 4 neighbouring tests.
- Verdict is REAL, so no ALREADY-FIXED/FALSE-POSITIVE reference is needed.
- Reachability: whether the engine can currently produce a NaN `framesPerTick` was not established; the fix is at the function's contract, which is what the finding asks.
- Realtime: no new allocation, lock, wait or logging; `create()` (control thread) and the helper only do arithmetic.
- Registration: new test in fork-sources.txt/all-sources.txt/CMakeLists; list files end with a newline.
- No control command added; no src/gui, Song*, *Record*, *Undo*, *Transport*, Take* or AudioEngine* file changed.

## Other findings
- `src/core/SamplePlayHandle.cpp:630` `setWhole(llround((end - start) * fpt))` has the same unchecked conversion for the audition path; not changed here.

Delegation: Haiku was unavailable. One DeepSeek call to build/run the new test was blocked by the build guard refusing reconfigure; I built and ran everything myself (building `zene` regenerated the tree).
