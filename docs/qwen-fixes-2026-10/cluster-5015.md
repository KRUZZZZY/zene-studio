ALREADY-FIXED

# Cluster 5015 — Completed Windows client threads retained until shutdown

## Decision

The code the finding quotes was real, and it is not the code on this branch. The finding
names `src/core/ControlServerWin32.cpp:351`, where every accepted connection appended a
thread and nothing removed it until shutdown. Commit `3ef17ccc32` ("fix: cap active Windows
control clients (cluster new-p10-85)") replaced that with a capped worker pool whose
completed entries are joined and erased during normal operation. That commit is an ancestor
of this branch's HEAD, and HEAD still contains the reaper.

The finding's own "when" is satisfied without growth: every later connection reaps the
finished workers first, and the list cannot exceed `MaxClients` (64) even if no connection
ever arrives again.

## Evidence from this session

Pre-fix source, saved with `git show 3ef17ccc32^:src/core/ControlServerWin32.cpp >
logs/prefix-accept-loop.cpp` (`SHOW_EXIT=0`). Lines 349-351:

```
		// The connection is complete: give it its own thread and go back to
		// waiting for the next one.  The entry stays until closeWin32() joins it.
		m_win32ClientThreads.emplace_back(&ControlServer::win32ClientLoop, this, pipe);
```

That is exactly the line the finding quotes: one thread per accept, retained until shutdown.

The fix commit is on this branch: `git merge-base --is-ancestor 3ef17ccc32 HEAD` printed
`ANCESTOR_EXIT=0` (`logs/ancestor.log`). `git show --stat 3ef17ccc32` (`STAT_EXIT=0`) shows
it changes `src/core/ControlServerWin32.cpp`, `include/ControlServer.h` and
`tests/src/core/ControlShutdownHookTest.cpp`.

HEAD (`src/core/ControlServerWin32.cpp`, read this session):

- `:381-393` `reapWin32ClientThreads()` walks the list and, for each entry whose
  `finished` flag is set, calls `thread.join()` and `m_win32ClientThreads.erase(worker)`.
- `:473` the acceptor calls `reapWin32ClientThreads()` before applying the cap, so a
  disconnected client frees its slot and its thread resources on the next connection.
- `:474-478` `if (m_win32ClientThreads.size() >= MaxClients)` disconnects and closes the
  just-accepted pipe and `continue`s; no worker, no thread, no buffer is created.
- `:484-491` is the only worker creation site. Its body runs `win32ClientLoop(pipe)` and
  then `worker->finished.store(true, std::memory_order_release)` (`:488`), which is what the
  reaper looks at.
- `:678` `closeWin32()` and `:696-701` join the acceptor first and then every worker still
  present, before clearing the list, so shutdown is the last resort, not the only cleanup.
- `include/ControlServer.h:271-275` defines `Win32ClientWorker { std::thread thread;
  std::atomic<bool> finished; }`; `:279` holds them by `std::unique_ptr` so the vector's
  growth does not move a live `std::thread`; `:104` sets `static constexpr int MaxClients =
  64;`.

The POSIX sibling has the same shape, so the two transports agree: `ControlServer.cpp:191`
defines `reapHungUpClients()` and `:220` calls it when the client count reaches
`MaxClients`.

## The regression test exists (Windows-only)

- `tests/src/core/ControlShutdownHookTest.cpp:389` declares
  `windowsCapsActivePipeClientsAndReusesFreedSlot()`.
- `tests/src/core/ControlShutdownHookTestParts1.h:58-107` defines it: it opens 64 pipe
  clients, asserts that an excess client is disconnected instead of answered, then closes
  one allowed client and asserts the freed slot serves a replacement. The reuse half only
  passes if the acceptor joined and erased the finished worker; otherwise the list is still
  at 64 and the replacement is refused like the excess client.

I did not add a second test. A new Windows-only case would execute zero times on this host,
and the defect is already covered by that case.

## Platform limit

This box is Linux and has no Windows compiler or runtime (`logs/platform-probe.log`):

```
$ which x86_64-w64-mingw32-g++ wine wine64 cl
x86_64-w64-mingw32-g++ not found
/usr/bin/wine
wine64 not found
cl not found
WHICH_EXIT=1
$ uname -srm
Linux 7.3.4-1-cachyos x86_64
```

`wine` alone cannot produce a PE binary, and `src/core/ControlServerWin32.cpp` is entirely
inside `#if defined(Q_OS_WIN)`. The existing Windows regression therefore skips, as the
QtTest log shows:

```
SKIP   : ControlShutdownHookTest::windowsCapsActivePipeClientsAndReusesFreedSlot() the named-pipe client limit is enforced by the Windows transport
Totals: 16 passed, 0 failed, 1 skipped, 0 blacklisted, 143ms
```

So no Windows RED/GREEN pair is claimed. The ALREADY-FIXED verdict rests on the code state
and ancestry above, which is what this verdict needs.

## Commands and exit codes (copied from the logs in `logs/`)

| Command (working directory) | Exit | Result |
|---|---:|---|
| `git merge-base --is-ancestor 3ef17ccc32 HEAD` (worktree) | 0 | `ANCESTOR_EXIT=0` in `logs/ancestor.log` — the fix commit is in this branch. |
| `git show 3ef17ccc32^:src/core/ControlServerWin32.cpp > logs/prefix-accept-loop.cpp` (worktree) | 0 | `SHOW_EXIT=0`; 506 lines; line 351 is the unconditional `emplace_back` the finding names. |
| `git show 3ef17ccc32:src/core/ControlServerWin32.cpp > logs/postfix-accept-loop.cpp` (worktree) | 0 | `SHOW2_EXIT=0`; 537 lines; the file at the fix commit. |
| `git show --stat 3ef17ccc32 > logs/fix-commit-stat.log` (worktree) | 0 | `STAT_EXIT=0`; lists `include/ControlServer.h`, `src/core/ControlServerWin32.cpp`, `tests/src/core/ControlShutdownHookTest.cpp`. |
| `cmake --build build --target zene ControlShutdownHookTest -j4 > logs/build-1.log 2>&1` (worktree) | 0 | `[100%] Built target zene`, `[100%] Built target ControlShutdownHookTest`; log ends `EXIT=0`. |
| `ctest -R '^ControlShutdownHookTest$' --output-on-failure > logs/test-1.log 2>&1` (`build/tests`) | 0 | `100% tests passed out of 1`; log ends `EXIT=0`. |
| `./ControlShutdownHookTest -v1 > logs/test-1-detail.log 2>&1` (`build/tests`) | 0 | `Totals: 16 passed, 0 failed, 1 skipped`; the skipped case is the Windows regression; log ends `EXIT=0`. |
| `ctest -R '^Control(Shutdown\|Readiness\|SocketPathSafety\|OversizedRequestLine\|AbsentSocket)' --output-on-failure > logs/test-2.log 2>&1` (`build/tests`) | 8 | 4/6 passed: `ControlShutdownHookTest`, `ControlShutdown`, `ControlReadiness`, `ControlOversizedRequestLine`. `ControlSocketPathSafety` and `ControlAbsentSocket` failed; see Other findings. |
| `ctest -R '^Control(SocketPathSafety\|AbsentSocket)$' --output-on-failure > logs/test-3.log 2>&1` (`build/tests`) | 8 | The same two fail when run alone, on unmodified HEAD; this lane changed no product file. |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 | `0 changed files`; all eight rows `PASS`; `RESULT: PASS`; log ends `EXIT=0`. |
| `which x86_64-w64-mingw32-g++ wine wine64 cl` (worktree) | 1 | No Windows toolchain; `logs/platform-probe.log`. |

## Test matrix

- **Normal path** — one worker per accepted connection, up to 64. Each worker sets
  `finished` when its loop returns (`ControlServerWin32.cpp:488`); the next accept joins and
  erases it (`:381-393`, called at `:473`).
- **Failure path** — `CreateNamedPipeW` failure stops the acceptor and logs; it creates no
  worker, so it adds nothing to the list.
- **Exhaustion path** — at 64 entries the 65th connection is disconnected and closed before
  a worker exists (`:474-478`); the reaper runs before the cap check, so a finished entry
  frees its slot first.
- **Reconfiguration path** — the acceptor is the only writer of the list and the only
  reaper; `closeWin32()` joins it before touching the workers (`:678`, `:696-701`), and a
  retried `listen()` calls `close()` first, so the list is never mutated by two threads.
- **Audio thread** — untouched. This lane changes no product file, and the control
  transport never runs on the audio thread.
- **Supported-platform build** — `ControlServerWin32.cpp` is Windows-only by design; the
  Linux build compiles only the POSIX transport, which caps and reaps the same way
  (`ControlServer.cpp:191`, `:220`, `include/ControlServer.h:104`).

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with it.* — This
   lane makes no product change, so there is no change of mine to revert and no RED/GREEN
   pair to show. The pre-existing Windows regression covers the defect; on this host it
   reports `SKIP` inside a run that exits 0 (`logs/test-1-detail.log`). I do not claim a
   Windows execution I did not perform.
2. *The test is deterministic: no wall-clock timing, sleeps or races.* — I added no test.
   The existing Windows case uses a bounded 5 s retry loop around `QTest::qWait(10)` to
   observe slot reuse after a disconnect; that is code from `3ef17ccc32`, not this lane,
   and it does not execute here.
3. *The fix is at the cause and complete: every caller and sibling was checked.* — One
   creation site (`:484-491`), one non-shutdown removal (`:381-393`), one caller of it
   (`:473`), and shutdown (`:696-701`). The POSIX sibling (`ControlServer.cpp:191`, `:220`)
   uses the same `MaxClients` value (`include/ControlServer.h:104`), so both platforms agree.
   No code uses `m_win32ClientThreads` outside the acceptor, the reaper and `closeWin32()`.
4. *No collateral damage.* — The commit adds this report only; no product file changes, no
   limit is added or moved, and saved projects and session data are untouched.
5. *ALREADY-FIXED evidence (file:line).* — `src/core/ControlServerWin32.cpp:473` (reap
   before the cap), `:381-393` (join and erase), `:484-491` (only creation, `finished` set at
   `:488`), `:696-701` (shutdown joins), `include/ControlServer.h:104` (`MaxClients = 64`),
   `:271-279` (worker type and list), and the pre-fix line
   `3ef17ccc32^:src/core/ControlServerWin32.cpp:351` the finding quotes, plus
   `git merge-base --is-ancestor 3ef17ccc32 HEAD` → 0.

## Unverified

- Whether the Windows regression executes and passes on a Windows runner: it cannot run on
  this host. The code state it tests is present in this branch.

## Other findings

- `ControlSocketPathSafety` and `ControlAbsentSocket` fail on unmodified HEAD
  (`logs/test-3.log`, exit 8): the app prints prose refusals where the tests expect the
  protocol's typed JSON refusal on stderr, one test also misses a stale-socket unlink line and
  reports a running instance after an over-cap request. Unrelated to this Windows transport
  finding; reported, not fixed.
- `src/core/ControlServerWin32.cpp:484-491`: if the `std::thread` constructor throws
  (`std::system_error` on thread-resource exhaustion), the exception escapes
  `win32AcceptLoop()` and calls `std::terminate`, and the new `Win32ClientWorker` entry stays
  in the list with a non-joinable thread. Out of scope for this finding, reported rather
  than fixed.
