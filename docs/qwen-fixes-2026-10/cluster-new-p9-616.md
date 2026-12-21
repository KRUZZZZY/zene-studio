FIXED

## Verdict

REAL, fixed. The explicit-timer `cancel_after` initiation shared one timer
object between every outstanding operation, so a later initiation removed an
earlier operation's timeout wait.

## Evidence (pre-fix code)

- `src/3rdparty/ableton-link/asio/include/asio/impl/cancel_after.hpp` (pre-fix
  lines 92-99 and 112-119): `initiate_cancel_after_timer` called
  `timer->expires_after(timeout)` and passed `*timer` by reference into
  `timed_cancel_op`. `expires_after()` cancels any pending wait on that timer.
- `src/3rdparty/ableton-link/asio/include/asio/detail/timed_cancel_op.hpp:89`:
  each operation does `timer_.async_wait(...)` on that shared reference.
- `timed_cancel_op.hpp:299-304` + `:117-130`: the timer handler ignores the
  wait's `error_code` and calls `handle_timer()`, which emits the
  cancellation to the main operation. So the aborted first wait cancelled the
  first operation outright instead of merely losing its timeout.
- `timed_cancel_op.hpp:106-110`: on completion an operation calls
  `timer_.cancel()`, which on the shared timer would abort the *other*
  operation's wait the same way.
- Reproduced deterministically (details below): with two operations
  outstanding on one supplied timer, the first completed with
  `operation_aborted` as soon as the second was initiated and the context was
  polled, although its one-hour timeout had not elapsed.

No product code uses this overload today (a worktree search for `cancel_after`
finds only the vendored asio definitions and their registration entries), so
this was a latent defect in the vendored library, not a live DAW fault.

## Fix

Each operation now gets its own timer, constructed from the supplied timer's
executor (which is all the supplied timer is for: upstream Asio documents the
explicit timer as the way to supply the timer's executor when the operation
does not specify one - https://www.boost.org/latest/doc/html/boost_asio/history.html,
Asio 1.31.0 entry; the same rationale is visible in-tree because the
non-timer overload already constructs a per-operation
`basic_waitable_timer{executor, timeout}`).

- `src/3rdparty/ableton-link/asio/include/asio/impl/cancel_after.hpp:80-104`
  and `:111-126`: both `initiate_cancel_after_timer` overloads now build
  `basic_waitable_timer<Clock, WaitTraits, Executor>(timer->get_executor(), timeout)`
  by value into `timed_cancel_op`; the `expires_after()` on the shared timer
  is gone. A comment at `:80-82` records why.
- Sibling checked and fixed the same way:
  `src/3rdparty/ableton-link/asio/include/asio/impl/cancel_at.hpp:80-109` and
  `:111-132` had the identical `expires_at()` on the shared supplied timer;
  they now construct a per-operation timer from
  `timer->get_executor()` and the expiry.
- Sibling in the same adapter family, found while checking callers:
  `src/3rdparty/ableton-link/asio/include/asio/cancel_after.hpp:160` -
  `partial_cancel_after_timer::operator()` passed `timeout_` where the
  `cancel_after_timer` constructor expects the timer reference, so that
  overload did not compile when instantiated. It now passes
  `timer_, timeout_, cancel_type_`, matching `partial_cancel_at_timer`
  (`cancel_at.hpp:158`). Verified by the scratch compile/run in
  `partial-compile-1.log` below (kept out of the committed test so the
  committed regression still fails at *runtime*, not at compile time, without
  the product fix).

Behaviour retained: the operation still times out (or is cancelled at the
expiry) exactly as before, on the supplied timer's clock and executor, for a
single operation and for sequential reuse of one supplied timer. Only the
cross-operation interference on a concurrently shared timer is removed.

## Regression tests

Added to the existing `tests/src/core/AbletonLinkAllocatorTest.cpp` (already
registered and linked against `ableton_link`):

- `cancelAfterSharedTimerKeepsEarlierOperationPending` (:146, :321) - two
  steady-timer waits outstanding on one supplied timer, one-hour timeouts;
  after initiating the second and polling, neither handler has fired.
- `cancelAfterCompletionDoesNotCancelOtherOperation` - an already-due
  operation completes successfully while a second operation stays pending.
- `cancelAfterExplicitTimerStillTimesOut` - normal path: a zero timeout on
  the explicit timer still cancels the pending operation.
- `cancelAtSharedTimerKeepsEarlierOperationPending` - the `cancel_at`
  sibling of the main case.

Determinism: the tests only ever call `io_context::poll()` (via
`pumpContext`, test file :123-129) with already-due (0 ms) or one-hour
expiries. `poll()` returns once no handler is ready; there is no `run()`
wait, no sleep and no wall-clock race - the only timing assumption is that
now + 1h is in the future. Outcomes are snapshotted before cleanup
cancels, so a failing assertion cannot leave handlers referencing dead
locals. No skips added (`0 skipped` in every QtTest totals line). All
operations are initiated and polled on the one test thread; local TSan does
not run on this box, and no shared state is added by the fix (each operation
owns its timer object inside its existing `timed_cancel_op`).

## Commands and EXIT codes (all output in the run log folder)

- `cmake --build build --target AbletonLinkAllocatorTest -j4` (build-1.log) EXIT=0
- `ctest -R AbletonLinkAllocatorTest --output-on-failure` from `build/tests`
  (test-1.log) EXIT=8 - RED: `cancelAfterSharedTimerKeepsEarlierOperationPending`
  FAIL (`'firstPending' returned FALSE`), `cancelAtSharedTimerKeepsEarlierOperationPending`
  FAIL; the zero-timeout normal-path case PASSed, showing the harness itself works.
- After the fix: build-2.log EXIT=0; test-2.log (`ctest -R AbletonLinkAllocatorTest`)
  EXIT=0, 100% passed.
- Partial-adapter scratch check (partial-compile-1.log): g++ build of a
  two-operation `partial_cancel_after_timer` program BUILD_EXIT=0, run
  RUN_EXIT=0 (`partial_pending=1`).
- `cmake --build build --target zene -j4` (build-3.log) EXIT=0 - the vendored
  header is also included by the `zene_ableton_link` translation unit, which
  rebuilt cleanly.
- Procedure 4b proof that the test catches the bug:
  - `git diff -- <3 product headers> > .../logs/fix.patch` EXIT=0
  - `git apply -R .../logs/fix.patch` EXIT=0
  - rebuild (build-4-red.log) EXIT=0
  - `ctest -R AbletonLinkAllocatorTest` (test-4-red.log) EXIT=8 - same two
    FAILs as the initial RED run.
  - `git apply .../logs/fix.patch` EXIT=0
  - rebuild (build-5-green.log) EXIT=0
  - `ctest -R AbletonLinkAllocatorTest` (test-5-green.log) EXIT=0 - PASS.
- Family check: build-6-family.log EXIT=0 (Session/Interop/WorkDispatcher/
  ContextStop targets); test-6-family.log EXIT=8 only because
  `AbletonLinkEsp32RunnerTest` and `AbletonLinkWindowsInterfaceScanTest`
  binaries had not been built yet ("Not Run", not failures - the other seven
  tests passed). After building them (build-7-family2.log EXIT=0),
  test-7-family2.log EXIT=0, both passed. So the whole `ctest -R AbletonLink`
  family passes.
- Gates: `python3 .../feature_check.py <worktree>` (feature-check-1.log)
  EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS; no new complexity/file-length items).

Registration: the three vendored headers are declared in
`tests/upstream-modifications.txt:6552` (appended at the end, tab-separated,
file ends with a newline), following the precedent of the Beats.hpp entry at
:6540. The test file already existed in `tests/fork-sources.txt` /
`tests/CMakeLists.txt`, so no new-source registration was needed.

## Self-check

- Regression test fails without the fix and passes with it: procedure 4b
  above - reverted product patch gives ctest EXIT=8 (test-4-red.log, the two
  shared-timer cases FAIL), restored patch gives EXIT=0 (test-5-green.log);
  the initial RED run before any fix was likewise EXIT=8 (test-1.log).
- Deterministic: only `io_context::poll()` with injected 0 ms / 1 h
  expiries (test file :123-129); no sleeps, `run()` waits or threads.
- Fix at the cause and complete: both initiation overloads in
  `impl/cancel_after.hpp` and the identical sibling in
  `impl/cancel_at.hpp`, plus the broken `partial_cancel_after_timer`
  overload, were changed together (see Fix above); callers searched - no
  product caller of either explicit-timer adapter exists.
- No collateral damage / no new limit: see below; single and sequential
  supplied-timer use still times out normally.
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable - the verdict is
  FIXED, with the pre-fix code cited under "Evidence" above.
- Realtime/audio thread: no product audio code changes. The changed headers
  are only instantiated from operation initiation (Link session thread), and
  constructing a per-operation timer is exactly what the non-timer overload
  already did (`impl/cancel_after.hpp:47-50` pre-fix numbering); no new
  allocation, lock, wait or log on any render path.
- Undo/commands: none touched; no control commands added.
- Saved data / old projects: no file format, project loading or persisted
  state changes; the change is confined to how a vendored async adapter
  builds its internal timer.
- Limits added: none. Legitimate single and sequential use of one supplied
  timer is unchanged (covered by `cancelAfterExplicitTimerStillTimesOut`
  and by the cleanup phases of every case); concurrent reuse now works
  instead of being rejected, per the finding's first suggested fix.
- Unverified: compile on Windows/MSVC and macOS was not run here (Linux
  build only, plus `zene` relink). The APIs used (`get_executor()`,
  `basic_waitable_timer(executor, duration/time_point)`) are the same ones
  the in-tree non-timer overloads use
  (`basic_waitable_timer.hpp:214`, `:256`), so the platform risk is limited
  to the hosted CI build.
- Other findings: none beyond the `partial_cancel_after_timer` compile bug
  fixed and described above.
