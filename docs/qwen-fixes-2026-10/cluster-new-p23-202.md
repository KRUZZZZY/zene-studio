FALSE-POSITIVE

# Cluster new-p23-202: OversamplingHelpers "drops sample-rate/passband updates on invalid stage counts"

**Verdict: FALSE-POSITIVE. No product change.** The behaviour the finding describes exists, and it is
the intended contract of `setup()`: a stage count outside `[0, MaxStages]` rejects the *whole*
configuration request, so the previous stages, sample rate and passband stay together as one
consistent set. That contract was decided and recorded by two accepted clusters on this same file
(new-p9-354, new-p10-282), is pinned by twelve regression cases that pass on this branch, and no
caller in the product can reach the path the finding describes.

## What the code does today

| Location | Evidence |
| --- | --- |
| `include/OversamplingHelpers.h:83` | `if (stages < 0 \|\| stages > MaxStages) { return; }` in `Upsampler::setup()`; the assignments and `reset()` follow at `:84-87`. |
| `include/OversamplingHelpers.h:189` | the same guard in `Downsampler::setup()` (`:190-193`). |
| `include/OversamplingHelpers.h:127` | `Upsampler::setStages()` guard (`:128-129`); `Downsampler::setStages()` at `:229` (`:230-231`). |
| `include/OversamplingHelpers.h:131-132` | `setSampleRate()` and `setPassband()` are unconditional, so a rate or passband change on its own is never dropped. |
| `include/OversamplingHelpers.h:54`, `:160` | `reset()` derives every half-band coefficient from `m_stages`, `m_sampleRate` and `m_passband` together, which is why the three fields are one configuration unit. |

## Why this is the intended contract, not a defect

1. **It was chosen by name, on this file, by accepted work.** `docs/qwen-fixes-2026-10/cluster-new-p10-282.md:5`:
   "An invalid request leaves the prior stages, sample rate, and passband unchanged."
   `docs/qwen-fixes-2026-10/cluster-new-p9-354.md:5`: "Both samplers now reject values outside
   `[0, MaxStages]` before changing configuration or resetting." Both are registered as deliberate
   fork modifications in `tests/upstream-modifications.txt:695` and `:2528`.
2. **The guard is the train's own accepted fix.** `git log -S 'stages > MaxStages' -- include/OversamplingHelpers.h`
   yields exactly one commit, `fb57261e58 Fix oversampling stage bounds (cluster new-p9-354)`. The
   finding re-reports the consequence of that fix, not an independent defect.
3. **Twelve existing cases pin it, and they are green here.** `tests/src/core/DeviceDspTestParts1.h:168-174`
   asserts both `getStages() == 2` *and* `getSampleRate() == 44100.f` after `setup(-1, 48000.f)` - the
   exact behaviour the finding calls a bug; the rest of that set (`:175-180`, `:181-187`, `:188-193`,
   `:194-198`, `:199-205`, `:206-211`, `:212-218`, `:219-229`) covers both classes and both entry
   points, and `tests/src/core/AudioResamplerRatioTest.cpp:505-517` and `:519-531` cover rejected
   `setStages()` after `setup(2, 48000.0f, 19000.0f)`. Both suites pass on this branch
   (`test-1.log`, EXIT=0, 2/2).
4. **No caller can reach the described path.** There are two product call sites:
   - `plugins/Console/Console.cpp:132` computes `std::clamp(m_controls.m_oversamplingModel.value(), 0, MaxStages)`
     before `setup()` at `:138-139`, and the samplers are `Upsampler<MaxStages>` with
     `MaxStages = 2` (`plugins/Console/Console.h:104`, `:112-113`).
   - `plugins/SlewDistortion/SlewDistortion.cpp:682` reads `m_oversamplingModel`, declared
     `IntModel(0, 0, SLEWDIST_MAX_OVERSAMPLE_STAGES, ...)` (`SlewDistortionControls.cpp:63`) with
     `SLEWDIST_MAX_OVERSAMPLE_STAGES = 5` (`SlewDistortionControls.h:35`), while the samplers are
     `Upsampler<SLEWDIST_MAX_OVERSAMPLE_STAGES>` / `Downsampler<...>` (`SlewDistortion.h:77-78`).
     The model range ends exactly at `MaxStages`.
   "A caller passes an out-of-range stages value together with a new sample rate" therefore has no
   instance in the tree. `tests/reference/SlewDistortion/` is a copy of the plug-in and carries the
   same bounded model.
5. **The `setStages()` half of the claim is vacuous.** `setStages(int)` has no rate or passband
   parameter (`include/OversamplingHelpers.h:125`), so on rejection there is nothing to apply, and a
   reset would only discard filter history - an audible click for no state change.

The state is internally consistent as it stands: rejecting the whole request leaves a configuration
whose coefficients match its fields (`include/OversamplingHelpers.h:54`).

## Why the suggested fix was not applied

The finding asks `setup()` to apply the rate and passband even when the stage count is rejected. That
reverses a contract two accepted clusters on this file established and that twelve tests pin, so
implementing it would mean editing another lane's assertions to claim the opposite. The job rules
forbid editing an existing check to accommodate a contract change, and forbid changing behaviour
outside the reported bug. The current contract is also the safer of the two: `reset()` designs every
coefficient from all three fields at once, so an all-or-nothing rejection keeps the object at its
last valid configuration instead of a mixture.

## Commands and exit codes

| Step | Exact command | Log | Exit |
| --- | --- | --- | --- |
| Build the two pinned test families (from the worktree root) | `cmake --build build --target DeviceDspTest AudioResamplerRatioTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/build-1.log 2>&1; echo EXIT=$?` | `logs/build-1.log` | `EXIT=0` |
| Run them (from `build/tests`) | `ctest -R 'DeviceDspTest\|AudioResamplerRatioTest' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/test-1.log 2>&1; echo EXIT=$?` | `logs/test-1.log` | `EXIT=0`, "100% tests passed out of 2" (`DeviceDspTest` 2.25 s) |
| Gate table, with this report present | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-202 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/gates-2.log 2>&1; echo EXIT=$? >> /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/gates-2.log` | `logs/gates-2.log` | `EXIT=0`; all eight rows `PASS` (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item in your files"), `RESULT: PASS` |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-202 new-p23-202 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/submit-1.log 2>&1; echo EXIT=$? >> /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-202.r1/logs/submit-1.log` | `logs/submit-1.log` | `EXIT=0`; five `PASS` rows and `RESULT: PASS - submit`, no `FAIL` |

The provenance of the guard was confirmed with
`git log --oneline -4 -S 'stages > MaxStages' -- include/OversamplingHelpers.h` (EXIT=0, one commit:
`fb57261e58 Fix oversampling stage bounds (cluster new-p9-354)`).

## Self-check

**ASK: the regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable, and stated plainly: the verdict is FALSE-POSITIVE, there is no product change, so no
reverse patch exists to apply and no RED run was produced. No test was added either - the branch
already carries twelve cases for this exact contract, and their GREEN run is `test-1.log` (EXIT=0,
2/2). `DeviceDspTest::upsamplerSetupRejectsNegativeStages` and
`downsamplerSetupRejectsStagesAboveMaximum` assert precisely the reported behaviour (stage count
rejected, sample rate stays 44100), so the reported behaviour is already locked in by the branch's
own tests.

**ASK: the test is deterministic.**
No test was added, so there is no new timing to defend. The suites that pin the contract are
value-driven `QTest` slots over fixed constants (44100/48000 Hz, 19000 Hz passband); they start no
thread, sleep nowhere and read no clock.

**ASK: the fix is at the cause and complete; every caller and sibling checked.**
There is no fix. What I checked: all four entry points (both classes x `setup`/`setStages`,
`include/OversamplingHelpers.h:83`, `:127`, `:189`, `:229`), the two single-field setters
(`:131-132`, `:233-234`), the coefficient design that couples the three fields (`:54`, `:160`), and
both product call sites (`plugins/Console/Console.cpp:130-141`, `plugins/SlewDistortion/SlewDistortion.cpp:679-690`)
plus the reference copy under `tests/reference/SlewDistortion/`. The callers are already consistent
with the contract: Console clamps to `MaxStages` before calling, and SlewDistortion's model range ends
at `MaxStages`.

**ASK: no collateral damage.**
Nothing under `src/`, `include/`, `plugins/` or `tests/` changed (the completion check's
`git diff --name-only` base..HEAD lists only this report). Old projects therefore load exactly as
before, no limit was added, and no caller that legitimately exceeds a limit exists.

**ASK: FALSE-POSITIVE evidence - the code (file:line) or the intended contract.**
Both are given above: the code at `include/OversamplingHelpers.h:83`/`:189` (guard before any state
change, with the rate/passband assignments at `:84-87`/`:190-193`), the intended contract at
`docs/qwen-fixes-2026-10/cluster-new-p10-282.md:5` and `cluster-new-p9-354.md:5` with their
registrations at `tests/upstream-modifications.txt:695` and `:2528`, the twelve pinning tests, and the
two call sites that cannot pass an out-of-range stage count.

## Other findings (not fixed here)

1. `setup()` and `setSampleRate()` do not validate the *rate*: `reset()` computes
   `bw = 0.5f - m_passband / m_sampleRate` (`include/OversamplingHelpers.h:54` and `:160`), so a zero
   rate divides by zero. Both product callers pass an engine rate that is positive by construction,
   so this is unreachable today and was left alone.
2. `SlewDistortion::changeSampleRate()` (`plugins/SlewDistortion/SlewDistortion.cpp:679-690`) derives
   `1 << oversampleStages` from the model without the `std::clamp` Console uses
   (`plugins/Console/Console.cpp:132`) and later fills `m_overOuts`, sized
   `1 << SLEWDIST_MAX_OVERSAMPLE_STAGES` = 32 floats (`plugins/SlewDistortion/SlewDistortion.h:66`).
   With the model's 0..5 range it cannot exceed; a project value that bypassed model clamping would
   overrun. I did not verify such a value can be loaded, and did not touch it.
