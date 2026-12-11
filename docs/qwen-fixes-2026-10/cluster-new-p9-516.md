FIXED

# new-p9-516: Shutdown can resize or write through dangling output references

## Verdict: REAL, fixed

Both named completions touched a caller-owned output reference
unconditionally, including on the owner-null path where the operation is
being destroyed without its handler running:

- `src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_socket_recvfrom_op.hpp`
  called `o->endpoint_.resize(o->endpoint_size_)` with no `owner` check.
- `src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_socket_recvmsg_op.hpp`
  assigned `o->out_flags_ = 0` with no `owner` check.

The owner-null path is real: `win_iocp_operation::destroy()`
(`src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_operation.hpp:50-53`)
invokes the completion function as `func_(0, this, asio::error_code(), 0)`,
and the sibling ops already treat that path as untouchable for caller-visible
work - `win_iocp_socket_accept_op.hpp:95` and
`win_iocp_socket_connect_op.hpp:89` both gate their caller-visible effects
behind `if (owner)`. If the local endpoint/flags variable that started the
operation has left scope before the `io_context` is destroyed, the
unconditional accesses above write through a dangling reference.

## Fix (smallest, at the cause)

Each caller-owned write is now behind `if (owner)`, matching the accept and
connect ops:

- recvfrom: `win_iocp_socket_recvfrom_op.hpp:98-101` - resize only when
  `owner` is non-null.
- recvmsg: `win_iocp_socket_recvmsg_op.hpp:92-95` - flags cleared only when
  `owner` is non-null.

`socket_ops::complete_iocp_recvfrom/recvmsg` stay unconditional: they only
read the operation's own cancel token and rewrite the local `ec` copy, never
a caller reference. Behaviour with a live owner is byte-for-byte the old
behaviour (resize to `endpoint_size_`, flags to 0, handler invoked); no
limit, check, command or saved-data change was added. The two vendored
headers are declared in `tests/upstream-modifications.txt` (rows for
`win_iocp_socket_recvfrom_op.hpp` / `win_iocp_socket_recvmsg_op.hpp`, each
marked with this one declared local change and its regression test), the
same way the earlier allocator patch declared its guard.

## Sibling / caller audit

- `win_iocp_socket_recv_op` (`win_iocp_socket_recv_op.hpp`): `do_complete`
  holds no caller-owned output reference (only `state_`, `cancel_token_`,
  its own `buffers_` copy) - nothing to guard.
- `win_iocp_socket_accept_op` and `win_iocp_socket_connect_op`: already
  `if (owner)`-gated (`:95`, `:241`, `:89`) - the pattern this fix copies.
- `reactive_socket_recvfrom_op` / `reactive_socket_recvmsg_op` and the
  `io_uring_*` counterparts: their `do_complete` never touches the endpoint
  or flags; the write happens in `do_perform` while the operation is being
  performed on a live reactor/ring, not on destruction. No change needed.
- Duplicate copy under `plugins/CarlaBase/carla/.../hylia/link/asio/`:
  that tree is a git submodule (`plugins/CarlaBase/carla` in `.gitmodules`;
  excluded by the `tests/all-sources.txt:13` recipe header), so its content
  cannot be committed from this repo. Listed under Other findings.

## Regression test

New: `tests/src/core/AbletonLinkIocpRecvOpTest.cpp` (+ test-only stand-in
`tests/src/core/win32-iocp-host/iocp_windows_stub.hpp`), registered in
`tests/CMakeLists.txt` under `LMMS_HAVE_ABLETON_LINK` + `NOT WIN32`, next to
`AbletonLinkWindowsInterfaceScanTest`, and linked against `ableton_link`.
The vendored IOCP headers are Windows-only (`ASIO_HAS_IOCP` comes from
Windows in `asio/detail/config.hpp:847-857`), so on this host the test
forces `ASIO_HAS_IOCP` and includes the stand-in for the Windows names
(OVERLAPPED, ERROR_* codes, …) before the real op headers - the same route
the interface-scan test takes for the Windows port. It then drives
`do_complete` directly with instrumented fakes: a `FakeEndpoint` counting
`resize()` calls, an `int` sentinel (12345) as `socket_base::message_flags`,
and a handler counting invocations.

Test matrix:

| case | owner | expected |
|---|---|---|
| recvfrom completion | null | no resize, handler not called |
| recvfrom completion | non-null | resize(7) once, handler called |
| recvfrom completion, `operation_aborted` ec | non-null | resize(5) once, handler called with that ec (guard is the owner, not the ec) |
| recvmsg completion | null | flags stay 12345, handler not called |
| recvmsg completion | non-null | flags become 0, handler called |

Exhaustion/reconfiguration do not apply: `do_complete` frees the operation
(`p.reset()`), so an op cannot be completed twice and there is no retry
state. The owner-null path is the only alternative disposition. Audio
thread: this is vendored network completion code, not audio/process code;
the change adds one branch and nothing else (no allocation, lock, log or
wait). Platform: registered only on non-Windows hosts like the scan test;
on Windows the real SDK headers define `ASIO_HAS_IOCP` and the same two
headers compile unchanged apart from the guard.

## Commands and EXIT codes (from the run logs)

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-516.r1/logs/`.
`ctest` run from `build/tests`.

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `cmake --build build --target AbletonLinkIocpRecvOpTest -j4` (before any reconfigure; target not yet generated) | 2 | build-1.log |
| 2 | `cmake -S . -B build` | 97 | build-2-configure.log (bunny-guard refuses lane reconfigure: "configuring is the parent's job") |
| 3 | `cmake --build build --target AbletonLinkAllocatorTest -j4` (triggers the Makefile reconfigure that generates the new target) | 0 | build-3-reconfigure.log |
| 4 | `cmake --build build --target AbletonLinkIocpRecvOpTest -j4` (RED build, unfixed headers) | 0 | build-4.log |
| 5 | `ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (RED) | 8 | test-1-red.log: `recvfromOwnerNullDoesNotResizeEndpoint` FAIL (resizeCalls 1, expected 0) and `recvmsgOwnerNullDoesNotWriteFlags` FAIL (flags 0, expected 12345); 5 passed, 2 failed |
| 6 | `cmake --build build --target AbletonLinkIocpRecvOpTest -j4` (fix applied) | 0 | build-5.log |
| 7 | `ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (GREEN) | 0 | test-2-green.log |
| 8 | `cmake --build build --target AbletonLinkSessionTest AbletonLinkInteropTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest AbletonLinkWindowsInterfaceScanTest -j4` | 0 | build-6-family.log |
| 9 | `ctest -R AbletonLink --output-on-failure` (first run, sibling binaries unbuilt) | 8 | test-3-family.log: 8 Not Run (superseded by #10) |
| 10 | `ctest -R AbletonLink --output-on-failure` (family, all built) | 0 | test-4-family.log: 10/10 passed |
| 11 | `cmake --build build --target zene -j4` | 0 | build-7-zene.log |
| 12 | `git diff -- src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_socket_recvfrom_op.hpp src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_socket_recvmsg_op.hpp > …/logs/fix.patch && git apply -R …/logs/fix.patch` (step 4b) | 0 | fix.patch |
| 13 | `cmake --build build --target AbletonLinkIocpRecvOpTest -j4` (fix reverted) | 0 | build-8-4b-reverted.log |
| 14 | `ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (fix reverted) | 8 | test-5-4b-reverted.log: same 2 FAILs, 5 passed / 2 failed |
| 15 | `git apply …/logs/fix.patch` (step 4b) | 0 | - |
| 16 | `cmake --build build --target AbletonLinkIocpRecvOpTest -j4` (fix reapplied) | 0 | build-9-4b-reapplied.log |
| 17 | `ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (fix reapplied) | 0 | test-6-4b-reapplied.log |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (new files still untracked) | 1 | feature-1.log: fork-sources / all-sources-reproduce FAIL, the recipe derives from `git ls-files` |
| 19 | `git add <the 8 explicit changed paths>` | 0 | - |
| 20 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (again after staging this report, as feature-3.log, same result) | 0 | feature-2.log / feature-3.log: all 8 gates PASS (complexity and file-length: no new item in my files) |
| 21 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-516` (pre-commit) | 1 | submit-1.log: only commit/report/tree items FAIL, gates PASS; rerun after commit, see Self-check |
| 22 | `git apply -R …/logs/fix.patch && cmake --build build --target AbletonLinkIocpRecvOpTest -j4 && ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (re-verification this session) | 8 | test-9-verify-reverted.log: same 2 FAILs; apply EXIT 0, build EXIT 0 |
| 23 | `git apply …/logs/fix.patch && cmake --build build --target AbletonLinkIocpRecvOpTest -j4 && ctest -R AbletonLinkIocpRecvOpTest --output-on-failure` (re-verification) | 0 | test-10-verify-green.log PASS; apply EXIT 0, build EXIT 0 |
| 24 | `ctest -R AbletonLink --output-on-failure` (re-verification family) | 0 | test-11-family-verify.log: 10/10 passed |
| 25 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (re-verification) | 0 | feature-4-verify.log: all 8 gates PASS |
| 26 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-516` (final) | 0 | submit-3.log: RESULT PASS - submit (see Self-check) |

A standalone host probe before the test was written (logs/build-probe4.log)
printed the same shape: owner-null recvfrom resize_calls=1, owner-null
recvmsg flags 12345→0, owner-non-null both correct with handler called.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it.** Step 4b above: reverted (`git apply -R`, EXIT 0) → rebuild
  EXIT 0 → ctest EXIT 8 with exactly
  `recvfromOwnerNullDoesNotResizeEndpoint` and
  `recvmsgOwnerNullDoesNotWriteFlags` failing (test-5-4b-reverted.log);
  reapplied (`git apply`, EXIT 0) → rebuild EXIT 0 → ctest EXIT 0
  (test-6-4b-reapplied.log). The pre-fix RED run (test-1-red.log, EXIT 8)
  showed the same two failures.
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  It calls `do_complete` synchronously on the test thread with
  instrumented fakes (`FakeEndpoint` resize counter, `int` sentinel 12345
  for the flags, `FakeHandler` invocation counter) and a fixed
  `endpoint_size_` (7 / 5) injected by the test - the value WSARecvFrom
  would have written. No socket, thread, timer or clock is involved.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The guard sits in the two `do_complete`s that wrote through caller
  references, copying the existing `if (owner)` pattern of
  `win_iocp_socket_accept_op.hpp:95,241` and `win_iocp_socket_connect_op.hpp:89`.
  `win_iocp_socket_recv_op` has no caller-owned output; the reactive and
  io_uring `do_complete`s never touch the endpoint/flags (writes are in
  `do_perform`); `complete_iocp_recvfrom/recvmsg` touch only the local ec
  and the operation's own cancel token. The Carla submodule copy is out of
  this repo's tree (see Other findings). Family `ctest -R AbletonLink`:
  10/10 pass (test-4-family.log, EXIT 0), and `zene` rebuilds (EXIT 0,
  build-7-zene.log).
- **No collateral damage.** With a non-null owner the behaviour is
  unchanged and test-asserted (resize to the reported size including on
  the `operation_aborted` error path, flags cleared, handler invoked).
  No limit or check was added, no project/save format touched, no control
  command added, and nothing in the change runs on the audio thread. Old
  behaviour outside the owner-null path is identical by construction: the
  only removed executions are the two writes on a path where the handler
  is deliberately not invoked.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable - verdict is
  FIXED on a REAL defect; the pre-fix lines are in the RED logs and in
  `fix.patch` (the `-` side).

`submit_check.py` was run pre-commit (EXIT 1, submit-1.log) with only the
commit/report/working-tree items failing and `gates (feature_check.py)`
PASS; the final run after the commit (submit-3.log, EXIT 0) prints
`RESULT: PASS - submit` with all rows PASS and the five `?` items answered
by this section (the ALREADY-FIXED/FALSE-POSITIVE row is not applicable
because the verdict is FIXED on a REAL defect, evidenced by the pre-fix
lines in `fix.patch` and the RED logs above).

## Other findings

- The identical bug exists in the Carla submodule copy
  (`plugins/CarlaBase/carla/source/modules/hylia/link/asio/detail/win_iocp_socket_recvfrom_op.hpp:90`
  and `win_iocp_socket_recvmsg_op.hpp:83` in this checkout). That tree is
  the `plugins/CarlaBase/carla` git submodule, excluded from this repo's
  sources by the `tests/all-sources.txt` recipe, so it cannot be fixed in
  a superproject commit here; it needs the same two-line guard upstream in
  Carla or in the vendored ableton-link copy there.
