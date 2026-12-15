FALSE-POSITIVE

# Cluster new-p21-129: `SampleFrame peak;` in `DelayEffect::processImpl` is a defined zero, not an indeterminate value

## Verdict

FALSE-POSITIVE. The finding reads `SampleFrame peak;` at `plugins/Delay/DelayEffect.cpp:92` (line 96 in the patrol's
snapshot, moved since) as a default-uninitialized local whose `left()/right()` reach `DelayControls::m_outPeakL/R`
when `inOut.frames()` is 0. `SampleFrame` has a user-provided default constructor that delegates to
`SampleFrame(0., 0.)` (`include/SampleFrame.h:43-45`), so the local is value-initialized to 0/0 on every
construction, at every frame count. There is no indeterminate read and no undefined behaviour, and the proposed
`peak{}` would be a no-op. No product code was changed.

## Evidence

- `plugins/Delay/DelayEffect.cpp:92`: `SampleFrame peak;` — the declaration the finding names.
- `include/SampleFrame.h:43-45`: `SampleFrame() : SampleFrame(0., 0.) { }`. This is a user-provided default
  constructor, so default-initialization of the local calls it; it delegates to
  `SampleFrame(sample_t left, sample_t right) : m_samples({ left, right })` (`include/SampleFrame.h:51-54`), which
  fills `std::array<sample_t, DEFAULT_CHANNELS> m_samples` (`include/SampleFrame.h:189`). `sample_t` is `float`
  (`include/LmmsTypes.h:39`). The value is 0/0 regardless of what the stack held.
- Frame-count independence: the only read of `peak` is inside the frame loop
  (`plugins/Delay/DelayEffect.cpp:118-145`, `peak = peak.absMax(currentFrame)` at `:136`). When `inOut.frames()` is 0
  the loop does not run and `:150-151` publish the constructor's zeros.
- Same idiom, same contract elsewhere in the tree: `SampleFrame peaks;` in `getAbsPeakValues`
  (`include/SampleFrame.h:200-210`) and `SampleFrame()` in `zeroSampleFrames` (`include/SampleFrame.h:192-198`).
  A search for `class SampleFrame` finds the definition at `include/SampleFrame.h:40`; the rest of the ranked
  output is `class SampleFrame;` forward declarations in headers (and an unrelated `SampleFrameCopier` in a vendored
  ring-buffer README).
- The consumer cannot be disturbed even by the empty block's 0: `EqFader::updateVuMeters` takes each field with
  `exchange(0.0f)` and uses it only when it exceeds the displayed peak (`if (l > opl)`, `plugins/Eq/EqFader.h:80-88`;
  the right channel at `:90-95`), so a 0 store is exactly "no new peak" and the meter decays as it does between
  ticks. `DelayControls` initializes both fields to 0 anyway (`plugins/Delay/DelayControls.cpp:43-44`).
- Runtime probe of the premise (`probe-2.log`, built by `probe-build-2.log`): a `SampleFrame` default-constructed in
  `0x7f`-poisoned storage reads `left=0 right=0`, while a struct with the same member and a *trivial* default
  constructor in the same poisoned storage reads `left=3.39615e+38 right=3.39615e+38`. The poison survives only when
  the constructor does not write, which is the state the finding assumed SampleFrame was in.
- Through the real function: the new slot `DelayLfoAutomationTest::emptyBlockPublishesDefinedZeroPeaks` drives
  `DelayEffect::processAudioBuffer(AudioBus&)` with 0 frames and reads the published peaks back; it passes
  (`test-3.log`, `test-4.log`).

## Test matrix

| Path | How it is covered | Result |
|---|---|---|
| Normal path (frames > 0) | slot (b): 0.75 s of 512-frame blocks of constant 0.25 through `DelayEffect::processAudioBuffer(AudioBus&)`; the last block's published peak must be > 0 | PASS (`test-3.log`) |
| Failure path (frames == 0) | slot (c): one 0-frame bus period; published peaks must be finite and exactly 0 | PASS (`test-3.log`) |
| Type contract the local relies on | slot (a): default-construct in `0x7f`-poisoned storage, assert the storage was poisoned and the object reads 0/0 | PASS (`test-3.log`) |
| Exhaustion (delay line not yet primed) | the first version of slot (b) fed only two 512-frame blocks and failed `measured > 0.0f` (`test-1.log`); priming for the default 0.5 s delay plus 0.2 s of LFO modulation fixed the harness | harness bug, fixed |
| Reconfiguration | not applicable to the bug: no parameter change is involved; the slot renders with the file's existing `configure()` |
| Audio-thread constraints | no product code changed, so nothing new runs on the audio thread. The test runs in its own binary and calls the effect on the test thread | n/a |
| Supported platforms | the test uses `std::memset`/`std::memcpy`/placement new/`std::isfinite` and the file's existing QtTest idioms; no Qt-6-only API, no POSIX path assumption | n/a |
| Sibling contract (zero-frame meter) | `PeakControllerEffectZeroFrameTest` holds "a block with no frames measures nothing"; Delay publishes 0, which `EqFader` treats as no peak, so the two agree | PASS (`test-4.log`) |

## Change made

- `tests/src/plugins/DelayLfoAutomationTest.cpp`: new helper `publishedPeaks` (`:185-208`) and new slot
  `emptyBlockPublishesDefinedZeroPeaks` (`:410-457`), with its includes (`:61-70`) and the slot declaration (`:256-260`).
- No product file changed: `no-product-change.log` shows `git diff --stat -- plugins/ include/ src/` empty and
  `git status --porcelain` limited to that one test file.
- No registration change is needed: the file is an existing fork-authored test already listed in
  `tests/all-sources.txt:3625`; the fork-sources and no-upstream-regression gates pass with the edit in the tree
  (`gates-1.log`).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-129.r1/logs`.

| # | Command (worktree root unless noted) | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target DelayLfoAutomationTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R DelayLfoAutomationTest --output-on-failure` | 1 | `test-1.log` — the new slot's positive control failed: two 512-frame blocks had not primed the default 0.5 s delay line (`a primed block published no peak: 0`). Test-harness bug, no product implication |
| 3 | `cmake --build build --target DelayLfoAutomationTest -j4 && cd build/tests && ctest -R DelayLfoAutomationTest --output-on-failure` | 0 | `build-2.log`, `test-2.log` |
| 4 | `cmake --build build --target DelayLfoAutomationTest -j4 && cd build/tests && ctest -R DelayLfoAutomationTest -V` | 0 | `build-3.log`, `test-3.log` — `5 passed, 0 failed`, including `PASS : DelayLfoAutomationTest::emptyBlockPublishesDefinedZeroPeaks()` |
| 5 | `g++ -std=c++20 -I include -I build -o logs/scratch/samplesframe-probe logs/scratch/samplesframe-probe.cpp` | 0 | `probe-build-2.log` |
| 6 | `logs/scratch/samplesframe-probe` | 0 | `probe-2.log` — `real_default_constructed_is_zero=1 trivial_default_is_not_zero=1` |
| 7 | `cmake --build build --target DelayControlsTest EqPeakHandoffTest PeakControllerEffectZeroFrameTest -j4` | 0 | `build-4.log` |
| 8 | `cd build/tests && ctest -R "DelayLfoAutomationTest\|DelayControlsTest\|EqPeakHandoffTest\|PeakControllerEffectZeroFrameTest" --output-on-failure` | 0 | `test-4.log` — `100% tests passed out of 4` |
| 9 | `git diff --stat -- plugins/ include/ src/` and `git status --porcelain` | 0 | `no-product-change.log` — no product hunk |
| 10 | `FEATURE_CHECK_LOG_DIR=<log dir>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (exit printed as `GATES_EXIT=0`, not piped) | 0 | `gates-1.log` — every row PASS, `RESULT: PASS` |

One earlier scratch probe (`probe-1.log`, run EXIT=1) is superseded: it returned a pointer to a local array inside a
helper and read dangling memory. The rewritten probe above constructs in the calling frame; that is the valid run.

RED/GREEN (step 4b) does not apply: there is no product change to revert. `git diff -- plugins/ include/ src/` is
empty (command 9). The added test is a contract guard, green on the unchanged code by construction, and it is
sensitive: `probe-2.log` shows that the same poisoned storage keeps `3.39615e+38` when the default constructor does
not write.

### Gates (`feature_check.py`)

`gates-1.log`:

```
feature-check kads-new-p21-129 (base 3436a808b, 1 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Round 2 (send-back fix)

The round-1 send-back was the proof manifest only: a `code-reference` needs an integer `line`, and the round-1
manifest carried ranges as strings (`"43-45"`, `"80-95"`, `"419-457"`). The verdict, the evidence and the test are
unchanged. `proof.json` now lives in the round-2 log folder, names one integer line per reference, and its commit
is the one this report is committed with.

| # | Command (worktree root unless noted) | EXIT | Log |
|---|---|---|---|
| 11 | `cd build/tests && ctest -R "DelayLfoAutomationTest\|DelayControlsTest\|EqPeakHandoffTest\|PeakControllerEffectZeroFrameTest" --output-on-failure` | 0 | `new-p21-129.r2/logs/test-1.log` — 4/4 passed, `100% tests passed out of 4` |
| 12 | `FEATURE_CHECK_LOG_DIR=<r2 log dir>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `new-p21-129.r2/logs/gates-1.log` — every row PASS, `RESULT: PASS` |

The ctest family includes `DelayLfoAutomationTest`, so the guard slot re-ran green in this session's log folder.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Not applicable: there is no
   product hunk (`no-product-change.log`). The added slot is a contract guard, green at HEAD (`test-3.log` EXIT=0,
   `test-4.log` EXIT=0). Its sensitivity is shown separately: `probe-2.log` reads `left=3.39615e+38 right=3.39615e+38`
   from a trivial default constructor in the same poisoned storage the test uses, and the slot asserts
   `QVERIFY(stillPoisoned > 1.0f)` before construction, so a constructor that stopped writing would fail it.
2. **Deterministic.** Yes: one thread, fixed frame counts (512-frame blocks, a 0.75 s warmup derived from the engine
   sample rate), no sleeps, no wall-clock timing, no GUI timer, no injected timestamps needed. The only seam is the
   `AudioBus` frame count the test passes (0 or 512) and the `0x7f` poison pattern.
3. **Fix at the cause and complete.** No fix. Both callers of the override were read: `Effect::processAudioBuffer(AudioBuffer&)`
   passes the block straight through at `src/core/Effect.cpp:276`, and `Effect::processAudioBuffer(AudioBus&)` at
   `src/core/Effect.cpp:356`; neither filters a zero-frame block, and neither can make the local indeterminate, because
   the zeroing is in `SampleFrame`'s constructor. Siblings using the same idiom (`getAbsPeakValues`,
   `zeroSampleFrames`, `SampleFrame()` uses found by search) all rely on the same zeroing, so nothing is inconsistent
   after this run.
4. **No collateral damage.** No product code changed, so no project, save file, limit or caller behaves differently.
   The only new code is inside one test binary.
5. **Verdict evidence for FALSE-POSITIVE.** `include/SampleFrame.h:43-45` (user-provided zeroing default constructor),
   `plugins/Delay/DelayEffect.cpp:92` (the local), `plugins/Eq/EqFader.h:80-95` (0 is "no new peak"), and the runtime
   probe `probe-2.log`.
6. **Audio thread.** Nothing added to any audio path: no product change. The new slot runs in `DelayLfoAutomationTest`
   on the test thread and calls the effect's public bus entry point directly.
7. **Old projects load and render as before.** Unchanged: no product code, no save/load path touched.
8. **Portability (Qt 5.15 / MSVC / macOS).** The test uses `<cstring>`, `<new>`, `<utility>`, `<atomic>` and
   `std::isfinite` only, plus the QtTest idioms already in the file. No Qt-6-only API, no POSIX path, no `windows.h`
   names.
9. **Sibling commands.** No command files changed (`ControlCommands*`, `ControlRegistry*`,
   `ControlReversibilityTable*` untouched), so no sibling set applies and the `ControlCommandsSnapshot` canary is
   unmoved.
10. **Undo.** No command and no undoable edit was added; the test only reads model-independent effect state.
11. **Proof manifest.** `new-p21-129.r2/logs/proof.json` gives every `code-reference` an integer `line` — 43
    (`include/SampleFrame.h`), 92 (`plugins/Delay/DelayEffect.cpp`), 80 (`plugins/Eq/EqFader.h`) and 419
    (`tests/src/plugins/DelayLfoAutomationTest.cpp`) — the format the schema requires; the ranges that were rejected
    in round 1 now appear only inside the free-text `note` strings. The manifest names the commit this report is
    committed with.

## Other findings

- `plugins/Delay/DelayEffect.h:56` (`float m_currentLength;`) is never initialized by the constructor
  (`plugins/Delay/DelayEffect.cpp:58-66`). It is written before its only use inside the same loop
  (`plugins/Delay/DelayEffect.cpp:128-129`) and has no accessor, so it cannot be read uninitialized today. Not
  changed here: it is outside this finding, and initializing it would be a no-op.
- The empty-block branch publishes 0 rather than holding the last measured peak, which is where
  `PeakControllerEffect` chose to hold (`tests/src/plugins/PeakControllerEffectZeroFrameTest.cpp:44-59`). For the
  Delay meter this is not observable: `EqFader` only accepts a peak that exceeds the displayed one
  (`plugins/Eq/EqFader.h:80-95`), so 0 and "not written" render identically. Reported, not changed.
