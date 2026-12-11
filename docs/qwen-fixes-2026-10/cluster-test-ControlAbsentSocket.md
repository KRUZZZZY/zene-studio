ALREADY-FIXED

Cluster: `test-ControlAbsentSocket`. The finding as handed to this lane carries an
empty title and no body beyond the cluster name (the ctest `ControlAbsentSocket`,
`tests/control-absent-socket.py`), so the claim under test is the one that script
proves: an instance started WITHOUT `--control-socket` holds no socket at all, and
the SIGINT shutdown of such an instance is clean. Both defects that test guards were
already fixed on this branch before this lane started, and both fixes are present in
the tree this session ran:

1. **GUI-exit audio-thread join.** `src/core/main.cpp:1990` calls
   `Engine::stopAudioEngine()` after `app->exec()` returns and before `delete app`;
   `src/core/Engine.cpp:102-108` implements it (`s_audioEngine->stopProcessing()`
   behind a null check) and `Engine::destroy()` calls the same helper at
   `src/core/Engine.cpp:116`; declaration and contract at `include/Engine.h:60-67`.
   Without the join the `AudioDummy` render thread keeps rendering while `main`
   returns and static destructors free
   `AudioEngineWorkerThread::workerThreads`, crashing in
   `drainDeferredPlayHandleEdits()` (the comment at `src/core/main.cpp:1979-1989`
   records the gdb evidence). Landed as ancestor commit
   `a138f4412b` ("Join the audio device thread on the GUI exit path");
   `git merge-base --is-ancestor a138f4412b HEAD` EXIT=0 this session.
2. **SIGINT notice on stderr.** `src/gui/GuiApplication.cpp:372-373`
   `sigintOccurred()` writes "Shutting down..." with `std::fputs`/`std::fflush`
   directly to stderr, so the acknowledgement survives filtered/redirected Qt
   logging (the test instance sets `QT_LOGGING_RULES=*.debug=false`,
   `tests/control-absent-socket.py:138-139`). Landed as ancestor commit
   `b68f51a829`; `git merge-base --is-ancestor b68f51a829 HEAD` EXIT=0.
3. **Slow-platform method control.** The positive-control `control.ping` /
   `control.quit` calls are bounded by `STARTUP_BOUND` (120 s), not one 30 s socket
   read (`tests/control-absent-socket.py:371-384`), which is the arm64 hang shape
   recorded in `tests/evidence/wave3-remaining/linux-arm64-103762607496.txt:22-25`.

No product file was changed by this lane (the two temporary reversions below were
applied, tested, and reversed inside this session; `git status` is clean). The
prior round's own record is `docs/qwen-fixes-2026-10/cluster-testfix-ControlAbsentSocket.md`.

## Evidence this session (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/test-ControlAbsentSocket.r1/logs`)

Fixed tree (base `9e83f6734b`), `ctest -R '^ControlAbsentSocket$'` from `build/tests`:

| run | log | exit |
|---|---|---|
| baseline | `test-1-baseline.log` | 0 |
| baseline repeats 1-3 | `test-baseline-1.log` .. `test-baseline-3.log` | 0, 0, 0 |

Revert proof for component 1: removed only the `Engine::stopAudioEngine();` call at
`src/core/main.cpp:1990` (patch saved as `red-revert-stopAudioEngine.patch`),
rebuilt (`build-2-red.log` EXIT=0), ran the test (`test-2-red.log`):

```
ctest -R '^ControlAbsentSocket$'   -> EXIT=8
  no-flag instance: SIGINT -> exit=-11 after 1.39s, session marker removed=True, crash report written=True
  the instance exited with -11 after SIGINT ... a crash report was written
```

Restored with `git apply -R .../red-revert-stopAudioEngine.patch` (EXIT=0), rebuilt
(`build-3-green.log` EXIT=0), test passed (`test-3-green.log` EXIT=0).

Revert proof for component 2: replaced the `std::fputs`/`std::fflush` pair at
`src/gui/GuiApplication.cpp:372-373` with `qDebug("Shutting down...")` (patch
`red-revert-sigint-notice.patch`), rebuilt (`build-4-notice-red.log` EXIT=0), ran
the test (`test-4-notice-red.log`):

```
ctest -R '^ControlAbsentSocket$'   -> EXIT=8
  no-flag instance: SIGINT -> exit=3 ... crash report written=False
  stderr carries no 'Shutting down...' line, so the SIGINT path did not run ...
```

Restored with `git apply -R` (EXIT=0), rebuilt (`build-5-green-final.log` EXIT=0),
test passed (`test-5-green-final.log` EXIT=0).

Second revert cycle for component 1 (honest repeat): re-applied the
`stopAudioEngine` removal, rebuilt (`build-6-red2.log` EXIT=0) and ran the test
four more times on the unfixed binary: `test-7-red2.log`, `test-red-3.log`,
`test-red-4.log`, `test-red-5.log` all **EXIT=0**. So on this box/build the
unfixed binary failed 1 of 5 runs this session, despite the test injecting
`MALLOC_PERTURB_=165` (`tests/control-absent-socket.py:104-114`, applied via
`Instance.env()` `env.update(self.extra_env)`,
`tests/control_socket_harness.py:250`). The crash is a teardown race (render
thread vs. static destruction); the fixed binary cannot take that path at all and
passed every run: 7 of 7 green runs this session (`test-1-baseline.log`,
`test-baseline-{1,2,3}.log`, `test-3-green.log`, `test-5-green-final.log`,
`test-8-green-final.log`, all EXIT=0; the last after the final restore/rebuild,
`build-7-green-final.log` EXIT=0).

Sibling sanity: `ctest -R '^ControlNegativeControl$'` (`test-6-negative-control.log`)
EXIT=0. Gates: `feature_check.py` (`gates-1.log`) EXIT=0, all PASS
(fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity, file-length).

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES restored
   (exit codes).** For component 1: call removed + rebuild EXIT=0 -> ctest EXIT=8
   (`exit=-11`, crash report, `test-2-red.log`); restored -> EXIT=0
   (`test-3-green.log`). For component 2: notice demoted to `qDebug` -> EXIT=8
   (`test-4-notice-red.log`); restored -> EXIT=0 (`test-5-green-final.log`).
   Caveat, stated from this session's logs: four further runs on the
   component-1-reverted binary passed (EXIT=0 x4), i.e. the red side is
   intermittent here (1/5), not the "5 of 5" the in-code comment at
   `tests/control-absent-socket.py:110` claims from an earlier box. The green side
   passed 7/7. See Other findings.
2. **Deterministic (seam / injected values).** The test injects
   `MALLOC_PERTURB_=165` (`DETERMINISM_ENV`,
   `tests/control-absent-socket.py:114`), `QT_FORCE_STDERR_LOGGING` /
   `QT_ASSUME_STDERR_HAS_CONSOLE` (`:102`) and `QT_LOGGING_RULES=*.debug=false`
   (`:139`); the observation window is measured from the positive control's own
   elapsed time, floored at 8 s (`:529`), not assumed. No assertion depends on a
   wall-clock race on the green side: with the join in place there is no render
   thread alive to race, which is why the fixed binary is 7/7. The red side's
   remaining intermittency is itemised above instead of claimed away.
3. **Fix at the cause, complete, siblings checked.** The cause is one missing
   join on the GUI exit path; the single call site (`src/core/main.cpp:1990`)
   covers every GUI exit because SIGINT (`qApp->exit(3)`,
   `src/gui/GuiApplication.cpp:375`), `control.quit` and a window close all leave
   through `app->exec()` at `src/core/main.cpp:1958`. Sibling paths unchanged and
   consistent: render/script paths still reach `Engine::destroy()`, which calls
   the same `stopAudioEngine()` helper (`src/core/Engine.cpp:116`), and a second
   call is a no-op. This lane changed no product code, so no other caller is
   affected.
4. **No collateral damage.** No product change in this lane, hence no save/load,
   project, undo or command-surface change; nothing was added that any caller
   could trip. The pre-existing product fix only stops/joins the audio device
   thread a few milliseconds earlier on process exit.
5. **ALREADY-FIXED evidence.** `src/core/main.cpp:1979-1990` (join + rationale),
   `src/core/Engine.cpp:102-116`, `include/Engine.h:60-67`,
   `src/gui/GuiApplication.cpp:367-375` (direct-stderr notice), and ancestor
   commits `a138f4412b` and `b68f51a829` (both `merge-base --is-ancestor` EXIT=0
   this session). Realtime: the join runs on the control thread in `main()`
   after `exec()` returns; nothing was added to any render/process function, and
   this lane added nothing at all. Undo/commands untouched; no control command
   added.

## Other findings

* **The teardown-crash red side is not deterministic on this box.** With the
  `stopAudioEngine()` call removed, this session saw 1 failure in 5 runs
  (`exit=-11`, crash report) and 4 clean passes, despite `MALLOC_PERTURB_=165`.
  The comments at `tests/control-absent-socket.py:104-114` and
  `src/core/main.cpp:1987-1988` claim "5 of 5" from an earlier measurement; that
  no longer reproduces here (train-64 base, current load). Follow-up worth a
  lane of its own: repeat the no-flag SIGINT shutdown inside the test (e.g. a
  small loop of fresh instances, each still bounded) so a 20%-per-run defect is
  caught with high probability, or find a stronger seam than the allocator fill.
  Not done here: this lane's verdict is about the product defect, which is fixed
  and green 7/7; a test-strength change was not smuggled into a claim-only
  closure.
* The finding handed to this lane had an empty title and no body; if patrol
  meant something other than the two defects above plus the arm64
  slow-platform method control, that description did not reach this session.
