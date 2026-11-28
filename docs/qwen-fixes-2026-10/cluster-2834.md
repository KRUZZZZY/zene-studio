FALSE-POSITIVE

# Cluster 2834: macro recording includes read-only commands

## Finding

> The observer records every non-`macro.*`/`control.*` invocation without checking whether the command changes
> anything. Read results are discarded when the macro runs, and a failing read can stop later steps.
> Fix: record successful mutating commands only. (`src/gui/ControlCommandsMacros.cpp`:198-203)

On this branch the recorder is never told about a read. The check the finding asks for is not missing; it is the
registry's, one layer above `recordStep`, and it has been there since before the recorder existed. The cited lines
have moved: 198-210 is now `Recording`/`recording()`, and the recorder itself is `recordStep` at 230-237.

## File and line evidence

- `src/gui/ControlCommandsMacros.cpp:230-237` is `recordStep`, the observer: it rejects `workflow.*`/`control.*`,
  enforces the 64-step bound and appends. It is a sink. It does not re-check mutability because its caller already
  did.
- `src/gui/ControlCommandsMacros.cpp:250` (`recordStart`) installs it with
  `ControlRegistry::instance()->setCommandObserver(recordStep)`; `:259` (`stopRecording`) clears it. Those are the
  only product-code calls to `setCommandObserver`; the rest are tests. So `notifyObserver` is the single path into
  the recorder.
- `include/ControlRegistry.h:315-326` is `notifyObserver`:
  `if (m_observer && mutating && ok && m_depth == 0) { try { m_observer(commandId, args); } catch (...) { } }`.
  A **non-mutating** command never reaches the observer; neither does a nested one (`m_depth`) nor one that
  succeeded without changing anything (`ok`).
- `src/core/ControlRegistry.cpp:526-530` computes `changed` (`result.ok`, not a dry run, not a call that changed
  nothing) and makes the one synchronous notification: `notifyObserver(commandId, args, mutating, changed);` at
  line 530. The async second caller is `src/core/ControlTransactions.cpp:122`,
  `notifyObserver(commandId, args, true, true)`, mutating by construction (it runs only for a completed edit,
  `step != 0`).
- `src/core/ControlCommandsTransport.cpp:303-329` registers `transport.get_state` without setting `cmd.mutating`,
  so it keeps the default `bool mutating = false` (`include/ControlRegistry.h:97`). The finding's example read
  therefore cannot satisfy `notifyObserver`'s guard.
- History, both read this session:
  - `acd2f7a28e` introduces the observer **and** the guard (`git show acd2f7a28e:include/ControlRegistry.h` →
    `if (m_observer && mutating && ok && m_depth == 0) { m_observer(commandId, args); }`) and has no `recordStep`
    in `src/gui/ControlCommandsMacros.cpp`.
  - `b9a463ad42` introduces `recordStep`; at that commit the notifier already read
    `notifyObserver(commandId, args, mutating, changed);` (`git show b9a463ad42:src/core/ControlRegistry.cpp`).
  The described behaviour - "records every non-`workflow.*`/`control.*` invocation" - has not existed at any
  commit on this branch.

## Existing regression test

`tests/src/gui/ControlCommandsMacrosTest.cpp:137-166` `recordingIgnoresReadOnlyCommands` (added by `0b02a0b2a9`)
is exactly the finding's "when": it starts a recording, asserts 0 steps, runs `transport.get_state`, asserts still
0 steps, runs `transport.seek` and asserts 1 step, undoes the probe, stops, and asserts the saved workflow holds 1
step. It also asserts `!readCommand->mutating` at `:142`. It passes at HEAD.

## Commands run (round 2)

Round 1 was sent back only because its `proof.json` used string line ranges; every step below was re-run in round 2
and the logs named here are this round's.

| Step | Command | Exit | Log |
|---|---|---|---|
| Build at HEAD | `cmake --build build --target ControlCommandsMacrosTest -j4 > <logs>/build-1.log 2>&1; echo "EXIT=$?" >> <logs>/build-1.log` | 0 | `build-1.log` |
| Test at HEAD | `cd build/tests && ctest -R ControlCommandsMacrosTest --output-on-failure > <logs>/test-1.log 2>&1; echo "EXIT=$?"` | 0 (1/1 passed) | `test-1.log` |
| Red probe: drop the guard | `git diff -- include/ControlRegistry.h > <logs>/guard-experiment.patch` | 0 | `guard-experiment.patch` |
| Rebuild | `cmake --build build --target ControlCommandsMacrosTest -j4 > <logs>/build-2.log 2>&1; ...` | 0 | `build-2.log` |
| Test with the guard gone | `ctest -R ControlCommandsMacrosTest --output-on-failure > <logs>/test-2.log 2>&1; echo "EXIT=$?"` | **8** | `test-2.log` |
| Restore | `git apply -R <logs>/guard-experiment.patch` | 0 | - |
| `git status --porcelain` after restore | empty | 0 | - |
| Rebuild | `cmake --build build --target ControlCommandsMacrosTest -j4 > <logs>/build-3.log 2>&1; ...` | 0 | `build-3.log` |
| Test restored | `ctest -R ControlCommandsMacrosTest --output-on-failure > <logs>/test-3.log 2>&1; echo "EXIT=$?"` | 0 (1/1 passed) | `test-3.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gates-1.log 2>&1; echo "EXIT=$?" >> ...` (1 changed file: this report) | 0 (all PASS) | `gates-1.log` |

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/2834.r2/logs`.

The red probe is the finding's own scenario made real: remove `mutating` from `notifyObserver`'s condition and the
read is recorded. `test-2.log` shows the failure at `ControlCommandsMacrosTest.cpp:150`, actual 1 step against the
expected 0, i.e. `transport.get_state` became a recorded step. Restored, the same test passes (`test-3.log`). This
proves both that the guard is load-bearing and that the existing test is not vacuous. No product file is changed in
the final tree: the probe was reverted with `git apply -R` (EXIT=0) and `git status --porcelain` is empty.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** There is no
   product change to revert. Instead I inverted the guard the finding accuses: with `mutating` removed from
   `notifyObserver`, `ctest -R ControlCommandsMacrosTest` exits **8** and fails
   `recordingIgnoresReadOnlyCommands` at line 150 (`test-2.log`); at HEAD it exits **0** (`test-1.log`,
   `test-3.log`).
2. **Deterministic.** Yes. The test drives `ControlRegistry::invoke` synchronously, reads the resulting playhead
   with `transport.get_state` instead of a clock, and has no sleep, timer or thread. The only nondeterminism
   would be the playhead position itself, and the test only derives a target tick from it and undoes the seek.
3. **Fix at the cause and complete.** No fix: the filtering contract already exists at the single choke point
   (`notifyObserver`, `include/ControlRegistry.h:315-326`) and both of its callers pass the real flags
   (`ControlRegistry.cpp:530`, `ControlTransactions.cpp:122`). I checked the recorder's only installation sites
   (`ControlCommandsMacros.cpp:250`, `:259`) and the read command's registration
   (`ControlCommandsTransport.cpp:303-329`, default `mutating = false` at `include/ControlRegistry.h:97`).
4. **No collateral damage.** Nothing in the final tree changes, so old projects and saved data load exactly as
   before, and no limit or check was added.
5. **Verdict evidence.** The code: `include/ControlRegistry.h:318` (guard), `src/core/ControlRegistry.cpp:526-530`
   (`changed`, the one notification), `src/gui/ControlCommandsMacros.cpp:230-237` (the recorder),
   `tests/src/gui/ControlCommandsMacrosTest.cpp:137-166` (the existing regression), and the history above showing
   the guard predates the recorder.

## Other findings

- `notifyObserver`'s second parameter is named `ok` but receives `changed`
  (`include/ControlRegistry.h:316`, `src/core/ControlRegistry.cpp:530`). Naming only: the behaviour is stricter
  than the name and correct. Not changed here.
- `workflow.save` still accepts a read command as a step when a user writes one deliberately
  (`tests/src/gui/ControlCommandsMacrosTest.cpp:112` treats `transport.get_state` as a valid step). That is the
  documented workflow contract (any registered non-`workflow.*` command); it is not recording, so it is outside
  this finding.
