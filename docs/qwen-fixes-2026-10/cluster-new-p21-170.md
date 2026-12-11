FIXED

## Verdict
REAL bug, fixed. `FlexEnvelope::cancelRelease` discarded its intra-block `delay`
(`UNUSED(delay)` at pre-fix `plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:115-117`)
and applied the cancellation at registration time: a pending release was cleared
synchronously (pre-fix lines 121-124) and an already-released EG jumped back to sustain
immediately (pre-fix lines 127-132). The contract in
`plugins/SfzPlayer/sfizz/src/sfizz/modulations/ModGenerator.h:59` is "`delay` the frame
time when it happens", and the live caller
`plugins/SfzPlayer/sfizz/src/sfizz/Voice.cpp:696` forwards a real offset via
`ModMatrix::cancelRelease` (`ModMatrix.cpp:284-293`) when the sustain pedal re-presses.
By contrast `FlexEnvelope::release` already honoured its delay by storing a countdown
(pre-fix `FlexEnvelope.cpp:109-112`), so only the cancel path lacked the machinery.

## Fix
- `plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:53` — new plain counter
  `currentFramesUntilCancel_` in `Impl`, mirroring `currentFramesUntilRelease_`
  (no allocation, locking or logging on the audio path).
- `FlexEnvelope.cpp:125-139` — `cancelRelease(delay)` keeps the original guards
  (no-op when neither pending nor released), applies immediately for `delay == 0`
  (byte-identical to the old behaviour), otherwise stores the countdown.
  `Impl::applyCancelRelease()` holds the old body: clear a still-pending release, else
  return a released EG to sustain freezing `stageTargetLevel_` from `currentLevel_`.
- `FlexEnvelope.cpp:220-223,261-262,291-292` — `Impl::process` fires the cancel at its
  frame before the release check (a tie cancels the pending release; a release point
  before the cancel point fires first and is then cancelled, per-frame), limits each
  segment to the cancel point, and counts both counters down by the frames done.
- `release()` and `start()`/`configure()` clear a still-pending cancel: a release
  registered after a cancel supersedes it, and a retrigger starts a fresh note
  (`start()` now also clears the stale released flag; the only caller,
  `modulations/sources/FlexEnvelope.cpp:40,47`, already called `configure()` first).
- Sibling fixed the same way (same Voice/ModMatrix call reaches it):
  `plugins/SfzPlayer/sfizz/src/sfizz/ADSREnvelope.h:120` adds `cancelReleaseDelay`;
  `ADSREnvelope.cpp:102-108` fires it before a same-frame release, `:121-124` limits
  segments to the cancel point, `:200-201` counts it down, and `cancelRelease`
  (`:224-238`) is immediate only for `delay <= 0`. `reset()`/`startRelease()` clear it.
- No change needed in `modulations/sources/FlexEnvelope.cpp:70-87` or
  `modulations/sources/ADSREnvelope.cpp:99-110`: both already forward `delay` faithfully.

## Regression test
Extended `tests/src/plugins/SfzFlexEnvelopeZeroStageTest.cpp` (existing target,
`tests/CMakeLists.txt:2365`) with deterministic direct-`process()` cases on fixed
64-frame blocks (no sleeps/wall clock): Flex delayed cancel while released, Flex
pending `release(16)`/`cancelRelease(48)`, Flex `release(48)`/`cancelRelease(16)`,
Flex no-op + zero-delay, Flex retrigger clears scheduled cancel, and the three ADSR
equivalents plus ADSR zero-delay. Assertions check frames before the cancel point
still follow the release ramp and frames from the cancel point hold the level frozen
at that frame.

## Commands and EXIT codes (logs in .../new-p21-170.r2/logs)
- `cmake --build build --target SfzFlexEnvelopeZeroStageTest -j4` (r2/build-1.log) — EXIT=0; then `ctest -R SfzFlexEnvelopeZeroStageTest` from `build/tests` (r2/test-1.log) — EXIT=8 (RED: 4 delayed-cancel cases fail, guards pass).
- `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-170.r1/logs/fix.patch` — EXIT=0 (reapplied the round-1 product patch; round 1 ended uncommitted).
- `cmake --build build --target SfzFlexEnvelopeZeroStageTest zene -j4` (r2/build-2.log) — EXIT=0; `ctest -R SfzFlexEnvelopeZeroStageTest` (r2/test-2.log) — EXIT=0 (GREEN).
- `cmake --build ... Sfz* family targets -j4` (r2/build-3.log) — EXIT=0; `ctest -R 'Sfz'` (r2/test-3.log) — EXIT=0 (13/13 passed).
- Negative control: `git diff -- <3 product files> > .../new-p21-170.r2/logs/fix.patch` — EXIT=0; `git apply -R .../fix.patch` — EXIT=0; rebuild SfzFlexEnvelopeZeroStageTest (r2/build-4.log) — EXIT=0; `ctest -R SfzFlexEnvelopeZeroStageTest` (r2/test-4.log) — EXIT=8 (fails without the fix). `git apply .../fix.patch` — EXIT=0; rebuild test+zene (r2/build-5.log) — EXIT=0; `ctest -R SfzFlexEnvelopeZeroStageTest` (r2/test-5.log) — EXIT=0 (passes with the fix).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-170` (r2/feature-check-1.log) — EXIT=0, RESULT: PASS (all 8 gates).

## Self-check
- Regression test fails without / passes with the fix: negative control above —
  product fix reverted (`git apply -R`, EXIT=0), rebuild EXIT=0, ctest EXIT=8
  (r2/test-4.log, the 4 delayed-cancel cases fail); fix reapplied (`git apply`,
  EXIT=0), rebuild EXIT=0, ctest EXIT=0 (r2/test-5.log).
- Deterministic, no wall-clock/sleeps/races: the tests drive `process()`/`getBlock()`
  directly on fixed 64-frame buffers with injected frame delays (32, 16, 48) and
  assert on the returned samples; the seam is the envelopes' own public API.
- At the cause and complete: every caller/sibling checked — Voice.cpp:696 →
  ModMatrix::cancelRelease → Flex/ADSR sources (both already forward `delay`), and
  both envelope implementations fixed identically; ordering (release-before-cancel,
  cancel-before-release, tie, zero delay, no-op, retrigger) covered by tests above.
- No collateral damage: no saved-data/format change (see below); no new limit or
  check was added — the only guards are the pre-existing ones, so no legitimate
  caller can be rejected by them.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — verdict is FIXED (real bug,
  `UNUSED(delay)` at pre-fix FlexEnvelope.cpp:115-117).
- Realtime/audio thread: the fix adds only integer/optional counters in `Impl`
  (`FlexEnvelope.cpp:53`) and `ADSREnvelope` (`ADSREnvelope.h:120`), decremented in
  the existing per-frame loops — no allocation, mutex, logging or Qt calls. Local
  TSan does not run on this box; race reasoning: both counters are written only by
  the same event-registration/process path that already accessed
  `currentFramesUntilRelease_`, so no new cross-thread state is introduced.
- Registration: no new product file; the three changed product files are vendored
  sfizz sources already listed in `tests/upstream-modifications.txt`; the test file
  is already registered. The `fork-sources` and `all-sources-reproduce` gates PASS.
- Complexity/file length: gate PASS ("no new item in your files"); new test helpers
  (`allNear`, `strictlyDecreasing`, rigs) are small single-loop functions.
- Saved data/projects: no serialization, opcode or parameter change; envelope
  descriptions are untouched, so old projects load as before. `delay == 0` keeps the
  exact previous immediate behaviour.
- Scope/siblings: ADSR sibling fixed identically; `ModMatrix`, both modulation
  sources and Voice needed no change (they already forward the delay). No control
  commands added.
- Undo/transport/recording files untouched (no `src/core/Song*` etc. changes), so no
  state-sequence artifact applies.

## Other findings
None. (Round-1 attempt was lost uncommitted; its product patch survived in the r1
log folder and was reapplied and re-verified this round.)
