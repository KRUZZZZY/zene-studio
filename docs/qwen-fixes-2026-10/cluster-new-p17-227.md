ALREADY-FIXED

new-p17-227: ALREADY-FIXED

## Finding

"One automation clip uses the first target's latency for every target": latency was said to be computed from
`firstObject()` and stored once on the clip, so a clip driving parameters at different upstream latencies reads
at least one of them at the wrong time. Suggested fix: per-target compensation, *or* prevent a clip from driving
targets that need different compensation.

## Decision: ALREADY-FIXED on this branch (the second suggested fix is in place)

Commit `8308c28836` ("fix: reject mixed-latency automation clips (5492)") is an ancestor of this branch
(`git merge-base --is-ancestor 8308c28836 HEAD` -> ANC=0). Before it, `sharedTargetLatency` used
`targets.front()` and returned 0 (uncompensated) for mixed targets; since it, a clip whose live targets disagree
is marked incompatible and is rejected by every automation application path:

- `src/core/AutomationLatency.cpp:134-148` - `sharedTargetLatency()` walks **every** live target through
  `upstreamFrames()`; the first disagreement returns `IncompatibleTargetLatencies` (-1). No `firstObject()`
  remains in this file.
- `src/core/AutomationLatency.cpp:284-287` - `refreshClips()` stamps that value per clip into the inactive bank
  from a mutex-held `objectsSnapshot()` copy, then publishes the bank once.
- `include/AutomationLatency.h:48,62` - the contract: a negative clip latency marks incompatible target timing;
  consumers must skip that whole clip.
- Consumers that honour it (all automation application paths found by searching `readTime(`, `shiftBlock(`,
  `latencyFrames(`):
  - absolute per-tick values: `src/core/TrackContainer.cpp:563` (`collectAutomatedValues`, `continue` on < 0);
  - relative per-tick values: `src/core/TrackContainer.cpp:468` (`applyRelativeClips`);
  - sample-accurate ramps: `src/core/Song.cpp:1672` (`buildAutomationRamps`);
  - pattern-store automation goes through `TrackContainer::fillAutomatedValues` (`src/core/PatternStore.cpp:247`),
    i.e. the same `collectAutomatedValues` check.
- `shiftBlock()`/`readTime()` (`src/core/AutomationLatency.cpp:330,344`) only shift for `frames > 0`, so the -1
  marker never becomes a shift.

The clip is therefore never read at one shared time for targets that need different compensation; it resumes
as soon as its targets agree again (or compensation is off, where every clip's latency is 0).

## Regression coverage (existing, added by 8308c28836)

`tests/src/core/W3EngineTest.cpp:340` `W3EngineTest::mixedLatencyTargetsAreRejectedUntilCompatible` builds one
clip with a 64-frame target (after a latent device) and a 0-frame target (the latent device itself), enables
compensation and asserts that the absolute, relative and sample-accurate paths all leave both targets untouched;
after removing the 0-frame target and refreshing, the clip reads 64 frames and drives its remaining target again.
No product code is changed by this job. To prove the existing test guards this exact bug, I temporarily restored
the pre-8308c28836 body of `sharedTargetLatency` (first target's latency; mixed targets fall back to 0, i.e. the
clip is still applied to every target at one read time), ran the test (red), re-applied the fix as a patch and
ran it again (green). `git diff --stat -- src/` was empty afterwards.

## Commands (this session)

- `cmake --build build --target help > logs/targets.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target zene W3EngineTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R W3EngineTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=0
  ("100% tests passed out of 1")
- `cd build/tests && ./W3EngineTest mixedLatencyTargetsAreRejectedUntilCompatible > logs/test-2.log 2>&1; echo EXIT=$?`
  -> EXIT=0 (`PASS   : W3EngineTest::mixedLatencyTargetsAreRejectedUntilCompatible()`,
  `Totals: 3 passed, 0 failed, 0 skipped`)

Red/green proof (temporary revert of the fix in `src/core/AutomationLatency.cpp`; `logs/fix.patch` holds the fix
as a forward patch, made with `git diff -R -- src/core/AutomationLatency.cpp > logs/fix.patch` on the reverted tree):

- `cmake --build build --target zene W3EngineTest -j4 > logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ./W3EngineTest mixedLatencyTargetsAreRejectedUntilCompatible > logs/test-3.log 2>&1; echo EXIT=$?`
  -> **EXIT=1**: `FAIL!  : W3EngineTest::mixedLatencyTargetsAreRejectedUntilCompatible() 'absoluteRejected' returned FALSE.`
  `Loc: [../../tests/src/core/W3EngineTest.cpp(388)]`, `Totals: 2 passed, 1 failed, 0 skipped`
- `git apply logs/fix.patch; echo EXIT=$?` -> EXIT=0; `git diff --stat -- src/` -> empty
- `cmake --build build --target zene W3EngineTest -j4 > logs/build-3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ./W3EngineTest mixedLatencyTargetsAreRejectedUntilCompatible > logs/test-4.log 2>&1; echo EXIT=$?`
  -> **EXIT=0**: `PASS   : W3EngineTest::mixedLatencyTargetsAreRejectedUntilCompatible()`, `Totals: 3 passed, 0 failed, 0 skipped`
- `cd build/tests && ctest -R W3EngineTest --output-on-failure > logs/test-5.log 2>&1; echo EXIT=$?` -> EXIT=0 (1/1 passed)

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?`
-> EXIT=0, every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity, file-length), `RESULT: PASS`.

`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-227.r1/logs`.

## Self-check

- **Red without the fix, green with it:** with the pre-fix `sharedTargetLatency` restored the test exited 1, failing
  on `absoluteRejected` (W3EngineTest.cpp:388) - the clip was applied to both mixed-latency targets; with the fix
  re-applied it exited 0 (logs/test-3.log, logs/test-4.log; commands above).
- **Deterministic:** no clock, sleep or thread. It drives `AutomationLatency::setEnabled(true)`/`refresh()`
  synchronously on the test thread, uses fixed injected latencies (`partd::LatentDelayEffect(&chain, 64)`, channel
  input latency 0), reads `Song::automatedValuesAt(TimePos(0))` directly and calls `buildAutomationRamps(..., TimePos(0), 256, 0)`
  with an explicit `incrementPeriodCounter()`; no audio engine period is awaited.
- **At the cause and complete:** no product change in this job. The existing fix is at the cause
  (`sharedTargetLatency`, AutomationLatency.cpp:136-148), and every consumer of a clip's latency was checked:
  `collectAutomatedValues` (TrackContainer.cpp:563), `applyRelativeClips` (TrackContainer.cpp:468),
  `buildAutomationRamps` (Song.cpp:1672), pattern store via `TrackContainer::fillAutomatedValues`
  (PatternStore.cpp:247); `readTime`/`shiftBlock` (AutomationLatency.cpp:330,344) and `compensatedClips`
  (AutomationLatency.cpp:312) treat <= 0 as no shift, so -1 never becomes a shift or a count.
- **No collateral damage:** nothing in product code changed (`git diff --stat -- src/` empty; the commit adds only this
  report). With compensation off, `sharedTargetLatency` returns 0 for every clip (AutomationLatency.cpp:138), so old
  projects (which load with compensation off, AutomationLatency.cpp:376) render exactly as before.
- **ALREADY-FIXED evidence:** `src/core/AutomationLatency.cpp:136-148` (every target checked, mixed -> -1),
  `include/AutomationLatency.h:48,62` (contract: negative latency = skip the whole clip), consumers above; fixing
  commit `8308c28836` is an ancestor of HEAD (`git merge-base --is-ancestor` exit 0).

Delegation: Haiku (2 starts) built `zene` + `W3EngineTest`, ran the green ctest/single-function runs, then the
red run on the temporarily reverted source, the `git apply` restore and the green re-run (I verified every quoted
FAIL/PASS/Totals line and the clean `src/` in the logs and `git status`). Sonnet and DeepSeek were not used: there
was no fix or new test to write, since the diagnosis showed the bug already fixed.
