ALREADY-FIXED

# Cluster 5016: Idle Windows peers can hold workers indefinitely

The finding describes `ControlServerWin32.cpp` as it was before commits `ad4affecad`
("bound Windows control client idle I/O") and `24f2274d25` ("match Windows client deadline
policy"). Both are ancestors of this branch's HEAD `3436a808b6`. No product code was changed.

## Evidence (file:line at HEAD)

- `include/ControlServer.h:96` - `ClientIdleTimeoutMs = 30000`, documented as the idle/read/write deadline.
- `src/core/ControlServerWin32.cpp:173-177` - `nextClientIdleDeadlineMs()` builds the deadline from `ControlServer::ClientIdleTimeoutMs`.
- Client stops sending: `waitForRead` (`:246-270`) waits with `clientIdleWaitMs(*idleDeadlineMs)` (`:253`). On `WAIT_TIMEOUT` for a non-subscribed peer it falls through to `CancelIoEx` + `GetOverlappedResult` and returns false (`:266-268`). `win32ClientLoop` then breaks and closes the pipe (`:520-523`, `:538-540`), so the worker ends and the acceptor reaps it (`:460`).
- Client stops reading a reply: `writeAll` (`:182-205`) passes `clientIdleWaitMs(*idleDeadlineMs)` to `waitForIo` (`:198-199`). Only progress (`written > 0`) refreshes the deadline (`:202`). Event writes get a fresh period per write (`:571`).
- Server-thread dispatch wait is bounded: `win32Dispatch` (`:655-661`, `kDispatchWaitMs` = 30000).
- The only remaining `INFINITE` wait is the acceptor's pending `ConnectNamedPipe` (`:446-447`). It belongs to the listener, not a client worker, and the quit event ends it.
- A quiet event subscriber is exempt from the idle read deadline (`:260-263`). This is the same intended policy as POSIX, `src/core/ControlServer.cpp:332-334`, so it is not a defect.
- Partial-line trickling does not extend the deadline (`:535`), matching POSIX (see `docs/qwen-fixes-2026-10/cluster-5009.md`).
- Existing regression tests, `Q_OS_WIN` only: `ControlShutdownHookTestParts1.h:126` `anIdleNamedPipePeerIsDisconnected` and `:179` `aTrickledIncompleteNamedPipeRequestDoesNotExtendTheDeadline`. They are declared at `ControlShutdownHookTest.cpp:382-386`.

## Verification limits (unverified)

This host is Linux with no MinGW, MSVC or Windows SDK (see `docs/qwen-fixes-2026-10/cluster-new-p10-87.md`). The Windows named-pipe code and its two tests were NOT compiled or run in this session. The ALREADY-FIXED verdict rests on reading the code above and the history. The Linux test run below covers only the POSIX build and the source-scan slots; the named-pipe slots are compiled out.

## Commands (build and ctest run by the delegate; I read the logs)

```
cmake --build build --target ControlShutdownHookTest -- -j4 > logs/build-1.log 2>&1   # EXIT=0 (log ends "Built target ControlShutdownHookTest")
cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure > logs/test-1.log 2>&1   # EXIT=0 ("100% tests passed out of 1")
```

`logs` = /home/kruzzzzy/.config/kads/zene/state/runs/5016.r1/logs. The gate table is below.

## Delegation

Haiku found the two Windows slots in the test parts and ran build-1 and test-1. I read both logs' tails and the test line refs myself. Everything else, including the verdict and this report, is mine.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1` gave EXIT=0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```
