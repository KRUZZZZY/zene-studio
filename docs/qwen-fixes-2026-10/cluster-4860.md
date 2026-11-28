FIXED

# Cluster 4860 - crash history makes an in-process device appear exited

## Verdict and evidence

REAL. `hostedDeviceState` (`src/core/ControlCommandsOutOfProcessSupport.cpp:220`) consulted the
family's crash history (`refusedByCrashLoop`, `record.exits > 0`) before the plugin's own answer.
`ZynAddSubFxInstrument::hostingState` (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:484-504`) answers
`"in-process"` only when it holds no remote plugin, i.e. there is no client in the slot at all, so
any earlier death of the family's client turned a device that is genuinely in-process into
`client-exited` / `refused-crash-loop`.

The earlier SKIPPED-SCOPE note said the precedence exists so a plugin re-instantiated after a crash
cannot hide the crash. That case is unaffected: a re-instantiated out-of-process plugin reports
`separate-process` or `separate-process-exited`, never `in-process`, and a live pid is step 1.
A plugin that does not implement the convention reports empty and still falls through to history.
The earlier note's "not testable headlessly" is also wrong: a real Zyn module and client are in this
build, and the existing loop test loads them.

## Fix

`hostedDeviceState`: read the plugin's report once, return `State::InProcess` when it is
`in-process`, before crash history is applied. History stays reported separately where it already
was, in `hostedDeviceJson` (`record`, `refused`, `refused_reason`, computed from the tracker
directly). `oop.set_mode` / `oop.restart` refusals read the tracker directly and are unchanged, so a
crashed client is not re-hosted silently. Comment in `ControlCommandsOutOfProcess.cpp` header updated.
No command, schema or state name added or changed.

Callers/siblings checked: `hostedDeviceState` is used by `hostedDeviceJson` and by
`oop.restart` (`ControlCommandsOutOfProcessEdit.cpp:238,269`, after the crash-loop refusal there).
Realtime: control-thread code only, nothing on the audio thread.

## Test

`OutOfProcessHostClientLoopTest::aDeviceSwitchedToInProcessAfterCrashesReportsInProcess`
(`tests/src/core/OutOfProcessHostClientLoopTest.cpp`): loads the real Zyn module, sets it in-process,
seeds client deaths straight into `HostTracker` (no timing, no sleeps, no kill), asserts
`state == in-process` below the bound and at the bound, and that `record.exits >= 1` and
`refused == true` still show the history. Not skipped in this build.

## Commands (copied from the logs in 4860.r1/logs)

- RED, fix absent: `cmake --build build --target zene OutOfProcessHostClientLoopTest -j4` EXIT=0 (build-1.log);
  `cd build/tests && ctest -R OutOfProcessHostClientLoopTest --output-on-failure` EXIT=8 (test-1.log):
  `Actual "client-exited" / Expected "in-process"` at OutOfProcessHostClientLoopTest.cpp(231).
- Intermediate: the first GREEN run (test-2.log, EXIT=8) failed on my own `exits == 1` assertion
  (actual 5: the mode switch records the device's own client going away). Relaxed to `>= 1`; the
  state assertions are untouched.
- GREEN: build-5.log EXIT=0; `ctest -R OutOfProcessHostClientLoopTest` EXIT=0 (test-6.log);
  `ctest -R OutOfProcessHost` (family, 2 tests) EXIT=0 (test-7.log).
- 4b: `git diff -- src/core/ControlCommandsOutOfProcessSupport.cpp src/core/ControlCommandsOutOfProcess.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0 (57 lines);
  rebuild build-6.log EXIT=0; ctest -R OutOfProcessHostClientLoopTest EXIT=8 (test-8.log, same
  FAIL at line 231, `Totals: 3 passed, 1 failed, 0 skipped`);
  `git apply logs/fix.patch` EXIT=0; rebuild build-7.log EXIT=0; `ctest -R OutOfProcessHost` EXIT=0 (test-9.log).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=1 (gates-1.log).
  **BLOCKED, not run:** the script itself runs
  `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...` and the lane guard refuses
  it: `bunny-guard: ... is not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)`, then a
  CalledProcessError traceback. I did not work around it. Complexity / file-length / registration
  results are therefore UNVERIFIED. By inspection: `hostedDeviceState` gained one `if`; no new file;
  the two src files and the test were not found in `tests/fork-sources.txt` or
  `tests/upstream-modifications.txt` (they were already in the tree, I did not add entries).

## Not verified
TSan (not available locally); Qt 5 / MSVC builds; gate table above.

## Delegation
Haiku ran every build, ctest and the 4b revert/reapply sequence (three runs); I read its logs'
summaries and the diff myself. DeepSeek not used (nothing mechanical left).
