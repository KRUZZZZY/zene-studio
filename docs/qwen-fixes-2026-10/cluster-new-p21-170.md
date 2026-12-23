FIXED

## Verdict

REAL bug, fixed. `FlexEnvelope::cancelRelease` discarded its intra-block `delay`
(`UNUSED(delay)` at pre-fix `plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:115-117`)
and applied the cancellation at registration time: a pending release was cleared
synchronously and an already-released EG jumped back to sustain immediately. The contract
in `plugins/SfzPlayer/sfizz/src/sfizz/modulations/ModGenerator.h` is "`delay` the frame
time when it happens", and the live caller
`plugins/SfzPlayer/sfizz/src/sfizz/Voice.cpp:696` forwards a real offset via
`ModMatrix::cancelRelease` (`ModMatrix.cpp:284-293`) when the sustain pedal re-presses.
By contrast `FlexEnvelope::release` already honoured its delay by storing a countdown, so
only the cancel path lacked the machinery.

## Fix

- `plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp:53` — plain counter
  `currentFramesUntilCancel_` in `Impl`, mirroring `currentFramesUntilRelease_`
  (no allocation, locking or logging on the audio path).
- `FlexEnvelope.cpp:124-141` — `cancelRelease(delay)` keeps the original no-op guard,
  applies immediately for `delay == 0` while first clearing any pending cancel timer
  (`:128-134`), and otherwise stores the countdown. `Impl::applyCancelRelease()`
  (`:143-154`) always clears a pending release and, if already released, returns the EG to
  sustain freezing `stageTargetLevel_` from `currentLevel_`.
- `FlexEnvelope.cpp:117-122` — `release()` no longer clears a pending cancel timer: both
  countdowns stay live so `Impl::process` executes whichever event falls earlier, with the
  existing same-frame cancel-before-release tie rule (`:220-229`, `:258-262`). Only
  `configure()`/`start()` (`:90-91`, `:106-107`) clear both timers.
- `FlexEnvelope.cpp:220-223,261-262,291-292` — `Impl::process` fires the cancel at its
  frame before the release check, limits each segment to the cancel and release points,
  and counts both counters down by the frames done.
- Sibling fixed the same way (same Voice/ModMatrix call reaches it):
  `plugins/SfzPlayer/sfizz/src/sfizz/ADSREnvelope.h:120` adds `cancelReleaseDelay`;
  `ADSREnvelope.cpp:102-108` fires it before a same-frame release, `:121-124` limits
  segments to the cancel point, `:200-201` counts it down, and `cancelRelease`
  (`:223-235`) is immediate only for `delay <= 0` and clears any pending cancel timer.
  `ADSREnvelope.cpp:216-221` — `startRelease()` no longer clears a pending cancel timer;
  both countdowns stay live. `reset()` (`:49-51`) clears both.
- No change needed in `modulations/sources/FlexEnvelope.cpp:70-87` or
  `modulations/sources/ADSREnvelope.cpp:99-110`: both already forward `delay` faithfully.

## Regression test

Extended `tests/src/plugins/SfzFlexEnvelopeZeroStageTest.cpp` (existing target,
`tests/CMakeLists.txt`, ctest target `SfzFlexEnvelopeZeroStageTest`) with deterministic
direct-`process()`/`getBlock()` cases on fixed 64-frame blocks (no sleeps/wall clock).
Round-2 cases: Flex delayed cancel while released, Flex pending `release(16)`/
`cancelRelease(48)`, Flex `release(48)`/`cancelRelease(16)`, Flex no-op + zero-delay, Flex
retrigger clears scheduled cancel, and the three ADSR equivalents plus ADSR zero-delay.
Round-3 cases added for the diagnostic checkpoint:
- `flexLaterReleaseDoesNotDiscardPendingCancel` and
  `adsrLaterReleaseDoesNotDiscardPendingCancel`: release-then-cancel-then-later-release,
  verifying the earlier cancel frame still controls output and the later release never
  fires.
- `flexCancelWhileReleasedThenLaterRelease` and
  `adsrCancelWhileReleasedThenLaterRelease`: cancelling while released followed by a later
  release, verifying the earlier cancel frame returns the envelope to sustain and discards
  the later release.
- `flexZeroDelayCancelClearsPendingCancel`: `cancelRelease(0)` clears a pending cancel
  timer before applying the immediate cancel.

## Commands and EXIT codes (logs in .../new-p21-170.r3/logs)

- RED before product fix: `cmake --build build --target SfzFlexEnvelopeZeroStageTest -j4`
  (`build-1-red.log`) — EXIT=0; `ctest -R SfzFlexEnvelopeZeroStageTest --output-on-failure`
  from `build/tests` (`test-1-red.log`) — EXIT=8 (the four new release-then-cancel /
  cancel-while-released cases fail; 15 passed, 4 failed).
- GREEN: `cmake --build build --target SfzFlexEnvelopeZeroStageTest zene -j4`
  (`build-2-green.log`) — EXIT=0; `ctest -R SfzFlexEnvelopeZeroStageTest --output-on-failure`
  (`test-2-green.log`) — EXIT=0 (1/1 passed).
- Family: `cmake --build build --target <Sfz test targets> -j4` (`build-3-family.log`
  first included the non-target name `SfzRenderThreadGate` and exited 2 after building the
  valid targets; `build-3b-family.log` with the 12 valid targets) — EXIT=0;
  `ctest -R Sfz --output-on-failure` (`test-3-family.log`) — EXIT=0 (14/14 passed).
- Negative control (procedure 4b): `git diff -- plugins/SfzPlayer/sfizz/src/sfizz/FlexEnvelope.cpp plugins/SfzPlayer/sfizz/src/sfizz/ADSREnvelope.cpp > .../logs/fix.patch`
  — EXIT=0; `git apply -R .../logs/fix.patch` — EXIT=0; rebuild
  `SfzFlexEnvelopeZeroStageTest` (`build-4-negative.log`) — EXIT=0;
  `ctest -R SfzFlexEnvelopeZeroStageTest --output-on-failure` (`test-4-negative.log`) —
  EXIT=8 (the four new cases fail); `git apply .../logs/fix.patch` — EXIT=0; rebuild
  `SfzFlexEnvelopeZeroStageTest zene` (`build-5-reapply.log`) — EXIT=0;
  `ctest -R SfzFlexEnvelopeZeroStageTest --output-on-failure` (`test-5-reapply.log`) —
  EXIT=0 (passes with the fix).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-170`
  (`feature-check-1.log`) — EXIT=0, RESULT: PASS (all 8 gates).

## Self-check

- Regression test fails without / passes with the fix: negative control above — product
  fix reverted (`git apply -R`, EXIT=0), rebuild EXIT=0, ctest EXIT=8
  (`test-4-negative.log`, the 4 new release-then-cancel / cancel-while-released cases
  fail); fix reapplied (`git apply`, EXIT=0), rebuild EXIT=0, ctest EXIT=0
  (`test-5-reapply.log`).
- Deterministic, no wall-clock/sleeps/races: the tests drive `process()`/`getBlock()`
  directly on fixed 64-frame buffers with injected frame delays (16, 32, 48) and assert on
  the returned samples; the seam is the envelopes' own public API.
- At the cause and complete: every caller/sibling checked — Voice.cpp:696 →
  ModMatrix::cancelRelease → Flex/ADSR sources (both already forward `delay`), and both
  envelope implementations fixed consistently. Round-3 checkpoint: both release and cancel
  countdowns are kept in `release()` / `startRelease()`; `process()` / `getBlockInternal()`
  execute the earlier frame with cancel-before-release on ties; only configure/reset/start
  clear both timers; immediate `cancelRelease(0)` clears any pending cancel timer. Ordering
  (release-before-cancel, cancel-before-release, tie, release-then-cancel-then-later-release,
  cancel-while-released-then-later-release, zero delay, no-op, retrigger) is covered by
  tests above.
- No collateral damage: no saved-data/format change; no new limit or check was added — the
  only guards are the pre-existing ones, so no legitimate caller can be rejected by them.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — verdict is FIXED (real bug,
  `UNUSED(delay)` at pre-fix FlexEnvelope.cpp:115-117).
- Realtime/audio thread: the fix adds only integer/optional counters in `Impl`
  (`FlexEnvelope.cpp:52-53`) and `ADSREnvelope` (`ADSREnvelope.h:119-120`), decremented in
  the existing per-frame loops — no allocation, mutex, logging or Qt calls. Local TSan does
  not run on this box; race reasoning: both counters are written only by the same
  event-registration/process path that already accessed `currentFramesUntilRelease_`, so
  no new cross-thread state is introduced.
- Registration: no new product file; the three changed product files are vendored sfizz
  sources already listed in `tests/upstream-modifications.txt`; the test file is already
  registered. The `fork-sources`, `all-sources-reproduce` and `no-upstream-regression`
  gates PASS.
- Complexity/file length: gate PASS ("no new item in your files"); new test functions are
  small single-purpose cases and helpers.
- Saved data/projects: no serialization, opcode or parameter change; envelope descriptions
  are untouched, so old projects load as before. `delay == 0` keeps the previous immediate
  cancel behaviour and now clears any pending cancel timer.
- Scope/siblings: ADSR sibling fixed identically; `ModMatrix`, both modulation sources and
  Voice needed no change (they already forward the delay). No control commands added.
- Undo/transport/recording files untouched (no `src/core/Song*` etc. changes), so no
  state-sequence artifact applies.

## Other findings

None. (Round-1 product patch was reapplied and committed in round 2; round 3 addressed the
diagnostic checkpoint on top of those commits.)
