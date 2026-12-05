FIXED

# Cluster 4109 - a missing saved impulse silently changes the effect to the generated hall

## Verdict: REAL
- `plugins/ConvolutionReverb/ConvolutionReverb.cpp` `ConvolutionReverbControls::loadSettings` called
  `m_effect->loadImpulse(path)` and dropped the `bool`. A new effect already holds the generated hall
  (constructor, `loadImpulse(QString())`), and `buildKernel` returns false for an unreadable file before it
  touches `m_impulsePath` or the kernel (`buildKernel`, `decoded == nullptr` branch), so the hall kept sounding
  with no message.

## Fix
`loadSettings` now reports the failure through `Song::collectError` (the project load report that GUI shows after
a load; same channel as "Sample not found" in AudioFileProcessor/Sf2Player). Only when a non-empty saved path
fails to load. An absent `impulse` attribute, an unchanged path and a successful load behave as before. No
audio-thread code, no new control command, no format change.

## Test
`tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp`, `missingSavedImpulseIsReportedOnProjectLoad`: restores
settings through the public `restoreState` (what project load calls) for (a) no attribute, (b) a readable WAV,
(c) a missing file on a fresh effect; asserts (a)/(b) report nothing, (c) keeps the hall (`impulsePath()` empty)
and `Song::errorSummary()` names the file. No timing or threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4109.r1/logs)
| step | command | EXIT |
|---|---|---|
| first green build (test used protected `loadSettings`; fixed to `restoreState`) | `cmake --build build --target ConvolutionFftwPlanScopeTest convolutionreverb -j4` (build-green-1.log) | 2 |
| GREEN build | same (build-green-2.log) | 0 |
| GREEN test | `cd build/tests && ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure` (test-green-2.log) | 0 |
| revert product change | `git diff -- plugins/ConvolutionReverb/ConvolutionReverb.cpp > .../fix.patch && git apply -R .../fix.patch` | 0 |
| RED build | same build (build-red.log) | 0 |
| RED test | same ctest (test-red.log): `missingSavedImpulseIsReportedOnProjectLoad` fails, "a missing saved impulse response was not reported on project load (cluster 4109)" | 8 |
| re-apply | `git apply .../fix.patch` | 0 |
| GREEN build | same build (build-green-3.log) | 0 |
| GREEN test | same ctest (test-green-3.log), 1/1 passed | 0 |
| gates | `python3 .../feature_check.py <worktree>` (gates-1.log): all PASS | 0 |

The product change was written before the test (the RED proof is the step-4b revert, not a pre-fix run).
No sibling path: `loadImpulse` has one project-load caller; the other callers are the effect's constructor and tests.
`ConvolutionReverb.cpp` and the test are already in `tests/fork-sources.txt`; no new files.

## Other findings
- After such a load the effect has no record of the missing path, so re-saving the project drops the `impulse`
  attribute and the reference is lost for good. Not changed here (separate behaviour: it needs a decision on
  persisting an unresolved path).

Delegation: Haiku ran the builds and ctest runs (green, revert-red, re-apply-green) and reported exit codes; I checked the logs and `git diff --stat`.

## Self-check
- Red/green: with `ConvolutionReverb.cpp` reverted the test FAILS (ctest EXIT=8, `test-red.log`, failure at test file line 341); with the fix it PASSES (EXIT=0, `test-green-3.log`).
- Deterministic: no clocks, sleeps or threads. Inputs are a `QTemporaryDir` path that is asserted not to exist, a generated 2048-frame WAV, and the engine's dummy device (`audioDev()->stopProcessing()`); the seam is `Song::hasErrors()/errorSummary()`.
- Cause and completeness: the cause is the dropped return value in `ConvolutionReverbControls::loadSettings`, the only project-load path into `loadImpulse`; the other callers (constructor with an empty path, the sample-rate change handler via `buildKernel`) are not load paths and are untouched. The empty-path case deliberately reports nothing.
- Collateral: a project with no `impulse` attribute, an unchanged path or a readable file takes the same code as before (asserted for the first two in the test); the saved format is unchanged; nothing new on the audio thread; no control command added.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable, the verdict is FIXED.
