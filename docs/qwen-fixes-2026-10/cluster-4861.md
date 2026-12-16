FIXED

# Cluster 4861 - `mode_before` misreports an exited separate-process device

## Verdict and evidence

REAL. `modeOf` (`src/core/ControlCommandsOutOfProcessEdit.cpp:78-85`, pre-fix lines 73-78)
mapped only the exact string `separate-process` to the separate mode and fell through to
`in-process` for everything else. The plugin convention has a third answer:
`ZynAddSubFxInstrument::hostingState()` (`plugins/ZynAddSubFx/ZynAddSubFx.cpp:484-504`) returns
`separate-process-exited` when the device holds a remote plugin whose client is no longer
running - i.e. the device is still *configured* separate-process, only its client is dead.
So for a crashed device `modeOf` reported `in-process`, and everything derived from it was
wrong: `mode_before` (Edit.cpp:199), `mode_after` (Edit.cpp:200) and the transaction's
recorded fallback mode (Edit.cpp:210,215-218) - "restore by calling oop.set_mode with the
recorded mode_before" would have been a no-op telling the caller the device already ran
in-process.

The sibling resolver already knew this state: `hostedDeviceState`
(`src/core/ControlCommandsOutOfProcessSupport.cpp:247-248`) maps
`separate-process-exited` to `State::ClientExited`. Only `modeOf` missed it. A grep for
`deviceHostingState`/`hostingState()`/`separate-process-exited` over `*.{cpp,h}` shows no
other place maps the raw plugin string to a mode.

The earlier attempt's reason for not fixing ("no `RemoteZynAddSubFx` binary exists in this
build, so no deterministic test") was wrong for this build tree: the binary exists as soon
as its target is built, and the test target depends on it
(`tests/CMakeLists.txt:3643-3648`, `add_dependencies(... zynaddsubfx RemoteZynAddSubFx)`).
The existing `OutOfProcessHostClientLoopTest::aRealClientIsHostedKilledNoticedAndRefused`
already exercises exactly this death-of-client path headlessly and passed before my change
(`test-0.log` EXIT=0, `test-0b.log` Totals: 4 passed).

## Fix

`modeOf` now recognises `separate-process-exited` as separate-process (Edit.cpp:81-84),
with the reason in the comment above it (Edit.cpp:73-77). The answer stays the plugin's own
per-device report - the family crash history is deliberately *not* consulted, the same
lesson as cluster 4860 (`hostedDeviceState` reaching in-process before history): another
device's client death must not relabel this device's mode.

Callers/siblings checked: `modeOf` is used only in `handleSetMode` - `mode_before`
(Edit.cpp:184,199), `mode_after` (Edit.cpp:200) and the transaction `before.mode` +
fallback (Edit.cpp:210,215-218). `hostedDeviceState`/`hostedDeviceJson` (the `hosting`
object in the same reply, and `oop.get_state`) already handled the exited state and expose
liveness separately (`state: client-exited`, `plugin_reports: separate-process-exited`),
so no change there. `oop.restart`/`oop.reset_crashes`/`oop.list_families` do not call
`modeOf`. No command, schema, state name or saved data changed; nothing new runs on the
audio thread (control-thread string compare only); undo record is the same one record,
now with the true mode in `before.mode`.

## Test

`OutOfProcessHostClientLoopTest::modeBeforeOfAnExitedSeparateDeviceIsSeparateProcess`
(`tests/src/core/OutOfProcessHostClientLoopTest.cpp`), compiled only where this build has
the Zyn module and client (same `#if` guard as the cluster-4860 case; a failed load is a
hard `QVERIFY2`, no skip):

1. Load the real ZynAddSubFx instrument, `oop.set_mode separate-process` - asserts the
   normal transition (`mode_before in-process`, `mode_after separate-process`, changed).
2. SIGKILL the client through the existing `killAndCount` helper; wait (condition-based,
   `QTRY_VERIFY_WITH_TIMEOUT` on the surface, the file's established pattern - no sleeps,
   no fixed timing) until `plugin_reports == separate-process-exited` and
   `state == client-exited`.
3. `oop.set_mode separate-process` again: asserts `mode_before == mode_after ==
   separate-process` and `changed == false` (configured separate, only the client gone).
4. `oop.set_mode in-process`: asserts `mode_before == separate-process`,
   `mode_after == in-process`, `changed == true`, the hosting object reports in-process,
   and the recorded transaction (`ControlRegistry::lastTransaction()` - the handler's
   `__transaction` is a private side channel `finishResult` drops from the reply) has
   `before.mode == separate-process` and a mechanism naming `"separate-process"` as the
   fallback.

`HostTracker::resetAll()` brackets the case so earlier cases' crash counts cannot refuse
step 3.

## Commands (logs in 4861.r1/logs)

- Prerequisite: `cmake --build build --target OutOfProcessHostClientLoopTest -j4` EXIT=0
  (build-0.log); `ctest -R OutOfProcessHostClientLoopTest` EXIT=0 (test-0.log);
  direct run EXIT=0, `Totals: 4 passed, 0 failed, 0 skipped` (test-0b.log) - the real
  client loop runs in this build.
- RED (test added, fix absent): build EXIT=0 (build-1.log); direct run of the new case
  EXIT=1 (test-1.log): `Actual "in-process" / Expected "separate-process"` at
  OutOfProcessHostClientLoopTest.cpp:299 (the exited-device `mode_before`), after the
  kill/precondition asserts passed.
- Intermediate: first GREEN family run EXIT=8 (test-2.log) failed at my transaction
  assertion - `__transaction` is dropped from replies by `finishResult`, so the test now
  reads the recorded transaction via `registry->lastTransaction()`. Product assertions
  (`mode_before`/`mode_after`/`changed`) already passed in that run.
- GREEN: build EXIT=0 (build-3.log); `ctest -R OutOfProcessHost` EXIT=0 (test-3.log,
  2/2 tests); direct run EXIT=0, `Totals: 5 passed, 0 failed, 0 skipped` (test-3b.log).
- 4b: `git diff -- src/core/ControlCommandsOutOfProcessEdit.cpp > logs/fix.patch`
  DIFF_EXIT=0 (22 lines) `&& git apply -R logs/fix.patch` APPLY_R_EXIT=0; rebuild EXIT=0
  (build-4.log); direct run EXIT=1 (test-4.log, same FAIL at line 299);
  `ctest -R OutOfProcessHostClientLoopTest` EXIT=8 (test-4b.log);
  `git apply logs/fix.patch` APPLY_EXIT=0; rebuild (`zene` + both `oop` tests) EXIT=0
  (build-5.log); `ctest -R OutOfProcessHost` EXIT=0 (test-5.log, 2/2 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` EXIT=0 (gates-1.log): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
  file-length all PASS ("no new item in your files").

## Not verified

TSan (does not run on this box); Qt 5 / MSVC builds (the change is a plain `QString`
comparison against a literal already used at Support.cpp:248 - no new API).

## Self-check

Answers to the submit check's ASK items, in its order:

1. *Fails without the fix, passes with it (exit codes).* With only the product change
   reverted (`git apply -R fix.patch`, 4b): direct run EXIT=1 (test-4.log) and
   `ctest -R OutOfProcessHostClientLoopTest` EXIT=8 (test-4b.log), both
   `Actual "in-process" / Expected "separate-process"` at
   OutOfProcessHostClientLoopTest.cpp:299. With the fix reapplied: `ctest -R
   OutOfProcessHost` EXIT=0 (test-5.log, 2/2 tests) and direct Totals: 5 passed,
   0 failed, 0 skipped (test-3b.log).
2. *Deterministic (seam/injected values).* The seam is the real client process plus
   condition-based synchronisation, the pattern this file's `killAndCount` already
   uses: SIGKILL the client, then `QTRY_*_WITH_TIMEOUT` waits on surface answers -
   live pid appears, pid gone, `plugin_reports == separate-process-exited`, crash
   count >= 1. No sleeps, no fixed delays, no wall-clock assertions;
   `HostTracker::resetAll()` brackets the case so no earlier case's counts can refuse
   a step.
3. *At the cause, complete, siblings checked.* The single raw-string-to-mode mapping
   is `modeOf` (Edit.cpp:78-85); every caller is in `handleSetMode` (`mode_before`
   Edit.cpp:184,199; `mode_after` Edit.cpp:200; transaction `before.mode` Edit.cpp:210
   and fallback Edit.cpp:215-218) and all are fixed by the one change. Siblings
   `hostedDeviceState`/`hostedDeviceJson` (Support.cpp:247-248, 256ff) already map
   the exited state and are unchanged; `oop.restart`/`reset_crashes`/`list_families`
   do not use `modeOf` (grep evidence in the Verdict section). The fix reads the
   plugin's own per-device report, not family crash history - consistent with
   cluster 4860's rule.
4. *No collateral damage.* No command, schema, state name, persisted value or project
   format changed (diff: one string comparison in `modeOf` + comment, Edit.cpp:73-85);
   old projects load identically because nothing stored is read differently - the
   `separateprocess` attribute is untouched. `changed` semantics verified unchanged
   in both test steps (still-separate -> false, separate->in-process -> true);
   crash-loop refusal order in `handleSetMode` (Edit.cpp:160-171, read before
   `modeOf` at Edit.cpp:184) is untouched, so a device at the
   bound is refused exactly as before. No new limit or check was added, so no
   legitimate caller can exceed one. Realtime: control-thread only, nothing new on
   the audio thread; undo stays the one existing irreversible record.
5. *ALREADY-FIXED / FALSE-POSITIVE evidence.* Not applicable - the verdict is FIXED.
   The defect was present in the pre-fix code cited above (Edit.cpp pre-fix 73-78
   falling through to `in-process` for `separate-process-exited`, produced at
   ZynAddSubFx.cpp:498-500), and the RED evidence in item 1 shows it on this branch.

Registration: no new files. `ControlCommandsOutOfProcessEdit.cpp` is already listed in
`tests/fork-sources.txt:1894`; the test file is pre-existing. Gates PASS (gates-1.log,
EXIT=0, all eight PASS).

## Other findings

- The earlier REAL-UNTESTED note (`docs/bunny-fixes-2026-10-05/cmds2/batch-01.md:21-25`)
  claimed no deterministic test was achievable because no `RemoteZynAddSubFx` binary
  existed; the targets were simply unbuilt. Building the test target pulls them in
  (`tests/CMakeLists.txt:3643-3648`) and the loop runs headlessly, as the cluster-4860
  case already showed.
