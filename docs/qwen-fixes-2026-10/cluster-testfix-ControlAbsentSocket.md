FIXED

Cluster: `testfix-ControlAbsentSocket`. Finding: *"base-green: test ControlAbsentSocket fails on the fix base
050/m0-train-57 (listed in baseline-failures.txt): no --control-socket: expected no socket and a clean exit, got
exit 1"*.

## Decision

**REAL, and it was in the test, not in the product.** The product's SIGINT shutdown behaves exactly as the test's
contract says (exit code 3 from the single `qApp->exit(3)`, session marker removed by `crashreporter::endSession()`,
no crash report). The test's *evidence channel* for that fact was dead on this host: it reads the app's
`qDebug() << "Shutting down..."` line out of a stderr **file**, and Qt 6.12 only writes message output to stderr
while it believes stderr is a console. With the message unobservable, a correct shutdown is indistinguishable from a
missing one, so the assertion failed on a product that was behaving. The fix makes the channel deterministic on the
instance under test; **no assertion was removed, weakened or skipped**, and no product file changed.

## What I saw this session

Reproduction of the reported failure, before any edit (log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/testfix-ControlAbsentSocket.r1/logs`):

```
cd build/tests && ctest -R '^ControlAbsentSocket$' -V --output-on-failure > .../test-repro-2.log 2>&1   EXIT=8
  1030:   method control: with --control-socket, the probe saw /tmp/zctl-run-2sejxh3z/zene.sock held by pid 251 after 0.10s
  1030:   no-flag instance: 374 samples over 8.0s, 0 socket path(s) held, 0 socket file(s) under its directory
  1030:   no-flag instance: SIGINT -> exit=3 after 0.02s, session marker removed=True, crash report written=False
  1030:   no --control-socket: no socket at all, clean exit FAILED (1)
  1030:       stderr carries no 'Shutting down...' line, so the SIGINT path did not run and the exit cannot be
  1030:       attributed to the shutdown request
```

So exactly one assertion failed, and the four that speak to the product's own behaviour all passed: nothing was
held, nothing appeared on disk, the process left with **3**, the marker was removed, no crash report was written.
Three direct runs of the script reproduced the same single failure (`direct-default-1/2/3.log`, EXIT=1 each).

## Root cause, with the code

* The product's shutdown path: `src/core/main.cpp:650` (`signal(SIGINT, gui::GuiApplication::sigintHandler)`),
  `src/gui/GuiApplication.cpp:361` (socketpair notifier) and `src/gui/GuiApplication.cpp:367-373`:
  `qDebug() << "Shutting down...";` (`:370`) then `qApp->exit(3)` (`:372`). `qApp->exit(3)` occurs **once** in the
  whole product, so an exit status of 3 already attributes the exit to this slot.
* Where the line goes is Qt's decision, not the product's. The harness gives every instance a stderr **file**
  (`tests/control_socket_harness.py`, `Instance.spawn`), and Qt 6.12 on this box writes message output only while
  it believes stderr is a console. Measured with the same binary, same config, same cwd, SIGINT sent at t+8 s:

  | environment | app stderr lines | app's own messages | `Shutting down...` |
  |---|---|---|---|
  | as the test inherits it | 10 | 0 (all 10 are the host audio stack: ALSA, JACK, PortAudio) | absent (`probe-default-env-stderr.log`) |
  | `QT_FORCE_STDERR_LOGGING=1` | 31 | 11 (`Lv2 plugin SUMMARY`, `plugin-scan:`, `QWidget::setMinimumSize`, Qt's own deprecation warning, …) | present (`probe-force-stderr-env-stderr.log`) |

  Qt names this itself when the deprecated variable is used:
  `warning: Environment variable QT_LOGGING_TO_CONSOLE is deprecated, use QT_ASSUME_STDERR_HAS_CONSOLE and/or
  QT_FORCE_STDERR_LOGGING instead.`
* The repo already knows the failure mode and already answers it the same way, in the test environment:
  `.github/workflows/build.yml:1223-1229` — *"QtTest on Windows writes to the debug log instead of the pipe when
  stderr has no console attached … Without this line no assertion text can ever be read from a Windows run, which
  makes any fix unfalsifiable"* — sets `QT_FORCE_STDERR_LOGGING: "1"` job-wide (also `:1444`). Nothing set it for
  this script.
* Not the product's socket half: the positive control (phase 2) found the socket in `--control-socket` mode, and
  phase 1 sampled 374-376 times over the measured window with no path-socket held and no socket file anywhere under
  the instance's own world. `control socket listening on` is written to **stdout** by `printf`
  (`src/core/main.cpp:1489`), so its absence was never in doubt.

## The fix

`tests/control-absent-socket.py:92-118`: `STDERR_LOGGING_ENV = {"QT_FORCE_STDERR_LOGGING": "1",
"QT_ASSUME_STDERR_HAS_CONSOLE": "1"}` and `NoSocketInstance.__init__` passes it as the harness's own
`extra_env` seam (line 117-118). The class still removes exactly the one argument of the launch recipe it was
written to remove; the two variables say where this instance's messages are to be read, they do not change what the
instance does. They are Qt's non-deprecated names; a Qt that already writes to stderr ignores them (Qt 5 does), so
the assertion is unchanged and portable. The shared `Instance` was deliberately **not** touched: opening Qt's
message output for ~200 other control tests would change what they read, and none of them needs it.

Test matrix for this fix:

| path | state |
|---|---|
| normal | no-flag instance: no AF_UNIX path-socket held at any of ~375 samples, no socket file under its world, no `control socket listening on`, SIGINT → exit 3, marker gone, no crash report, shutdown notice readable |
| failure | a held path-socket / a socket file / a listening announcement / a wrong exit code / a surviving marker / a crash report / a missing notice — each still its own `problems.add`, unchanged |
| exhaustion / reconfiguration | not applicable: the script starts two processes, no queue, budget or reload path |
| audio thread | no C++ changed at all; the script only starts the binary |
| platform | the probe still SKIPs (77) where there is neither `/proc/net/unix` nor `lsof`; the Qt variables are the portable way to get stderr output on Qt ≥ 6.6 and are ignored elsewhere |

## RED / GREEN, and the proof the test still bites

* **RED (before the fix):** `ctest … EXIT=8` (`test-repro-2.log`), and `python3 tests/control-absent-socket.py
  build/zene` EXIT=1 three times (`direct-default-1/2/3.log`).
* **GREEN (after the fix, with no variables in the caller's environment):** direct run EXIT=0 (`test-green-1.log`),
  and `ctest -R '^ControlAbsentSocket$'` EXIT=0 three times (`ctest-green-1/2/3.log`,
  `ctest-green-final-1.log`).
* **Step 4b as written does not apply and I say so rather than fake it:** there is no product file in this fix, so
  `git diff -- src include plugins > fix.patch` is a 0-byte file (EXIT=0) and `git apply -R fix.patch` refuses it —
  `error: No valid patches in input (allow with "--allow-empty")`, EXIT=128. Reversing nothing proves nothing.
* **The equivalent proof, done instead (temporary mutation, never committed):** the product's notice was removed
  from `src/gui/GuiApplication.cpp:370`, `zene` rebuilt (`build-1-mutation.log`, EXIT=0) and the repaired test
  failed on exactly the assertion the finding reported (`ctest-mutation-red-1.log`, **EXIT=8**):
  `stderr carries no 'Shutting down...' line …`. The line was restored, `git diff -- src/gui/GuiApplication.cpp`
  empty, rebuilt (`build-2-restore.log`, EXIT=0), test **EXIT=0** (`ctest-green-restored-1.log`). The repaired
  channel therefore carries the product's own message and the assertion still catches its loss.
* Neighbours in the family: `ctest -R '^(ControlNegativeControl|ControlSocketIntegration)$'` EXIT=8
  (`ctest-family-1.log`) — `ControlNegativeControl` **Passed** (13.46 s), `ControlSocketIntegration` **Failed**
  4.58 s on `FAIL: plugin.list is not broken down by format: {'ladspa': 10}`, a plugin-format expectation of that
  other script in this build (it has no LV2 host). Pre-existing and unrelated: it never imports this file, which
  is only ever run as `__main__`. Recorded under Other findings.

## Commands and exit codes (all from this session; logs in the log folder named below)

```
cd build/tests && ctest -R '^ControlAbsentSocket$' -V --output-on-failure > test-repro-2.log 2>&1        EXIT=8
QT_QPA_PLATFORM=offscreen python3 tests/control-absent-socket.py build/zene > direct-default-{1,2,3}.log  EXIT=1,1,1
QT_QPA_PLATFORM=offscreen QT_LOGGING_TO_CONSOLE=1  python3 tests/control-absent-socket.py build/zene       EXIT=0
QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 python3 tests/control-absent-socket.py build/zene      EXIT=0
QT_QPA_PLATFORM=offscreen QT_ASSUME_STDERR_HAS_CONSOLE=1 python3 tests/control-absent-socket.py build/zene EXIT=0
QT_QPA_PLATFORM=offscreen python3 tests/control-absent-socket.py build/zene > test-green-1.log             EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$' --output-on-failure > ctest-green-{1,2,3}.log          EXIT=0,0,0
cmake --build build --target zene -j4 > build-1-mutation.log                                             EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$' > ctest-mutation-red-1.log                             EXIT=8
cmake --build build --target zene -j4 > build-2-restore.log                                              EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$' > ctest-green-restored-1.log                           EXIT=0
cd build/tests && ctest -R '^(ControlNegativeControl|ControlSocketIntegration)$' > ctest-family-1.log      EXIT=8
git diff -- src include plugins > fix.patch                                                              EXIT=0 (0 bytes)
git apply -R fix.patch                                                                                   EXIT=128
python3 …/qwen/feature_check.py <worktree> > gates-1.log                                                 EXIT=0
```

Gates (`gates-1.log`, one PASS/FAIL table, RESULT: PASS): fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length — all PASS, complexity
and file-length "no new item in your files".

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** There is no product change to
   revert (see above, `fix.patch` is 0 bytes and `git apply -R` exits 128). The equivalent reversal was run as a
   temporary product mutation: with `qDebug() << "Shutting down...";` removed from `src/gui/GuiApplication.cpp:370`
   and `zene` rebuilt (EXIT=0), the test **FAILS with EXIT=8** on that assertion (`ctest-mutation-red-1.log`); with
   the line restored and rebuilt (EXIT=0) it **PASSES with EXIT=0** (`ctest-green-restored-1.log`). Before the test
   fix the test was red (EXIT=8 ctest, EXIT=1 direct); after it, green 4/4 runs.
2. **Deterministic: no wall-clock timing, sleeps or races.** My change adds no timing of any kind; it sets two
   environment variables on the instance the test already spawns. The script's waits were already bounded polls
   (`wait_for`, `wait_for_exit`, `wait_for_socket`) on process state and the session marker, not sleeps that assume
   an outcome, and the observation window is measured from the positive control's own elapsed time.
3. **Fix at the cause and complete; callers and siblings checked.** The cause is Qt's console gate on a redirected
   stderr, and the fix is at the only place that reads that channel for this instance (`NoSocketInstance`, the
   subclass whose whole purpose is to change the launch recipe). Siblings checked and left alone: the plain
   `Instance` used by phase 2 makes no log assertion, so it needs nothing; the shared harness's `env()` is used by
   ~200 scripts, so it deliberately stays as it is (see Other findings for the wider observation); `zene`'s other
   diagnostics that tests read are `printf`/`fprintf` (`src/core/main.cpp:1484`, `:1489`) and never depended on Qt.
4. **No collateral damage.** No product file changed (`git diff --stat` = `tests/control-absent-socket.py` only),
   so no project file, save format, limit or check is touched; nothing loads differently. The only behavioural
   change is that this one test instance's Qt messages now reach its stderr file on hosts where Qt would otherwise
   drop them; a host whose Qt already logs to stderr ignores both variables.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed as the verdict, but the product facts I relied on are:
   `src/gui/GuiApplication.cpp:367-373` (the SIGINT slot prints and calls `qApp->exit(3)`, the product's only
   producer of exit status 3), `src/core/main.cpp:650` (the handler is installed before the GUI starts), and the
   passing run's own line `SIGINT -> exit=3 … session marker removed=True, crash report written=False`, which
   `crashreporter::endSession()` can only produce on a clean exit path.

## Other findings

* `ControlSocketIntegration` is red on this box, independently of this work:
  `FAIL: plugin.list is not broken down by format: {'ladspa': 10}` (`ctest-family-1.log`). Its own script
  (`tests/control-socket-integration.py:402-409`) reasons about `LMMS_HAVE_LV2`, which this build does not declare.
  Another lane's business; not touched here.
* **The wider point, deliberately not changed here:** on Qt 6.12 every control test that reads app diagnostics out
  of the harness's stderr file currently reads nothing (all app messages are dropped), so such assertions can pass
  or fail for the wrong reason. This run's measurement is in `probe-default-env-stderr.log` (10 lines, all
  ALSA/JACK) versus `probe-force-stderr-env-stderr.log` (31 lines, 11 of them the app's). Setting
  `QT_FORCE_STDERR_LOGGING=1` once in the shared harness would make all of them readable, but it changes what ~200
  scripts observe and needs the whole control suite re-run to prove it; it belongs in its own unit.
* **Unattributed, not reproduced under the harness:** two ad-hoc manual starts of `build/zene` (my own probe
  scripts, not the test) died with SIGSEGV (exit 139) *after* SIGINT and wrote
  `crash-reports/zene-crash-report.txt` (`signal=SIGSEGV(11) fault_addr=0x0 frames=1`); the same probe with
  `QT_FORCE_STDERR_LOGGING=1` exited 3. The test never saw this (its runs: exit 3, no crash report, 8 runs), so I
  cannot attribute it, and the difference between the two probes was the environment only. Worth a look if it
  reappears.
