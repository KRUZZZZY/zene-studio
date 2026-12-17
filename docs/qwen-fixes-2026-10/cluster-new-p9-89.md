FIXED

Cluster new-p9-89: Closing the POSIX listener leaves its notifier enabled until deferred deletion.

## Verdict evidence

REAL, confirmed in this session before the fix:

- `src/core/ControlServerSocket.cpp:466-467` (pre-fix) created
  `m_notifier = new QSocketNotifier(m_listenFd, QSocketNotifier::Read, this)`
  (enabled by default) and connected `activated` to `onNewConnection`.
- `src/core/ControlServerSocket.cpp:496-505` (pre-fix) in `ControlServer::close()`:
  `m_notifier->deleteLater(); m_notifier = nullptr;` with no preceding
  `setEnabled(false)`, immediately followed by `::close(m_listenFd); m_listenFd = -1;`
  — the fd integer is freed while the still-enabled notifier is pending
  deferred deletion.
- `src/core/ControlServer.cpp:211-213` `onNewConnection()` accepts on whatever
  `m_listenFd` currently holds, so a same-turn `listen()` reusing the fd integer
  can be woken spuriously by the stale notifier.
- Sibling reference: `src/core/ControlServer.cpp:187-188` `Client::retire()`
  already does `setEnabled(false)` before `deleteLater()` for both client
  notifiers. A search for `Notifier->deleteLater` / `notifier->deleteLater` in
  `src/core/*.cpp` found only the client pair (correct) and this listener site.

## Fix

One line in the POSIX branch of `ControlServer::close()`
(`src/core/ControlServerSocket.cpp:498`), inside the existing `if (m_notifier)`
guard, mirroring `Client::retire()`:

```cpp
m_notifier->setEnabled(false);
m_notifier->deleteLater();
```

The guard keeps idempotent `close()` and the destructor-time `close()`
(`src/core/ControlServer.cpp:180`) safe; the notifier is parented to the server,
so disabling it during destruction is safe. The Win32 path (`closeWin32()`) has
no notifier and is unchanged.

## Regression test

`closingListenerDisablesNotifierBeforeDeferredDeletion` in
`tests/src/core/ControlShutdownHookTest.cpp` (declaration) and
`tests/src/core/ControlShutdownHookTestParts1.h` (definition, using the existing
`#define private public` seam to reach `m_notifier`):

- listen() on a temp-dir socket, capture `server.m_notifier`, count its
  `activated` emissions;
- `close()`, then immediately (before any `processEvents`) assert the captured
  notifier `isEnabled() == false` — the contractual assertion;
- same-turn re-listen: new notifier differs and is enabled, old stays disabled;
- connect a client, one bounded `processEvents` pass, assert the old notifier
  fired 0 times;
- double `close()` is idempotent.

No sleeps, wall-clock timing, or races: the primary assertion is synchronous
state observed before the event loop can run the DeferredDelete.

## Commands and EXIT codes

Logs are in the run log folder (`new-p9-89.r1/logs`), numbered files.

RED (test written, product code untouched):

    cmake --build build --target ControlShutdownHookTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
    EXIT=0
    # run from build/tests:
    ctest -R ControlShutdownHook --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?
    EXIT=8
    FAIL! ControlShutdownHookTest::closingListenerDisablesNotifierBeforeDeferredDeletion()
      '!oldNotifier->isEnabled()' returned FALSE.
      (close() left the listener notifier enabled until deferred deletion)
      Loc: tests/src/core/ControlShutdownHookTestParts1.h(496)

GREEN (fix applied):

    cmake --build build --target ControlShutdownHookTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$?
    EXIT=0
    ctest -R ControlShutdownHook --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?
    EXIT=0  (100% tests passed)

Procedure 4b proof (test catches the bug):

    git diff -- src/core/ControlServerSocket.cpp > .../logs/fix.patch; echo EXIT=$?   (EXIT=0)
    git apply -R .../logs/fix.patch; echo APPLY_REVERSE_EXIT=$?                      (APPLY_REVERSE_EXIT=0)
    cmake --build build --target ControlShutdownHookTest -j4 > .../logs/build-3-reverted.log 2>&1; echo EXIT=$?
    EXIT=0
    ctest -R ControlShutdownHook --output-on-failure > .../logs/test-3-reverted-red.log 2>&1; echo EXIT=$?
    EXIT=8 (same FAIL at Parts1.h(496))
    git apply .../logs/fix.patch; echo EXIT=$?                                       (EXIT=0)
    cmake --build build --target ControlShutdownHookTest zene -j4 > .../logs/build-4-restored-and-zene.log 2>&1; echo EXIT=$?
    EXIT=0
    ctest -R ControlShutdownHook --output-on-failure > .../logs/test-4-restored-green.log 2>&1; echo EXIT=$?
    EXIT=0

Sibling family:

    cmake --build build --target ControlServerDrainTest -j4 > .../logs/build-5-drain.log 2>&1; echo EXIT=$?
    EXIT=0
    ctest -R ControlServer --output-on-failure > .../logs/test-6-controlserver-family.log 2>&1; echo EXIT=$?
    EXIT=0  (ControlServerDrainTest passed; an earlier run before that target was
             built exited 8 with "Not Run" — see test-5-controlserver-family.log —
             and was rerun after building it)

Gates:

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?
    EXIT=0
    PASS fork-sources, all-sources-reproduce, no-upstream-regression,
         check-namespace, no-tautology, doc-figures, complexity, file-length
    RESULT: PASS

## Self-check

- Decision with evidence: REAL — pre-fix code at ControlServerSocket.cpp:496-505
  quoted above; RED run fails at the exact assertion this session (EXIT=8).
- Deterministic regression test: fails without the fix (EXIT=8, both the initial
  RED and the 4b revert), passes with it (EXIT=0). No sleeps/timing; the primary
  assertion reads `isEnabled()` synchronously after `close()`, before any
  `processEvents()` can run the DeferredDelete. Seam: the existing
  `#define private public` test seam reaches `server.m_notifier` directly.
- Fix at the cause, siblings checked: the only other `deleteLater()` on a socket
  notifier in src/core is `Client::retire()` (ControlServer.cpp:187-188), which
  already disables first; the listener site now matches it. Windows path has no
  notifier. Guard preserved for idempotent/destructor close().
- No collateral damage: one added line disables a notifier that is being deleted
  anyway; no saved/project data, limits, or wire behaviour change. No new control
  commands, so no ControlCommandsSnapshot impact.
- Realtime/undo: `close()` runs on the control/GUI thread path, not the audio
  thread; `setEnabled(false)` on an already-owned notifier adds no allocation,
  lock, or logging to any realtime path. No undo involvement.
- Registration: no new product files; changed files were already registered
  (feature_check fork-sources PASS). Gates pass (EXIT=0 above).
- Skipped test cases: none added. The new case returns early on non-UNIX
  platforms so no `QSKIP` was added; on this POSIX host it runs fully.
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable — the verdict is FIXED,
  and the pre-fix code citation above (ControlServerSocket.cpp:496-505) plus the
  RED runs are the evidence the bug was live on this branch.

## Other findings

None.
