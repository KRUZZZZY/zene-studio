ALREADY-FIXED

# Cluster new-p12-161: Multitap Echo initializes filters before its sample ratio

No product code is changed; this branch adds only this report. No build or test
was run (nothing to red/green: the defect is not present).

## The finding's premise vs. this branch

The finding says the controls' default low-pass shape fires `samplesChanged`
during `m_controls` construction and `lpSamplesChanged()` calls `updateFilters()`,
which reads `m_sampleRatio` before it is constructed (it is declared after
`m_controls`, `plugins/MultitapEcho/MultitapEcho.h:72` vs `:77`).

That call chain no longer exists:

- `plugins/MultitapEcho/MultitapEchoControls.cpp:139-148` - `lpSamplesChanged()`
  only stores `20 * 10^sample` into `m_effect->m_pendingLpFreq[i]` (an
  `std::atomic<float>` array, `MultitapEcho.h:68`, value-initialised and
  declared at `:67-68`, i.e. BEFORE `m_controls` at `:72`, so it is alive while
  the controls constructor runs). It does not call `updateFilters()` and does
  not read `m_sampleRatio`. `ampSamplesChanged()` (`:122-130`) likewise only
  stores into `m_pendingAmp`.
- `MultitapEchoControls.cpp:157-164` - `lengthChanged()` also only publishes pending values.
- `MultitapEchoControls.cpp:167-171` - `sampleRateChanged()` only writes `m_sampleRatio`
  (atomic); it is connected at `:55` and fires only on `AudioEngine::sampleRateChanged`,
  never from the constructor.
- `plugins/MultitapEcho/MultitapEcho.cpp:58-69` - the effect constructor initialises
  `m_sampleRatio` (`:63`) in the member-init list, and only then, in the body, calls
  `applyPendingControls()` (`:68`), the first reader of `m_sampleRatio` for filter
  coefficients (`:93`). So filter coefficients are computed after the ratio exists.
- `MultitapEcho.cpp:78-88` `updateFilters()` has a single caller, `MultitapEcho.cpp:142`
  inside `processImpl()` (post-construction, audio thread). Nothing under
  `plugins/MultitapEcho` calls it during construction.

## When it was fixed

`36bb0682a` ("Fix cluster new-p12-160 Multitap Echo race") replaced the
direct `m_effect->m_lpFreq[i] = ...; m_effect->updateFilters(begin, end)` in
`lpSamplesChanged()` (and `m_effect->updateFilters(0, len-1)` in `lengthChanged()`)
with the pending-atomic scheme above. The pre-fix `lpSamplesChanged()` is visible in
`evidence-1.log` (`git show 36bb0682a^:...`); it is an ancestor of HEAD:

    git merge-base --is-ancestor 36bb0682a HEAD   -> EXIT=0   (logs/evidence-1.log)

The only remaining copy of the old pattern is the frozen upstream baseline
`tests/reference/MultitapEcho/MultitapEchoControls.cpp:152,169,177`, which is not
product code (see `docs/qwen-fixes-2026-10/cluster-new-p12-162-port-port.md`).

## Regression test

None added: the defect cannot be reproduced on this line (no code path reads
`m_sampleRatio` before the member-init list finishes), so a test could not be shown
RED. The existing `MultitapEchoBoundsTest` (tests/CMakeLists.txt:5134) already
constructs the effect. Not run this session (unverified here).

## Self-check

- Regression test RED/GREEN: not applicable. Verdict is ALREADY-FIXED, no product change, so there is no reverted state to fail against. No test was added or run.
- Determinism: no test added, so no timing/sleeps/races involved.
- Cause and siblings: the cause (control callbacks calling `updateFilters()` that reads `m_sampleRatio`) is gone. `updateFilters()` has one caller, `plugins/MultitapEcho/MultitapEcho.cpp:142` in `processImpl()`; `ampSamplesChanged`, `lpSamplesChanged`, `lengthChanged` (`MultitapEchoControls.cpp:122-164`) only store pending atomics.
- Collateral damage: none, no product or saved-data code changed.
- ALREADY-FIXED proof: `MultitapEchoControls.cpp:139-148` and `MultitapEcho.cpp:58-69` (see above); fix commit `36bb0682a` is an ancestor of HEAD (EXIT=0, logs/evidence-1.log).
- Gates: `feature_check.py` EXIT=1 and could NOT run: it died in `base_listings` on `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, which the lane's bunny-guard refuses ("is not allowed in a Bunny lane", logs/gates.log). This is an environment block, not a gate result; no code gate was evaluated. Only a docs file is added, so no new function/file-length/registration items exist.

## Other findings

- Member order (`m_controls` before `m_sampleRatio`) is still fragile if someone
  re-adds a ratio read to a control callback; not a defect today.

Delegation: none - no build or test run was needed for an ALREADY-FIXED verdict, and the
checks were a handful of reads that were smaller than writing a request.
