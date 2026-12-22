BLOCKED

The original promoting bar reported a segmentation fault after the test had printed that both role cases and `cleanupTestCase` passed. Its log is `/home/kruzzzzy/.config/kads/zene/state/runs/train/20261222T112614387Z/bar.log:5552`; no stack trace appears in that output. The bar's focused run passed (`focused-3.log`). The crash's instruction, thread and object are therefore unknown. `coredumpctl --no-pager list DawProjectMixerRoleImportTest` exited 1 with `No journal files were found. No coredumps found.` A usable crash dump or a deterministic reproduction with a stack is needed to establish the cause and prove a repair. A passing isolated test does not refute the observed crash.

The fixture starts the engine at `tests/src/core/DawProjectMixerRoleImportTest.cpp:51` but does not call `Engine::destroy()` before its main returns at line 96. `src/core/Engine.cpp:96` starts processing; `Engine::destroy()` at line 114 stops and tears down engine objects. This is a plausible shutdown-lifetime lead, not a demonstrated cause of the crash. The original role assertions were left intact and no speculative product or test change was made. The importer's role mapping is at `src/core/DawProjectSession.cpp:182` and is reached during import at line 634; inspection does not establish why the process died after the test.

Evidence from this session (logs under `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-DawProjectMixerRoleImportTest.r1/logs`):

- `cmake --build build --target zene DawProjectMixerRoleImportTest` — exit 0 (`build-1.log`).
- `cd build/tests && ctest -R '^DawProjectMixerRoleImportTest$' --no-tests=error --output-on-failure` — exit 0 (`test-1.log`), one selected test.
- `coredumpctl --no-pager list DawProjectMixerRoleImportTest` — exit 1 (`coredump-1.log`); no journal or dump available in this environment.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — exit 0 (`feature-1.log`), all eight gates passed on the unchanged tree.

The crash was not reproduced here, and no regression red/green demonstration, load-matched measurement, or ThreadSanitizer run was performed. The full suite was left to the train as instructed.

## Other findings

The unpaired fixture initialization is worth checking first when a crash stack or controlled reproduction is available; this report does not assert that it caused the failure.

## Self-check

- Regression red/green: not available; no fix or new regression test was made because the crashing interleaving and cause are unknown. The existing focused test passed with exit 0.
- Determinism: no deterministic seam for the reported process-exit crash was established. The two role checks in the existing test did pass in the original bar before the crash.
- Cause and completeness: not established; the fixture's missing teardown is a lead only. No caller or sibling is claimed fixed.
- Collateral damage: no product or test code was changed, and no new limit or check was added. Project load and render were not separately tested.
- Already-fixed / false-positive evidence: not applicable; the observed segfault is real and is not classified as either.

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> testfix-DawProjectMixerRoleImportTest` exited 1 (`submit-1.log`): gates and other mechanical checks passed, but `tests added or changed` failed. This check does not exempt a blocked investigation. No test was changed merely to satisfy it; the missing deterministic crash reproduction remains the blocker.
