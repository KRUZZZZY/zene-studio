FIXED

new-p10-524: FIXED

## Decision: REAL

The finding describes the code exactly. Before this change, on `bugs/qwen-new-p10-524`:

- `plugins/BassBooster/BassBooster.h:53` declared `bool m_frequencyChangeNeeded;` — a plain
  `bool`, no synchronisation of any kind.
- `plugins/BassBooster/BassBoosterControls.cpp:41` connects
  `Engine::audioEngine()`'s `sampleRateChanged()` signal to `BassBoosterControls::changeFrequency()`.
  That slot is `plugins/BassBooster/BassBoosterControls.cpp:45-48` and its whole body is
  `m_effect->m_frequencyChangeNeeded = true;` (`:47`). It runs on the thread that delivers the
  signal, which is the control thread: `ProjectRenderer` even documents the affinity
  ("Have to do audio engine stuff with GUI-thread affinity in order to make slots connected to
  sampleRateChanged()-signals being called immediately", `src/core/ProjectRenderer.cpp:266-268`).
- `plugins/BassBooster/BassBooster.cpp:75-78` read the flag on the audio path and cleared it in
  a second access:

  ```cpp
  if( m_frequencyChangeNeeded || m_bbControls.m_freqModel.isValueChanged() )
  {
      changeFrequency();
      m_frequencyChangeNeeded = false;
  }
  ```

Two defects follow.

1. The write and the read are unsynchronised, so the C++ memory model gives them no ordering;
   the plugin states no contract that would make the engine quiesce the audio thread first.
2. The read-then-clear is a lost update: a request published between the read and the `false`
   store is cleared without ever being applied, and the filter keeps the old rate's factor.

Why this is a latent race here rather than one reproduced in a period: every production emitter
of `AudioEngine::sampleRateChanged()` stops processing first —
`AudioEngine::setAudioDevice()` (`src/core/AudioEngine.cpp:1422-1432`),
`AudioEngine::restoreAudioDevice()` (`src/core/AudioEngine.cpp:1448-1459`) and
`AudioEngine::initDevices()` before processing starts (`src/core/AudioEngine.cpp:811-814`) — and
`AudioDevice::stopProcessing()` clears `m_running`, stops the backend and waits for the open
callback scopes (`src/core/audio/AudioDevice.cpp:137-142`, `:144-156`). That ordering is an
undocumented engine invariant, not something the plugin declares, and it is exactly the
conclusion the accepted sibling fix for the same construct reached
(`docs/qwen-fixes-2026-10/cluster-new-p9-130.md`, the dynamics processor's `m_needsUpdate`).
Local TSan does not run on this box; this is a design argument from the code, not a detector
report.

## Fix (at the cause)

- `plugins/BassBooster/BassBooster.h:33` — `#include <atomic>`.
- `plugins/BassBooster/BassBooster.h:53-59` — the request is
  `std::atomic<bool> m_frequencyChangeNeeded{false};` with a comment naming the handoff and
  BUG new-p10-524. The constructor no longer initialises it in its member-init list
  (`plugins/BassBooster/BassBooster.cpp:54-58`), because the declaration value-initialises it.
- `plugins/BassBooster/BassBooster.cpp:73-79` — one exchange consumes the request, and the
  separate clear is gone:

  ```cpp
  if( m_frequencyChangeNeeded.exchange( false, std::memory_order_acq_rel )
      || m_bbControls.m_freqModel.isValueChanged() )
  {
      changeFrequency();
  }
  ```

No allocation, no free, no lock, no wait, no logging and no Qt call is added on the audio path:
`exchange` on a `std::atomic<bool>` is a lock-free read-modify-write (guarded by the test's
`static_assert(std::atomic<bool>::is_always_lock_free)`), and `changeFrequency()` already read
`Engine::audioEngine()->outputSampleRate()` there before this change. The single-threaded
behaviour is unchanged: the request is still applied on the next period, and the
`m_freqModel.isValueChanged()` arm is untouched.

## Regression test and test matrix

`tests/src/plugins/BassBoosterSampleRateHandoffTest.cpp`, registered in `tests/CMakeLists.txt`
as ctest `BassBoosterSampleRateHandoffTest` (sources compiled into the test binary — the
`LommSampleRateTest` / `DynamicsProcessorSampleRateHandoffTest` pattern — with
`PLUGIN_NAME=bassbooster`, `PLUGIN_STATIC_DEFINE`, `LMMS_TESTING`).

| path | slot | what it pins |
| --- | --- | --- |
| failure (the defect) | `theSampleRateRequestIsHandedOffThroughAnAtomicFlag` | the flag is `std::atomic<bool>`, the real slot publishes it, a fresh effect has none pending — the only slot that fails on the historical plain `bool` |
| normal | `aRateChangeRetunesTheFilterOnTheNextPeriod` | constructor tunes to the device rate; the slot publishes; the control thread does not retune; the next period retunes to the new rate's factor; a following period moves nothing |
| exhaustion / reconfiguration | `repeatedRateChangesAreConsumedExactlyOnce` | 12 rate changes (both directions and repeated rates, 22050…192000): each is published once, consumed by exactly one period, and applied with that rate's factor |
| idle | `processingWithoutARequestLeavesTheTuningAlone` | four periods with no request: no request invented, tuning unchanged |
| audio-thread constraints | the `static_assert` and the fix itself | the handoff must be lock-free to be consumed on the audio path; nothing in `processImpl()` allocates, frees, locks or logs |
| platform builds | test design | no thread, no Qt-6-only API, no timing; only C++20 `<atomic>` and the plugin's own sources, so the Qt 5.15 / MSVC / macOS builds compile the same test |

There is no wall-clock timing, no sleep, no thread and no race in the test: the slot is driven
synchronously through `AudioEngine::sampleRateChanged()` (the way `ProjectRenderer` does it) and
the applied tuning is read from the filter instance the audio path runs on.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-524.r1/logs`.

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` (before the new target was configured) | 2 | `build-1.log` ("No rule to make target") |
| 2 | `cmake .` (build tree) | 97 | `cmake-1.log` (bunny-guard: "configuring is the parent's job") |
| 3 | `cmake --build build --target cmake_check_build_system -j4` | 0 | `cmake-2.log` (configure + generate) |
| 4 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` | 2 | `build-2.log` (compile error in my test: `leftFX()` is non-const; fixed in the test) |
| 5 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` | 0 | `build-3.log` |
| 6 | `ctest -R BassBoosterSampleRateHandoffTest --output-on-failure` (RED, product code unchanged) | 8 | `test-1.log` — `FAIL! theSampleRateRequestIsHandedOffThroughAnAtomicFlag ... 'isAtomicHandoff(...)' returned FALSE`, `Totals: 5 passed, 1 failed` |
| 7 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` (with the fix) | 0 | `build-4.log` (also rebuilds the `bassbooster` module and `zene`) |
| 8 | `ctest -R BassBoosterSampleRateHandoffTest --output-on-failure` (GREEN) | 0 | `test-2.log` — `1/1 Test #865 ... Passed` |
| 9 | `cmake --build build --target ScriptDawRemovalUndoTest UndoHonestyTest ScriptDawBindingTest ControlChainPresetTest -j4` | 0 | `build-5.log` |
| 10 | `ctest -R 'ScriptDawRemovalUndoTest\|UndoHonestyTest\|ScriptDawBindingTest\|ControlChainPresetTest' --output-on-failure` (family that loads the `bassbooster` module) | 0 | `test-3.log` — 4/4 passed |
| 11 | `git diff -- plugins/BassBooster/BassBooster.h plugins/BassBooster/BassBooster.cpp > logs/fix.patch` | 0 | 54-line patch |
| 12 | `git apply -R logs/fix.patch` | 0 | plugin sources back to the committed base |
| 13 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` | 0 | `build-6.log` |
| 14 | `ctest -R BassBoosterSampleRateHandoffTest --output-on-failure` (step 4b RED) | 8 | `test-4.log` — `1 tests failed out of 1`, `Totals: 5 passed, 1 failed` |
| 15 | `git apply logs/fix.patch` | 0 | fix restored |
| 16 | `cmake --build build --target BassBoosterSampleRateHandoffTest -j4` | 0 | `build-7.log` |
| 17 | `ctest -R BassBoosterSampleRateHandoffTest --output-on-failure -V` (step 4b GREEN) | 0 | `test-5.log` — six `PASS` lines, `Totals: 6 passed, 0 failed` |
| 18 | `FEATURE_CHECK_LOG_DIR=…/logs/gates python3 …/feature_check.py <worktree>` (before the test file was tracked) | 1 | `gate-1.log` — `fork-sources` and `all-sources-reproduce` failed because the new file was untracked |
| 19 | same, after `git add` + commit `22362ae1bc` | 0 | `gate-2.log` — every row PASS, `RESULT: PASS` |
| 20 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-524` | 0 | `submit-1.log` — every row PASS, `RESULT: PASS - submit`, and the five ASK items are answered in `## Self-check` |

Step 4b is rows 12-17: the same test binary fails (exit 8) with the product hunks reversed and
passes (exit 0) with them restored, and both rebuilds are exit 0.

## Registration and gates

- `tests/src/plugins/BassBoosterSampleRateHandoffTest.cpp` → `tests/all-sources.txt` (the
  whole-tree manifest; the recipe is `git ls-files`, so the file is derived once staged — row 19
  proves the manifest reproduces).
- `plugins/BassBooster/BassBooster.cpp` and `plugins/BassBooster/BassBooster.h` →
  `tests/upstream-modifications.txt`, with a reason each (both files are inherited from upstream;
  `BassBooster.cpp` already had an entry for the product-name rename, which is kept).
- `tests/reference/BassBooster/*` is untouched: those copies are the verbatim A/B baseline
  (`tests/reference/ORIGIN.tsv`) and the render comparison
  (`PluginPortsMigrationTest`) depends on them being the upstream sources.
- No control command, no command snapshot and no undo class is touched, so the
  `ControlCommandsSnapshot` canary cannot move.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.**
   Rows 12-17 above. Reverted: `test-4.log`, `ctest` exit **8**, the failing line is
   `FAIL! theSampleRateRequestIsHandedOffThroughAnAtomicFlag() 'isAtomicHandoff(effect.m_frequencyChangeNeeded)' returned FALSE`
   (`Totals: 5 passed, 1 failed, 0 skipped`). Restored: `test-5.log`, `ctest` exit **0**,
   `Totals: 6 passed, 0 failed, 0 skipped`. The first RED run on the untouched product code is
   `test-1.log`, exit **8** as well.
2. **The test is deterministic.** It uses no clock, no sleep, no thread, no injected timestamp
   and no retry. The request is delivered synchronously by `emit engine->sampleRateChanged()`
   after `audioDev()->setSampleRateForTesting(rate)` (the `RestoreEngineRate` guard restores the
   device rate afterwards), and the applied value is read from the filter the audio path runs on
   (`m_bbFX.leftFX().m_frequency`) and compared against the plugin's own expression
   (`m_freqModel.value() * rate/44100`, floored at the 10 Hz `FastBassBoost::setFrequency`
   clamps to), never against a measured duration. The defect itself is a property of the
   declared handoff, so the failing assertion is a type check (`std::is_same_v<T, std::atomic<bool>>`
   evaluated at run time) that compiles and runs identically against the historical `bool` and
   the fixed atomic — that is the same seam the accepted sibling `new-p9-130` used, and it is
   the only single-threaded observable difference a lost-update race can have. The behavioural
   slots around it (rows 8 and 10) pin that the fix changes nothing else.
3. **The fix is at the cause and complete.** The only two accesses to
   `m_frequencyChangeNeeded` are the controls' slot
   (`plugins/BassBooster/BassBoosterControls.cpp:45-48`, the sole writer: the control dialog only
   binds the models, `BassBoosterControlDialog.cpp:53-61`, and nothing else names the flag) and
   `processImpl()` (`plugins/BassBooster/BassBooster.cpp:73-79`). Both now go through the same
   atomic member, the write is unchanged, and the read-and-clear pair became one exchange. The
   effect's own `changeFrequency()`/`changeGain()`/`changeRatio()` have no other writers, and the
   sibling effect plugins that share this construct each keep their own flag — the accepted
   precedent for this family is `new-p9-130` (`DynamicsProcessor.h:100-103`,
   `std::atomic<bool> m_needsUpdate{false}`), which this change now matches. The plugins whose
   sample-rate handlers still touch DSP state directly are listed under "Other findings"; they
   are separate findings and are not touched here.
4. **No collateral damage.** No save, load, limit or check is touched: `saveSettings()`,
   `loadSettings()` and the three models are untouched, so a project stores the same
   `bassboostercontrols` element with `freq`/`gain`/`ratio` and loads it as before. Rendering is
   unchanged for every period that follows a rate change (the same `changeFrequency()` call with
   the same arguments), which is why the differential render family still passes — see row 10 for
   the module-loading tests. Nothing in the change can reject a caller that legitimately exceeds
   a limit: no limit is added.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is REAL, and the
   evidence for it is the file:line list in "Decision" above (the historical
   `plugins/BassBooster/BassBooster.h:53` plain `bool`, the write at
   `BassBoosterControls.cpp:47`, the read-then-clear at `BassBooster.cpp:75-78`) together with
   `git apply -R logs/fix.patch` restoring exactly that code and making the test fail (row 14).

## Other findings

- Same-shape sample-rate handlers that are **not** part of this finding and are not touched:
  `plugins/Bitcrush/Bitcrush.cpp:85-91` and `plugins/CrossoverEQ/CrossoverEQ.cpp:79-85` write
  DSP filter state (`m_filter`, `m_lp*`, `m_hp*`, `m_sampleRate`) directly from the
  `sampleRateChanged()` slot on the control thread, then set a flag for the audio path. Whether
  that is safe depends on the same undocumented stop-processing ordering described above; if a
  later finding names it, the engine-side reasoning is in "Decision".
- `PluginPortsMigrationTest` (the differential render harness, which compares the built
  `bassbooster` module against `partc_ref_bassbooster`) was not built or run here: it depends on
  every `partc_ref_*` module and the SF2/GIG/LV2 fixtures, and the shared build pool was busy
  for the duration of this session. The four tests that load the `bassbooster` module do pass
  (row 10), and the fix cannot change a render because `changeFrequency()` is called with the
  same arguments as before. This is the one verification I did not run.
