FIXED

# cluster new-p21-99-port - a throwing shutdown hook aborts the remaining hooks

Verdict: REAL, fixed at the one place that runs the hook store.

## The defect (code as it stood)

`src/core/ControlRegistryShutdown.cpp:93-105` drained the process-lifetime store and then called
each hook in a bare loop:

```cpp
const QVector<ShutdownHookEntry> hooks = shutdownHooks();
shutdownHooks().clear();
for (const ShutdownHookEntry& entry : hooks)
{
    if (entry.hook) { entry.hook(); }   // <- nothing catches
}
```

A hook that throws therefore propagates out of `runShutdownHooks()` and every hook after it never
runs. The store was already cleared (`:100`), so no later pass can run them either. That
contradicts the documented contract "Runs every registered hook once, in registration order, and
clears them." (`include/ControlRegistry.h:313-314`) and it lands on the route the hook exists for:

- `src/core/ControlSession.cpp:204` - the last-resort guard calls
  `ControlRegistry::instance()->runShutdownHooks()` from inside a `QTimer::timeout` slot and then
  `std::_Exit(EXIT_FAILURE)`. An exception escaping a Qt-invoked slot ends the process, so the
  remaining hooks are lost with no cleanup.
- The hooks that can be in the store at that point: `ControlServerSocket.cpp:452` and
  `ControlServerWin32.cpp:376` register `[this]() { close(); }`, which is the only thing that
  unlinks the control socket on that route; `CollabSession.cpp:129` registers
  `resetToIdle()` (host/client/portmap teardown, `std::thread` joins) first, so a throw there
  dropped the socket hook.
- Any of them can throw: they are arbitrary `std::function` closures over teardown code that
  allocates and joins threads (`std::bad_alloc`, `std::system_error` from `std::thread`), and
  `CollabSession::resetToIdle()` (`CollabSession.cpp:158-172`) runs `m_host->stop()`,
  `m_client->leave()` and four `unique_ptr` resets.

This is not one of the by-design items in the brief (it is not the provenance journal, undo
coalescing, the async ack, the boolean-parameter rule, the first-save `reversible` flag, empty
tempo maps, fx-id renumbering or the id:-1 wire reply).

## The fix

`src/core/ControlRegistryShutdown.cpp:101-119`: each hook runs inside its own `try`/`catch (...)`.
Nothing else changes - the take-and-clear-before-running rule, the registration order, the ids,
`addShutdownHook`, `removeShutdownHook` and `shutdownHookCount` are untouched, and no header
changed (its stated contract now holds). The catch is deliberately silent: it runs while Qt
widget teardown, plugin destructors and the audio thread are being stopped, where a diagnostic
would allocate and re-enter Qt, and the process is exiting anyway.

Siblings and callers checked:

- `runShutdownHooks` has exactly two callers: `ControlSession.cpp:204` (the quit guard above) and
  the test suite. Nothing on the audio path - `process`, `renderPeriod`, play handles and mixer
  channels never reach it.
- The store itself is written only by `addShutdownHook`/`removeShutdownHook` and read only here;
  `ControlRegistry::destroy()` (`src/core/ControlRegistry.cpp:138-145`) does not run hooks, so
  there is no second drain site to fix.

## Test matrix

| path | case | evidence |
| --- | --- | --- |
| normal | existing `removalIsTargetedAndTheStoreIsDrainedOnce` (two hooks, order, drained once) | test-3.log PASS |
| failure | `aThrowingHookDoesNotAbortTheRemainingHooks` - middle hook throws, both neighbours run once, nothing escapes | red test-2/test-6, green test-3/test-7 |
| exhaustion | `everyThrowingHookIsContainedAndTheStoreIsDrainedOnce` - every hook throws, store still drained once | red test-2/test-6, green test-3/test-7 |
| reconfiguration | `aThrowingHookThatReregistersLeavesTheNewHookForTheNextPass` - a hook re-registers then throws; its hook survives to the next pass and the later sibling still ran | red test-2/test-6, green test-3/test-7 |
| audio thread | `runShutdownHooks` is not reachable from render/process/play code; the fix adds a `try`/`catch`, no allocation, lock, wait or log | grep of callers, `src/core/ControlSession.cpp:204` |
| platforms | plain C++20 `try`/`catch`, no platform code, no new file; GCC here, MSVC/MinGW compile the same construct | build-3.log, build-5.log |

New code: `tests/src/core/ControlShutdownHookTestParts2.h:83-146` (three cases) with their
declarations at `tests/src/core/ControlShutdownHookTest.cpp:483-492` and the helper
`runShutdownHooksEscapingException()` at `ControlShutdownHookTest.cpp:391-406`. No skip, no
timing, no sleep: each case asserts on counters its own hooks increment, and the escape is
observed by a `try`/`catch` around the call.

## Commands and EXIT codes (all run in this session)

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-99-port`
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-99-port.r2/logs`

Baseline (no edits yet):

- `cmake --build . --target ControlShutdownHookTest -j4` -> build-1.log, EXIT=0
- `ctest -R ControlShutdownHookTest --output-on-failure` (from build/tests) -> test-1.log, EXIT=8
  (15 passed, 1 failed: the pre-existing `aLargeReplyWithBoundedTailIsSentCompletely` path-length
  case below; my three cases did not exist yet)

RED - tests added, fix not yet written:

- `cmake --build . --target ControlShutdownHookTest -j4` -> build-2.log, EXIT=0
- `ctest -R ControlShutdownHookTest --output-on-failure` -> test-2.log, EXIT=8
  `FAIL! ... aThrowingHookDoesNotAbortTheRemainingHooks() ... Parts2.h(93)`,
  `... everyThrowingHookIsContainedAndTheStoreIsDrainedOnce() ... Parts2.h(111)`,
  `... aThrowingHookThatReregistersLeavesTheNewHookForTheNextPass() ... Parts2.h(137)`
  each with `a hook's exception escaped runShutdownHooks()`

GREEN - fix written:

- `cmake --build . --target ControlShutdownHookTest -j4` -> build-3.log, EXIT=0
- `ctest -R ControlShutdownHookTest --output-on-failure` -> test-3.log, EXIT=8 (18 passed; the
  only failure is the pre-existing path-length case), and with a temp path short enough for an
  AF_UNIX socket:
- `TMPDIR=/dev/shm ctest -R ControlShutdownHookTest --output-on-failure` -> test-4.log, EXIT=0
  (100% tests passed)

4b - prove the test catches the bug:

- `git diff -- src/core/ControlRegistryShutdown.cpp > .../logs/fix.patch` -> EXIT=0
- `git apply -R .../logs/fix.patch` -> EXIT=0 (only the product file reverted)
- `cmake --build . --target ControlShutdownHookTest -j4` -> build-4.log, EXIT=0
  (`Building CXX object src/CMakeFiles/zene_api.dir/core/ControlRegistryShutdown.cpp.o`)
- `ctest -R ControlShutdownHookTest --output-on-failure` -> test-5.log, EXIT=8
- `TMPDIR=/dev/shm ctest -R ControlShutdownHookTest --output-on-failure` -> test-6.log, EXIT=8
  (only the three new cases fail, same three `Loc:` lines as test-2.log)
- `git apply .../logs/fix.patch` -> EXIT=0
- `cmake --build . --target ControlShutdownHookTest -j4` -> build-5.log, EXIT=0
- `TMPDIR=/dev/shm ctest -R ControlShutdownHookTest --output-on-failure` -> test-7.log, EXIT=0

App and related tests still build and pass:

- `cmake --build . --target zene -j4` -> build-6.log, EXIT=0
- `cmake --build . --target ControlServerDrainTest -j4` -> build-7.log, EXIT=0 (the target was
  configured but had never been built in this tree: test-8.log shows `Not Run`, EXIT=8)
- `TMPDIR=/dev/shm ctest -R 'ControlShutdown|ControlServerDrain' --output-on-failure` ->
  test-9.log, EXIT=0 (ControlShutdownHookTest, ControlServerDrainTest, ControlShutdown: 3/3)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` ->
  gates-1.log, EXIT=0, `RESULT: PASS` (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and
  file-length: "no new item in your files")

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes):
  reverted -> test-6.log `TMPDIR=/dev/shm ctest -R ControlShutdownHookTest` EXIT=8 with the three
  new cases failing at Parts2.h(93), (111), (137); restored -> test-7.log, same command, EXIT=0.
  The default-TMPDIR pair is test-5.log EXIT=8 / test-3.log EXIT=8 (the extra failure there is the
  pre-existing path-length case, which fails identically at baseline in test-1.log).
- The test is deterministic: no wall clock, no sleeps, no threads. The escape is observed with a
  `try`/`catch` in `runShutdownHooksEscapingException()`; the "did the other hooks run" evidence is
  a counter each hook increments exactly once, and the "drained once" evidence is
  `shutdownHookCount()` plus a second pass that must change nothing. Ordering follows registration
  order, which is what the product guarantees.
- The fix is at the cause and complete: `runShutdownHooks` is the only loop over the store
  (`src/core/ControlRegistryShutdown.cpp:44-58` is the store, `:60-90` the add/remove/count), its
  callers are `ControlSession.cpp:204` and the tests, and `ControlRegistry::destroy()`
  (`ControlRegistry.cpp:138-145`) does not run hooks. The header's contract is unchanged and now
  true for a throwing hook as well.
- No collateral damage: no header changed, so no other target's code changed; no project or saved
  data format is touched (this code runs at process exit only), and no limit or check was added
  that could reject a caller. `zene` relinks and builds (build-6.log EXIT=0), and the related
  control-shutdown/server tests pass (test-9.log EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable, the verdict is FIXED.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> new-p21-99-port` -> submit-1.log, EXIT=0, `RESULT: PASS - submit` (commits on the
  branch, clean tree, report, changed tests, gates all PASS), with every ASK item above answered
  here.

## Other findings

- Pre-existing, unrelated to this cluster: `ControlShutdownHookTest::aLargeReplyWithBoundedTailIsSentCompletely`
  (`tests/src/core/ControlShutdownHookTestParts1.h:397-401`) builds its socket path from
  `QDir::tempPath()`; this run jail's `TMPDIR` is 70 characters, so the path is 108 bytes and
  `ControlServer::listen()` refuses it (`the limit is 107`). It fails identically before the fix
  (test-1.log) and after it (test-3.log), and the whole suite passes when the temp path is short
  (`TMPDIR=/dev/shm`, test-4.log and test-7.log, EXIT=0). A shorter temp base inside the case would
  remove the environment dependency; not changed here because it is outside this finding.
- `ControlServerDrainTest` was configured but not built in this build tree, so a first family run
  reported it `Not Run` (test-8.log, EXIT=8). Built it (build-7.log, EXIT=0); it passes (test-9.log).
