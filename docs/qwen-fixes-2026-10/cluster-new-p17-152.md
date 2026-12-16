FIXED

# Cluster new-p17-152 - re-enabling sample-rate awareness used a stale rate

## Decision: REAL, fixed

The finding pointed at the old `src/core/RingBuffer.cpp:154`. The definition now sits at
`src/core/RingBuffer.cpp:169`; line numbers moved with clusters new-p9-389, new-p10-334-port and
new-p14-264.

- `src/core/RingBuffer.cpp:169` `RingBuffer::setSamplerateAware(bool)` only connects the
  `sampleRateChanged()` signal in the `true` branch and disconnects it otherwise. It never touched
  `m_samplerate`, so a rate change that happened while awareness was off left the stored rate at the
  value written by the constructor (`src/core/RingBuffer.cpp:115`, `:126`) or by the last resize.
- `m_samplerate` is the basis of both the millisecond API (`include/RingBuffer.h:230`, `:235`) and
  the next resize: `updateSamplerate()` scales `m_size - m_fpp` from it
  (`src/core/RingBuffer.cpp:404`) and only runs when the signal is connected
  (`src/core/RingBuffer.cpp:395`). While awareness was off the frames were not rescaled either, so
  the buffer kept the frames of the old rate *and* the old rate as its baseline.
- Reproduction (RED below): 44.1 kHz, `RingBuffer{f_cnt_t{1024}}`, `setSamplerateAware(true)`,
  `setSamplerateAware(false)`, engine to 88.2 kHz, `setSamplerateAware(true)`. The ring still held
  1024 + period frames and reported 44.1 kHz, so it held half the duration the caller asked for, and
  the following rate change scaled from 44.1 kHz instead of 88.2 kHz.
- This is not a false positive although nothing in the tree toggles awareness today:
  `setSamplerateAware` is called only from the millisecond constructor
  (`src/core/RingBuffer.cpp:132`), but `RingBuffer` is `LMMS_EXPORT` (`include/RingBuffer.h:44`) and
  its header documents toggling, and `plugins/MultitapEcho` holds a samplerate-aware `RingBuffer`.
  The state left behind by the API is wrong against that contract, so it is a real defect.

## Change

`src/core/RingBuffer.cpp:180-183`: after connecting, `setSamplerateAware(true)` compares
`Engine::audioEngine()->outputSampleRate()` with `m_samplerate` and, when they differ, calls the
existing `updateSamplerate()`. That rebases the stored rate and rescales the frames through the same
checked path a rate change uses, so the buffer keeps its duration in milliseconds.

The behaviour for the existing buffer size is explicit and documented in `include/RingBuffer.h:82-87`:
the frames are rescaled to the current rate and the buffered audio is dropped, exactly as on any
sample-rate change. When the rate did not move, nothing is called: no reallocation and no dropped
frames (the guard is needed because `updateSamplerate()` reallocates and clears on every call).

The overflow/allocation guard is the existing one from cluster new-p10-334-port: `updateSamplerate()`
catches its own `std::length_error`/`std::bad_alloc` and returns with the previous buffer and rate
intact. This fix adds no new limit or check, so no other caller can be rejected by it.

## Test matrix

| Path | Case | Test |
|---|---|---|
| normal | rate change with awareness on still rescales by the ceil-rounded frame count | existing `SamplerateUpdate_PreservesScaledFrameCount` (unchanged, passes) |
| failure (the bug) | rate changes while awareness is off, then awareness is re-enabled: frames rescale and the stored rate is rebased, and the next change scales from the new rate | new `SamplerateAware_ReenableRebasesStoredRate` |
| reconfiguration | enabling awareness when the stored rate already matches keeps frames and contents | new `SamplerateAware_ReenableAtTheSameRateKeepsFrames` |
| exhaustion | rescaled size out of range or unallocatable: `updateSamplerate()`'s existing catch returns with the old buffer and rate | not covered by a new test - the only way to reach it is a multi-gigabyte allocation and there is no allocation-failure seam on this path; the guarded arithmetic is the code cluster new-p10-334-port already covers from `changeSize()` and the constructors |
| audio thread | `setSamplerateAware` has no caller in a render path (only `src/core/RingBuffer.cpp:132` and the test); no diff in `src/core/AudioEngine.cpp`, `TrackRecorder`, `MixHelpers` or any `process`/`play`/`render` function, so nothing new runs per period | `grep` for callers, see below |
| platform | plain C++17-style Qt code, no new include, no Qt-6-only API, no platform API; built and run here on Linux/Qt 6.12; the test uses the existing `AudioDevice::setSampleRateForTesting` seam that is compiled under `LMMS_TESTING` | builds below |

The test uses injected values only: `AudioDevice::setSampleRateForTesting()` plus
`AudioEngine::sampleRateChanged()`. There is no wall clock, sleep, thread or retry in it. The frame
counts are exact because the two rates are a 2:1 ratio (1024 -> 2048 -> 1024 frames, no rounding),
and the observed capacity is read through the public wrap behaviour (a marker frame written at the
position is read back one whole buffer ahead), not through a private member.

## RED / GREEN

Product-only patch: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-152.r1/logs/fix.patch`
(`git diff -- src/core/RingBuffer.cpp include/RingBuffer.h`).

| Step | Command | Exit | Log |
|---|---|---:|---|
| RED build (test added, fix absent) | `cmake --build build --target RecordRingBufferTest -j4` | 0 | build-1-red.log |
| RED test | `ctest -R '^RecordRingBufferTest$' --output-on-failure` (from `build/tests`) | 8 | test-1-red.log - `FAIL! : RecordRingBufferTest::SamplerateAware_ReenableRebasesStoredRate()` `Actual (doubled.left()): 0`, `Expected (marker.left()): 0.25`, `Loc: [../../tests/src/core/RecordRingBufferTest.cpp(250)]`, 21 passed 1 failed 0 skipped |
| GREEN build (fix applied) | `cmake --build build --target zene RecordRingBufferTest -j4` | 0 | build-2-green.log |
| GREEN test | `ctest -R '^RecordRingBufferTest$' --output-on-failure` | 0 | test-2-green.log - 1/1 passed |
| family rebuild (other header consumers) | `cmake --build build --target multitapecho MultitapEchoBoundsTest PluginPortsMigrationTest RecordClipTest InputChannelRingTest RetroMidiRingTest ArmedTrackRecordClipTest -j4` | 0 | build-3-header-consumers.log |
| family test | `ctest -R 'RecordRingBufferTest\|RetroMidiRingTest\|InputChannelRingTest\|RecordClipTest\|ArmedTrackRecordClipTest\|MultitapEchoBoundsTest\|PluginPortsMigrationTest' --output-on-failure` | 8 | test-4-family-green.log - 6/7 pass; `PluginPortsMigrationTest` fails, and it fails the same way without my change (test-6, exit 8), see Other findings |
| 4b: save patch | `git diff -- src/core/RingBuffer.cpp include/RingBuffer.h > .../logs/fix.patch` | 0 | fix.patch |
| 4b: revert product change | `git apply -R .../logs/fix.patch` | 0 | status showed only the test file modified |
| 4b: RED rebuild | `cmake --build build --target zene RecordRingBufferTest -j4` | 0 | build-4-red-reverted.log |
| 4b: RED test | `ctest -R '^RecordRingBufferTest$' --output-on-failure` | 8 | test-5-red-reverted.log - same `FAIL!` at line 250, 21 passed 1 failed |
| 4b: baseline check of the unrelated failure | `ctest -R '^PluginPortsMigrationTest$' --output-on-failure` (still reverted) | 8 | test-6-pluginports-without-fix.log |
| 4b: restore | `git apply .../logs/fix.patch` | 0 | three modified files again |
| 4b: GREEN rebuild | `cmake --build build --target zene RecordRingBufferTest -j4` | 0 | build-5-green-restored.log |
| 4b: GREEN test (verbose) | `ctest -R '^RecordRingBufferTest$' -V` | 0 | test-7-green-restored.log - `PASS : RecordRingBufferTest::SamplerateAware_ReenableRebasesStoredRate()`, `PASS : ...::SamplerateAware_ReenableAtTheSameRateKeepsFrames()`, `Totals: 22 passed, 0 failed, 0 skipped` |
| 4b: GREEN test (recorded exit) | `ctest -R '^RecordRingBufferTest$' --output-on-failure` | 0 | test-8-green-restored.log - `100% tests passed out of 1` |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - exit 0.
First run on the product and test files (feature-check-1.log, 4 changed files); the final run after
the registration lines and this report (feature-check-2.log, 5 changed files) printed the same table:

```
feature-check kads-new-p17-152 (base 8e48d6bd3, 4 changed files)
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

Registration: `tests/upstream-modifications.txt` gains one line each for `include/RingBuffer.h` and
`src/core/RingBuffer.cpp` naming cluster new-p17-152, both already inherited files of this fork. The
test lives in the existing registered file `tests/src/core/RecordRingBufferTest.cpp`, so
`tests/CMakeLists.txt` and `tests/fork-sources.txt` are unchanged.

## Files

- `src/core/RingBuffer.cpp` - rebase the stored rate on re-enabling awareness.
- `include/RingBuffer.h` - document the re-enable behaviour (comment only, no declaration change).
- `tests/src/core/RecordRingBufferTest.cpp` - two regression cases plus the `markerAtOffset` helper.
- `tests/upstream-modifications.txt` - registration reasons.
- `docs/qwen-fixes-2026-10/cluster-new-p17-152.md` - this report.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `ctest -R '^RecordRingBufferTest$'` exit 8 (test-5-red-reverted.log, `FAIL!` at
  `RecordRingBufferTest.cpp(250)`, `Actual 0` vs `Expected 0.25`). Restored: exit 0
  (test-8-green-restored.log, 22 passed 0 failed 0 skipped).
- **The test is deterministic.** It drives `AudioDevice::setSampleRateForTesting()` and
  `AudioEngine::sampleRateChanged()` only - injected values, direct connections, no wall clock, no
  sleep, no thread, no retry. The 2:1 rate ratio makes the frame arithmetic exact, and the capacity
  is observed through `RingBuffer::write/read` wrap behaviour, so no private state is read and no
  timing is involved.
- **The fix is at the cause and complete.** The stale baseline is `m_samplerate`; the only other
  writers are the two constructors (`src/core/RingBuffer.cpp:115`, `:126`) and `updateSamplerate()`
  (`:414`), and every reader (`include/RingBuffer.h:230`, `:235`; `src/core/RingBuffer.cpp:404`) is
  now fed a rate that matches the engine while awareness is on. Siblings checked: no subclass of
  `RingBuffer`, the other users of the header are `plugins/MultitapEcho` (constructs
  `RingBuffer(16100.0f)` at the live rate and never toggles awareness, so unchanged - rebuilt, exit
  0, build-3-header-consumers.log) and the two plugin tests (pass). `RecordRingBuffer` and
  `SampleFrameRingBuffer` are separate classes with no sample-rate baseline. `updateSamplerate()`
  itself is untouched.
- **No collateral damage.** Old projects and saved data are untouched: no serialisation, model or
  file-format code is in the diff, and `RingBuffer` is created at run time only. No limit or check
  was added or tightened; the existing size checks from cluster new-p10-334-port still accept every
  size they accepted before, and the constructors behave exactly as before because the new branch
  only fires when `outputSampleRate() != m_samplerate`, which is false at construction. When the rate
  did not change, enabling awareness keeps the frames and their contents (new guard test).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the missing
  rebase is visible at `src/core/RingBuffer.cpp:169-179` before the change.

## Other findings

- `PluginPortsMigrationTest` fails in this worktree with and without this change (exit 8 both times,
  test-4-family-green.log and test-6-pluginports-without-fix.log; `Totals: 100 passed, 4 failed,
  2 skipped`). The first failure, `malletsVoiceLimitIsEnforcedPerInstrument`, logs
  `FileRead::open: could not open or find file (.../thirdparty/stk-rawwaves/marmstk1.raw)`: the STK
  rawwave data is missing from this checkout. Environment gap, not this cluster.
- No in-tree caller disables awareness, so the fixed path is the exported API only. A future caller
  should know that enabling awareness after a rate change now rescales and drops buffered audio; that
  is documented in the header with this change.
- Follow-up worth considering outside this unit (not implemented): a narrowly scoped check that a
  class caching a tracked global (here the sample rate) refreshes it whenever it resubscribes to the
  change signal. Too broad for a single bug fix; a code-search rule only, no blocking gate.
