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

## Self-check

- Red/green: with the product change reverted the test FAILS (ctest EXIT=8, test-8.log, `client-exited` vs
  `in-process` at line 231); with it applied it PASSES (ctest -R OutOfProcessHost EXIT=0, test-9.log; earlier
  test-6.log / test-7.log also EXIT=0).
- Deterministic: no sleeps, timers or process kills. Client deaths are injected by calling
  `HostTracker::noteStarted/noteExited` directly with fixed pids; the device is a real Zyn instrument set to
  in-process (no child process exists), and `HostTracker::resetAll()` brackets the case.
- Cause and completeness: `hostedDeviceState` is the only resolver (grep: callers are `hostedDeviceJson`,
  `ControlCommandsOutOfProcessSupport.cpp:252`, and `oop.restart`, `ControlCommandsOutOfProcessEdit.cpp:238,269`).
  Only the plugin's positive `in-process` answer moved ahead of history; empty / separate / exited answers
  keep the old order.
- Collateral: no saved data, schema, state name or command touched; nothing persisted. `refused`,
  `refused_reason` and `record` in `hostedDeviceJson` still derive from the tracker, so history stays visible.
- Siblings: `oop.get_state` is the changed read (now `in-process` for such a device, history in `record` /
  `refused`). `oop.restart` checks the crash-loop refusal from the tracker before it reads state, so refusal
  is unchanged; its `state_before` for an in-process device now says `in-process`, and the plugin refuses the
  reload as before. `oop.set_mode` reads the plugin's own report (`ControlCommandsOutOfProcessEdit.cpp:73-78`)
  and checks the tracker directly, not `hostedDeviceState`: unaffected. `oop.list_families` and
  `oop.reset_crashes` never call `hostedDeviceState`: unaffected.
- Gates: FAIL in the completion check because feature_check.py cannot run in this lane (its own
  `git checkout --detach` is refused by bunny-guard; see above). Not something I can fix without working
  around the guard.

## Other findings
- `tests/src/core/OutOfProcessHostClientLoopTest.cpp` is the only test that loads a real Zyn client; the
  gate script's baseline checkout being refused by the lane guard affects every job, not just this one.

## Round 2 (submit check flagged the two QSKIPs I had added as test weakening)

Removed both `QSKIP`s from the new case. It is now compiled only where the build has the Zyn module and
client (`#if !defined(Q_OS_WIN) && defined(OUTOFPROC_ZYN_PLUGIN_PATH) && defined(OUTOFPROC_ZYN_CLIENT_PATH)`,
the guard `tests/CMakeLists.txt` uses for those defines), and inside it a failed load is a hard
`QVERIFY2`, not a skip. Assertions are unchanged. Commands (logs in 4860.r2/logs):

- GREEN: `cmake --build build --target zene OutOfProcessHostClientLoopTest OutOfProcessHostTest -j4` EXIT=0
  (build-1.log); `cd build/tests && ctest -R OutOfProcessHost --output-on-failure` EXIT=0, 2/2 passed (test-1.log);
  direct run of the test binary EXIT=0, `Totals: 4 passed, 0 failed, 0 skipped`, new case PASS (test-1b.log).
- 4b: `git diff 23cd3568d9 -- src/core/ControlCommandsOutOfProcessSupport.cpp src/core/ControlCommandsOutOfProcess.cpp > logs/fix.patch && git apply -R logs/fix.patch`
  EXIT=0 (57 lines; the diff is taken against the base because the product change is already committed);
  rebuild EXIT=0 (build-2.log); `ctest -R OutOfProcessHostClientLoopTest` EXIT=8 (test-2.log):
  `Actual "client-exited" / Expected "in-process"` at OutOfProcessHostClientLoopTest.cpp(232), 3 passed 1 failed;
  `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0 (build-3.log); `ctest -R OutOfProcessHost` EXIT=0 (test-3.log).
