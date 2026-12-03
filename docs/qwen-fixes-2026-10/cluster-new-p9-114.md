FIXED

# cluster new-p9-114 - DeltaTap can leave the audio model-change guard unbalanced

## Decision: REAL

`src/core/DeltaTap.cpp` (`DeltaTap::setEnabled`, was lines 47-51) called `engine->requestChangeInModel()`, then
`m_dry.assign(needed, 0.f)` (can throw `std::bad_alloc` / `std::length_error`), then `engine->doneChangeInModel()`.
A throw skipped `doneChangeInModel()`; `AudioEngine::requestChangeInModel()` takes `m_changeMutex`
(`src/core/AudioEngine.cpp:1992-2005`, a `std::recursive_mutex`, `include/AudioEngine.h:994`), so the render period and
every other model change would wait on the leaked lock.

## Fix

`src/core/DeltaTap.cpp` `setEnabled`: `const auto guard = engine->requestChangesGuard();` replaces the manual
request/done pair (`AudioEngine::RequestChangesGuard`, `include/AudioEngine.h:101-152`, releases in its destructor).
`m_on.store(true)` stays after the `assign`, so a failed growth leaves the tap off. Arithmetic and the control-thread-only
allocation are unchanged; nothing runs on the audio thread that did not before (`process()` is untouched).
Siblings: `DeltaTap::setEnabled` is the only user of the request/done pair in that file; the other guard users
(`AudioFileProcessor.cpp:496,515`, `ClapParameter.cpp:128`) already use the guard.

## Regression test

`tests/src/core/DeltaTapTest.cpp` (new, registered in `tests/CMakeLists.txt` with `QT_QPA_PLATFORM=offscreen`, in
`tests/fork-sources.txt` and `tests/all-sources.txt`; real `Engine::init(true)` as `PatcherCommandsTest` does):
- `aFailedScratchGrowthReleasesTheModelChangeGuard`: `setEnabled(true, 1ull<<60)` needs 2^61 floats > `max_size()`, so
  `std::length_error` is thrown with no allocation; a helper thread then calls `requestChangeInModel()/doneChangeInModel()`
  and the test waits on its future. With a leaked guard the helper blocks; the test fails and releases the lock from the
  main thread so the helper joins. The 1 s bound is only reached on failure; the passing path has no wait.
- `theTapStaysOffAfterTheFailureAndEnablesNormallyLater`: tap still disabled after the throw, guard free, then
  `setEnabled(true, 64)` succeeds and `setEnabled(false, 64)` turns it off.
No production test hook was added.

## Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-114.r4/logs`)

| step | command | EXIT |
| --- | --- | --- |
| fix saved and reversed | `git diff -- src/core/DeltaTap.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED build | `cmake --build build --target DeltaTapTest -j4` (`04-build-red.log`) | 0 |
| RED test | `cd build/tests && ctest -R '^DeltaTapTest$' --output-on-failure` (`05-test-red.log`) | 8: both slots `FAIL! ... otherThreadCanChangeTheModel(...) returned FALSE`, `2 passed, 2 failed` (init/cleanup counted) |
| reapply | `git apply logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene DeltaTapTest PatcherCommandsTest -j4` (`06-build-green.log`) | 0 |
| GREEN test | `ctest -R '^(DeltaTapTest\|PatcherCommandsTest)$' --output-on-failure` (`07-test-green.log`) | 0, 2/2 passed (family: `PatcherCommandsTest` covers DeltaTap's process paths) |

(An earlier attempt `02-build-red.log` exit 2 was only make not yet knowing the new target during the reconfigure it
triggered; the rebuild in `04` is the RED evidence.)

Not verified: TSan does not run on this box; the argument is by design: the guard is the same RAII object already used by
other control-thread callers, and the audio thread is not touched.

## Gates

See `08-feature-check.log` (first run failed only because the new test was not yet committed/ordered in the source
manifests; rerun after the commit recorded below in the Self-check section).

Delegation: Haiku ran the first RED build/test attempt (exit 2, target unknown to make until the reconfigure finished);
I reran RED/GREEN builds and tests myself.
