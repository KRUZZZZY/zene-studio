ALREADY-FIXED

# Cluster 5014 — Windows accepts an unbounded number of simultaneous clients

## What the finding says and what the code does now

The finding describes the Windows accept loop as starting one client thread per accepted
pipe without ever counting them. That was true of the code the finding was written
against, and it is not true of this branch.

Proof from the pre-fix source, taken with `git show 3ef17ccc32^:src/core/ControlServerWin32.cpp`
(saved to `logs/prefix-accept-loop.cpp`, `SHOW_EXIT=0`), lines 349-352:

```
349    // The connection is complete: give it its own thread and go back to
350    // waiting for the next one.  The entry stays until closeWin32() joins it.
351    m_win32ClientThreads.emplace_back(&ControlServer::win32ClientLoop, this, pipe);
352  }
```

Line 351 is exactly the line the finding names: an unconditional thread per accepted
connection, with no count and no cap. The vector only grew until shutdown.

On this branch (HEAD `3436a808b65a59d362b15837adc1308ea67bf675`), the same region reads
(`logs/head-cap-lines.txt`, `SNAPSHOT_EXIT=0`):

- `src/core/ControlServerWin32.cpp:460` — `reapWin32ClientThreads();` joins and erases
  workers that have finished, so a peer that disconnected frees its slot first.
- `src/core/ControlServerWin32.cpp:461-466` — `if (m_win32ClientThreads.size() >= MaxClients)`
  disconnects and closes the just-accepted pipe and `continue`s: no worker, no thread, no
  per-client buffer.
- `src/core/ControlServerWin32.cpp:471-476` — the only place a client thread is created,
  reached only when the cap check above passed.
- `src/core/ControlServerWin32.cpp:368-381` — `reapWin32ClientThreads()` is the one place a
  worker leaves the list before shutdown (join + erase), so the list length is the live
  client count.
- `src/core/ControlServerWin32.cpp:665-685` — `closeWin32()` joins the acceptor and then
  every remaining worker, so no thread outlives the server.
- `include/ControlServer.h:94` — `static constexpr int MaxClients = 64;`, the declared cap
  the finding says is not enforced.
- `src/core/ControlServer.cpp:218-227` — the POSIX sibling has enforced the same cap since
  before this finding; the Windows path is now consistent with it.

The change came in commit `3ef17ccc32 fix: cap active Windows control clients (cluster
new-p10-85)`, which is an ancestor of this branch's HEAD
(`git merge-base --is-ancestor 3ef17ccc32 HEAD` → `EXIT=0`, `logs/ancestor.log`). Its diff
adds `reapWin32ClientThreads()`, the `>= MaxClients` refusal, the `Win32ClientWorker`
completion flag, and the Windows regression test.

## The regression test for this defect already exists

- `tests/src/core/ControlShutdownHookTest.cpp:372` declares
  `windowsCapsActivePipeClientsAndReusesFreedSlot()`.
- `tests/src/core/ControlShutdownHookTestParts1.h:58-107` defines it: it connects
  `ControlServer::MaxClients` (64) pipe clients, asserts an excess client is disconnected
  instead of answered, then closes one allowed client and asserts the freed slot serves a
  replacement.

I did not add a second test: the defect is already covered, and a second Windows-only case
would run zero times on this host just like the existing one.

## Platform limit: the Windows test cannot execute here

This box is Linux, and there is no Windows compiler or runtime
(`logs/platform-probe.log`):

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
inside `#if defined(Q_OS_WIN)` (line 703). The existing Windows regression therefore skips,
which the QtTest log shows:

```
SKIP   : ControlShutdownHookTest::windowsCapsActivePipeClientsAndReusesFreedSlot() the named-pipe client limit is enforced by the Windows transport
Totals: 15 passed, 0 failed, 1 skipped, 0 blacklisted, 130ms
```

No product change was made in this lane, so there is no RED/GREEN pair to report for it: I
did not reverse, rebuild or run anything and call it proof of a behaviour I could not
execute. What is proven here is the code state (above) and that the test family builds and
passes on this platform (below).

## Commands and exit codes (copied from the logs in `logs/`)

| Command | Exit | Result |
|---|---:|---|
| `git merge-base --is-ancestor 3ef17ccc32 HEAD` (worktree root) | 0 | `EXIT=0` in `logs/ancestor.log` — the fix commit is in this branch. |
| `git show 3ef17ccc32^:src/core/ControlServerWin32.cpp > logs/prefix-accept-loop.cpp` | 0 | `SHOW_EXIT=0`; line 351 is the unconditional `emplace_back` the finding names. |
| `git show 3ef17ccc32:src/core/ControlServerWin32.cpp > logs/postfix-accept-loop.cpp` | 0 | `SHOW2_EXIT=0`; the fixed file at the fix commit. |
| `cmake --build build --target zene ControlShutdownHookTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 | `Built target zene`, `Built target ControlShutdownHookTest`; log ends `EXIT=0`. |
| `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?` | 0 | `1/1 Test #102: ControlShutdownHookTest ... Passed`, `100% tests passed out of 1`, log ends `EXIT=0`. |
| `cd build/tests && ./ControlShutdownHookTest -v1 > logs/test-1-detail.log 2>&1; echo EXIT=$?` | 0 | `Totals: 15 passed, 0 failed, 1 skipped`; the skipped case is the Windows cap regression. |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS` (all six script gates plus complexity and file-length: "no new item in your files"). |
| `which x86_64-w64-mingw32-g++ wine wine64 cl` | 1 | No Windows toolchain; `logs/platform-probe.log`. |

## Test matrix (why nothing further is added)

- **Normal path** — up to 64 concurrent local peers are served, one worker each; unchanged
  by this lane.
- **Exhaustion path** — the 65th peer's pipe is disconnected and closed before a worker or a
  buffer exists (`ControlServerWin32.cpp:461-466`); covered by
  `windowsCapsActivePipeClientsAndReusesFreedSlot` on Windows.
- **Reconfiguration path** — a peer that disconnects marks its worker `finished`; the next
  accept reaps it (`:368-381`) and the slot serves the next peer (second half of the same
  test). Shutdown joins every remaining worker (`:665-685`).
- **Realtime/audio thread** — untouched: no file under `src/core/AudioEngine*`,
  `src/core/Song*`, transport, recording or undo state was changed, and the control transport
  runs no code on the audio thread.
- **Supported-platform build** — `ControlServerWin32.cpp` is Windows-only by design; the
  Linux build compiles only the POSIX transport, which already caps at
  `ControlServer.cpp:218-227`. A Windows build is required to execute the Windows test, and
  this host has no Windows compiler (above).

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with it (exit
   codes).* — This lane made no product change, so there is nothing to revert: the branch at
   HEAD already contains the cap, and reversing nothing would rebuild the same binary. The
   regression for the defect is `windowsCapsActivePipeClientsAndReusesFreedSlot`, and on
   this Linux host it reports `SKIP` inside a run that exits 0 (`logs/test-1-detail.log`). I
   have no Windows RED/GREEN pair and do not claim one.
2. *The test is deterministic.* — I added no test. The pre-existing Windows case uses a
   bounded 5 s retry loop around `QTest::qWait(10)` only to observe slot reuse after a
   disconnect; that is existing code from commit `3ef17ccc32`, not mine, and it does not run
   here.
3. *The fix is at the cause and complete.* — The one worker-creation site is
   `ControlServerWin32.cpp:471-476`, guarded by the cap at `:461`; the only non-shutdown
   removal from the worker list is the reaper at `:368-381`; `closeWin32()` at `:665-685`
   joins the acceptor first and then all workers. The POSIX sibling
   (`ControlServer.cpp:218-227`) uses the same `MaxClients` constant, so both platforms agree
   on 64. No caller of `MaxClients` was left uncapped.
4. *No collateral damage.* — Nothing in this lane changes behaviour: the diff is this report
   only. The cap's effect on legitimate users is unchanged from the accepted fix: 64
   simultaneous local peers, and a freed slot is reusable immediately on the next accept.
   Saved projects and session data are not touched by a transport-level limit.
5. *ALREADY-FIXED evidence.* — `src/core/ControlServerWin32.cpp:461-466` (refusal before a
   worker starts), `:471-476` (the only thread creation), `:368-381` (reaping),
   `include/ControlServer.h:94` (`MaxClients = 64`), plus the pre-fix line
   `3ef17ccc32^:src/core/ControlServerWin32.cpp:351` that the finding quoted, and
   `git merge-base --is-ancestor 3ef17ccc32 HEAD` → 0.

## Unverified

- Whether the Windows regression actually executes and passes on a Windows runner: it cannot
  run on this host. The earlier lane's report
  `docs/qwen-fixes-2026-10/cluster-new-p10-85.md` records the same limitation and was closed
  BLOCKED for that reason, even though its product change is committed as `3ef17ccc32`.

## Other findings

- `src/core/ControlServerWin32.cpp:471-476`: if `std::thread`'s constructor throws
  (`std::system_error` on thread-resource exhaustion), the exception escapes
  `win32AcceptLoop()` and calls `std::terminate`, and the just-added `Win32ClientWorker`
  entry stays in the list with a non-joinable thread. Out of scope for this finding (it is
  not about an unbounded accept path), reported rather than fixed.
- `docs/qwen-fixes-2026-10/cluster-new-p10-85.md` carries `BLOCKED` as its verdict although
  its fix is committed and in this branch; its outstanding item is Windows-only execution,
  which no lane on this host can supply.
