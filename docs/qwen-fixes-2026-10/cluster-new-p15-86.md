FIXED

# cluster new-p15-86: completed io_uring operations left cancellation callbacks pointing into destroyed I/O objects

## Verdict: REAL (fixed)

The finding is correct for the io_uring services in the vendored standalone
asio (`src/3rdparty/ableton-link/asio/`). Before this change, every
`slot.emplace<io_uring_op_cancellation>(...)` registration (7 each in
`detail/io_uring_socket_service_base.hpp`,
`detail/io_uring_socket_service.hpp` and
`detail/io_uring_descriptor_service.hpp`) installed a callback holding
`&impl.io_object_data_` — a pointer at a member of the socket/descriptor
implementation — and no completion path cleared the slot. The callback's
`operator()` then dereferenced `*io_object_data_` on emit, so "start an async
read with a bound cancellation slot, let it complete, destroy the socket,
then emit the still-live signal" read freed implementation storage.

Evidence seen this session:

- Pre-fix callback (`io_uring_socket_service_base.hpp`, class at the old
  line ~618): stored `per_io_object_data* io_object_data_` built from
  `&impl.io_object_data_`, and `operator()` called
  `cancel_ops_by_key(*io_object_data_, ...)`. The descriptor service had the
  identical class and registrations.
- A search for `slot.clear` / `clear_if_handler` across
  `src/3rdparty/ableton-link/asio/` found only the definition of
  `cancellation_slot::clear()` itself: no io_uring completion path
  (`perform_io`, `start_op`, `do_cancel_ops`, `cancel_ops_by_key`,
  immediate completions) withdrew the callback.
- Upstream ASIO states the contract this breaks: "cancellation requests
  made after completion have no effect" (Per-Operation Cancellation
  overview, https://www.boost.org/doc/libs/latest/doc/html/boost_asio/overview/core/cancellation.html).
  The same defect is reported upstream as open issue
  https://github.com/chriskohlhoff/asio/issues/1785
  ("`cancellation_signal::emit()` after the I/O object is destroyed is a
  use-after-free"), including an ASan stack-use-after-scope trace through
  `cancel_ops_by_key` for the epoll leaf services and the note that
  `composed`/`co_composed`/`awaitable` already clear their slots while leaf
  operations are the exception. This fix applies that completion-clearing
  to the io_uring leaf services named in the finding.
- Reproduced deterministically before the fix: with
  `ASIO_HAS_IO_URING_AS_DEFAULT` defined, an `async_wait` on a ready
  socketpair completes through io_uring (`io_context::run()` returns after
  the handler ran, ec=0) yet `cancellation_signal.slot().has_handler()` is
  still 1 afterwards. The QtTest below encodes exactly that observation on
  four paths and failed on all four before the fix (see Commands).

## The fix

Smallest change at the cause, in the vendored asio io_uring layer only
(no product code, no control commands, nothing on the audio thread):

1. Conditional withdrawal of exactly our own callback.
   `asio/cancellation_signal.hpp:37,72` adds `handler_object()` to
   `cancellation_handler_base`/`cancellation_handler<T>` (the installed
   handler object's address, i.e. the existing `cancellation_key_`), and
   `asio/cancellation_signal.hpp:205` +
   `asio/impl/cancellation_signal.ipp:53` add
   `cancellation_slot::clear_if_handler(void*)`, which destroys the slot's
   handler only if it is still that object — a newer callback installed in
   the same slot is never cleared.
   `asio/detail/io_uring_operation.hpp:43-86`: `io_uring_operation` now
   carries the `cancellation_slot_` it was registered with, and
   `clear_cancellation_slot()` withdraws it once (key nulled, so repeat
   calls are no-ops).
2. Withdrawal at every completion transition in
   `asio/detail/impl/io_uring_service.ipp`: `io_queue::perform_io` when an
   op is popped for completion (`:1198`) and in its ENOBUFS drain
   (`:1230`); `do_cancel_ops` for the aborted ops and the first op being
   kernel-cancelled (`:948`, `:956`); `io_uring_service::start_op`'s
   immediate (`perform(false)`) path now goes through the new overload;
   and `shutdown()` drains queued ops' callbacks before abandoning them
   (`:144`). Immediate completions posted by the socket/descriptor
   wrappers (noop buffers, peer already open, bad descriptor/shutdown)
   go through `io_uring_service::post_immediate_completion(io_uring_operation*, bool)`
   (`asio/detail/impl/io_uring_service.hpp:37`), which withdraws first.
   Withdrawal happens before the completion handler runs, so a handler
   that re-arms the same signal for the next operation keeps its new
   callback (covered by the rearm test case).
3. The callback no longer dereferences implementation storage.
   `io_uring_op_cancellation` in
   `asio/detail/io_uring_socket_service_base.hpp:631` and
   `asio/detail/io_uring_descriptor_service.hpp:655` now holds the pooled
   `per_io_object_data` **by value**; `cancel_ops_by_key` takes it by value
   (`asio/detail/io_uring_service.hpp:158`). The pooled io_object is owned
   by the service's `object_pool` (freed objects stay pool-owned), so even
   a callback that is somehow still installed after its implementation is
   destroyed scans a live, empty queue instead of freed socket storage.
   All 21 `slot.emplace` sites (7 socket-base, 7 socket, 7 descriptor)
   pass `impl.io_object_data_` by value and store `slot` in the operation
   (`cancellation_slot_ = slot`, e.g.
   `io_uring_socket_service_base.hpp:244,311,347,421,471,543,591` and
   `io_uring_descriptor_service.hpp:251,326,361,433,519,554,623`).

Deliberately not cleared in `cancel_ops_by_key`: the ops it aborts there
are, by construction, matches for the callback currently executing the
emit; destroying that handler from inside its own `operator()` would end
its lifetime mid-call. Those ops are the documented-misuse case of several
pending operations sharing one signal (the overview allows a signal/slot
pair "at most one operation at a time"); in supported use the set is empty
(the single matching op stays queued for the kernel cancel and is cleared
in `perform_io`). The by-value callback (point 3) makes even that misuse
case memory-safe: the emit scans the pooled queue and finds no live match
once the op has completed.

Residual limits, stated honestly: emitting concurrently with completion
processing on another thread remains governed by ASIO's documented rule
that emit thread-safety follows the I/O object's member functions (no new
race is introduced; local TSan does not run on this box). Two operations
pending at once on one signal remain unsupported as documented upstream;
the conditional clear compares handler-object addresses, and the
thread-local cancellation allocator may reuse an address for a same-size
handler, so that misuse case can still conflate two callbacks — it cannot
dangle, and sequential reuse (the supported pattern) is exact because
clearing precedes the handler that re-arms.

## Test matrix

New deterministic QtTest `tests/src/core/AbletonLinkIoUringCancellationTest.cpp`
(Linux + liburing only; CMake registers it only where liburing is found,
`tests/CMakeLists.txt` in the Ableton Link block). It defines
`ASIO_HAS_IO_URING{,_AS_DEFAULT}` for its own TU; the product build does
not define it, so product behaviour is unchanged. No sleeps or clocks:
readiness is guaranteed (byte already sent, or unopened socket), and
`run_one()` synchronises on the actual completion handler. Assertions
observe `cancellation_slot::has_handler()` while the signal is alive, so
RED is a clean failure, not a crash:

- `completedSocketWaitLeavesNoCancellationHandler`: ready socketpair
  `async_wait` completes via io_uring; slot empty after; socket destroyed;
  emit is a no-op (handler count unchanged).
- `immediatelyCompletedWaitLeavesNoCancellationHandler`: wait on an
  unopened socket completes immediately (bad descriptor posted
  synchronously); slot empty after the completion runs.
- `completedWaitDoesNotClearRearmedCallback`: first completion handler
  re-arms the same signal on a second socket; first cleanup must not clear
  the new callback; emitting then cancels the second wait
  (`operation_aborted`) and leaves the slot empty.
- `descriptorWaitLeavesNoCancellationHandler`: same as the socket case for
  `posix::stream_descriptor` (io_uring descriptor service).

## Commands and EXIT codes (all output in the run log folder)

- Probe (standalone g++ against the vendored headers, ready socketpair):
  build `EXIT=0`; run printed `has_handler_before=1`, handler called with
  ec=0, `has_handler_after=1` — bug reproduced pre-fix.
- RED: `cmake --build build --target AbletonLinkIoUringCancellationTest -j4`
  → `build-4.log EXIT=0`; `ctest -R AbletonLinkIoUringCancellationTest`
  from `build/tests` → `test-red-1.log EXIT=8`, all 4 cases failing only on
  `!cancellationSignal.slot().has_handler()`.
- GREEN: rebuild → `build-green-2.log EXIT=0`; ctest →
  `test-green-2.log EXIT=0` (passed).
- Proof the test catches the bug (procedure 4b):
  `git diff -- <9 product files> > logs/fix.patch` EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild EXIT=0
  (`build-redproof.log`); ctest → `test-redproof.log EXIT=8` (same 4
  failures); `git apply logs/fix.patch` EXIT=0; rebuild EXIT=0
  (`build-greenproof.log`); ctest → `test-greenproof.log EXIT=0`.
- Product rebuild: `cmake --build build --target zene -j4` →
  `build-zene-1.log EXIT=0`.
- Family: built `AbletonLink*` test targets (`build-family-1.log EXIT=0`);
  `ctest -R AbletonLink` → `test-family-2.log EXIT=8` solely because
  `AbletonLinkSessionTest` segfaults in this sandbox: its multicast case
  SKIPs (no datagram delivered on 224.76.78.75:20808) and the test then
  calls `AbletonLinkSession::numPeers()` on a null session. This is the
  pre-existing environment failure documented in
  `docs/qwen-fixes-2026-10/cluster-3213.md:132` and
  `docs/qwen-fixes-2026-10/cluster-new-p15-163.md:110` (identical stack);
  the other 7 AbletonLink tests passed, including this cluster's new one.
- Gates: first `feature_check.py` run `EXIT=1` only on
  fork-sources/all-sources-reproduce because the new test file was not yet
  tracked (`git ls-files` derives the lists); after `git add` of the
  explicit changed paths, rerun → `feature-check-2.log EXIT=0`, table all
  PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length).
  The 9 changed vendored files were declared in
  `tests/upstream-modifications.txt` (existing vendoring entries amended
  with the new-p15-86 patch note) and the new test registered in
  `tests/fork-sources.txt` and `tests/all-sources.txt`.

## Self-check

Answers to the ASK items from `submit_check.py` (run after the first commit
of this report: EXIT=0, RESULT: PASS, no FAIL lines), each with evidence
from this session's logs:

- *The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).* Proven both ways twice. First RED/GREEN:
  `test-red-1.log EXIT=8` (4 cases fail on `has_handler()` after
  completion) → `test-green-2.log EXIT=0`. Then the mechanical revert:
  `git diff -- <9 product files> > logs/fix.patch` EXIT=0,
  `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0
  (`build-redproof.log`), ctest `test-redproof.log EXIT=8` with the same
  four `has_handler()` failures; `git apply logs/fix.patch` EXIT=0,
  rebuild EXIT=0 (`build-greenproof.log`), ctest
  `test-greenproof.log EXIT=0`.
- *The test is deterministic: no wall-clock timing, sleeps or races (name
  the seam).* No sleeps, clocks or polling loops. Each operation is made
  certain to complete (a byte is already in the socketpair, or the socket
  is unopened so completion is posted synchronously), and
  `io_context::run_one()` synchronises on the actual completion handler
  (`tests/src/core/AbletonLinkIoUringCancellationTest.cpp`, `runUntil`
  helper). The asserted state is read from the still-alive signal's slot
  (`has_handler()`), so RED is a clean assertion failure, never a
  timing-dependent crash.
- *The fix is at the cause and complete: every caller and sibling checked.*
  Cause: the io_uring leaf services installed `io_uring_op_cancellation`
  holding `&impl.io_object_data_` and never withdrew it. Siblings checked
  and fixed consistently: all 21 `slot.emplace` sites across
  `io_uring_socket_service_base.hpp`, `io_uring_socket_service.hpp` and
  `io_uring_descriptor_service.hpp` now pass the pooled I/O object by
  value and store the slot in the operation; both callback classes
  (socket-base and descriptor) changed together with
  `cancel_ops_by_key`'s by-value signature (its only callers are those
  callbacks). Completion paths checked one by one in
  `impl/io_uring_service.ipp`: `perform_io` (normal + ENOBUFS),
  `start_op` immediates, `do_cancel_ops` (including the first op),
  `post_immediate_completion` overload covering the socket/descriptor
  wrappers' noop and peer-open paths, fork-restarted ops intentionally
  not cleared (they remain queued), and `shutdown()` draining.
  `cancel_ops_by_key`'s own aborted-op set is deliberately not cleared
  mid-emit (it would destroy the executing callback); in supported use
  that set is empty and the by-value callback keeps even misuse safe —
  reasoned in "The fix" above. Non-io_uring leaf services share the
  upstream pattern but are outside this finding's scope (listed under
  Other findings).
- *No collateral damage: old projects/saved data, added limits.*
  No limits or checks were added, no saved-data format, project loading,
  undo or control-command surface changes; the change is confined to
  vendored asio io_uring internals plus `cancellation_slot` gaining one
  conditional-clear method, and the product build does not enable
  io_uring at all (no `ASIO_HAS_IO_URING` in the build), so the shipped
  `zene` binary's runtime paths are untouched except recompiling the one
  asio-consuming TU against the additive header change. Evidence:
  `cmake --build build --target zene -j4` EXIT=0
  (`build-zene-1.log`); the AbletonLink family (the product path that
  includes these headers) built EXIT=0 and 7 of 8 tests passed, the one
  failure being the pre-existing sandbox multicast segfault documented in
  the report (`test-family-2.log`). Nothing new runs on the audio thread
  and no control commands were added (the snapshot canary is untouched:
  `feature-check-2.log` all PASS).
- *ALREADY-FIXED / FALSE-POSITIVE evidence (if applicable).* Not
  applicable: verdict is FIXED on a REAL bug; the pre-fix evidence is in
  "Verdict: REAL" above.

## Other findings

- The same leaf-operation pattern exists in the non-io_uring services of
  this vendored asio (`reactive_socket_service_base`,
  `reactive_descriptor_service`, `deadline_timer_service`,
  `signal_set_service`, win_iocp) and is upstream issue #1785. The finding
  scoped this job to io_uring, and the product build does not enable
  io_uring, so those services are untouched here; the
  `clear_if_handler` mechanism added in `cancellation_signal.hpp` is the
  reusable piece if they are fixed later. The separate vendored copy
  under `plugins/CarlaBase/carla/source/modules/hylia/link/asio/` is
  likewise untouched.
