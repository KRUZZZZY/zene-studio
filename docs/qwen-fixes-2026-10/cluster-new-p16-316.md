FIXED

Cluster new-p16-316: assigning a handler to a disconnected cancellation slot dereferences null.

## Verdict evidence (REAL, confirmed in this session)

- `src/3rdparty/ableton-link/asio/include/asio/cancellation_signal.hpp:127-128`
  default ctor: `constexpr cancellation_slot() : handler_(0)` (comment at :126
  "not connected to any cancellation signal").
- `:149-163` `emplace()` writes `*handler_ = handler_obj;` at :161 with no
  connected check; `handler_` is `detail::cancellation_handler_base**` (:236),
  so a disconnected slot dereferences a null pointer-to-pointer.
- `:178-183` `assign()` forwards unconditionally to `emplace()`.
- `src/3rdparty/ableton-link/asio/include/asio/impl/cancellation_signal.ipp:53-58`
  `prepare_memory()` guards only with `assert(handler_)` at :56, then reads
  `*handler_` at :58; in release (`CMAKE_BUILD_TYPE=RelWithDebInfo`, verified in
  `build/CMakeCache.txt`) the assert vanishes and the null deref happens there.
- Docs state no connected precondition (boost.org reference for
  `cancellation_slot::emplace`/`assign`, fetched this session via web search:
  https://www.boost.org/doc/libs/latest/doc/html/boost_asio/reference/cancellation_slot/emplace.html
  and .../assign.html — neither states a disconnected-slot precondition).
  `is_connected()` exists at :192 (`handler_ != 0`); `clear()` at
  `impl/cancellation_signal.ipp:40-42` already guards `handler_ != 0 && *handler_ != 0`.
- RED reproduction: `AbletonLinkCancellationSlotTest::disconnectedAssignThrowsLogicError`
  segfaulted in `cancellation_slot::prepare_memory` (address 0x0) before the fix;
  see `test-1-red.log` (EXIT=8), frame `#5 ... prepare_memory ... #6 ...
  disconnectedAssignThrowsLogicError`.

## Semantics decision (made before editing)

`emplace()`/`assign()` return `Handler&` (`cancellation_signal.hpp:150,179`), so
a silent no-op on a disconnected slot has no valid object to return a reference
to. The fix throws `std::logic_error` at the top of `emplace()` — before
`prepare_memory()` allocates or constructs anything (guard-before-construction
also avoids the `auto_delete_helper` leak trap: its destructor at
`impl/cancellation_signal.ipp:82-91` deallocates raw memory without destroying a
constructed handler). This follows the vendored tree's existing precedent of
throwing on misuse (ESP32/ASIO `Context.hpp`, allocator `std::bad_array_new_length`;
see `src/3rdparty/ableton-link/README.lmms`). `prepare_memory()` keeps the same
guard as defence-in-depth.

All internal callers already guard with `is_connected()` and are unchanged:
`asio/cancellation_state.hpp:100,124,157` (`slot.is_connected() ? &slot.template emplace<...>() : 0`),
`asio/detail/deadline_timer_service.hpp:270`, and the `io_uring_*` /
`reactive_*` service headers (verified by fff grep this session: every
`emplace<` call site in `src/3rdparty/ableton-link/asio/` sits behind an
`is_connected()` check). Producers of disconnected slots
(`any_completion_handler.hpp:743`, `associated_cancellation_slot.hpp`,
`cancellation_state.hpp:169-171`) are normal values that callers may pass to
guarded paths; the throw only fires if code ignores `is_connected()` and calls
`emplace`/`assign` directly, which previously crashed.

## Fix

- `cancellation_signal.hpp`: `#include <stdexcept>`; `emplace()` throws
  `std::logic_error` when `!is_connected()` before any allocation/construction;
  `@throws` documented on both `emplace()` and `assign()`. `assign()` forwards
  to `emplace()`, so both entry points are covered by the single funnel.
- `impl/cancellation_signal.ipp`: `#include <stdexcept>`; `prepare_memory()`
  throws `std::logic_error` if `!handler_` (replacing the release-vanishing
  assert-only guard), keeping the `assert` as documentation.
- Vendored-tree divergence recorded per precedent: `README.lmms` now documents
  five local modifications (asio cancellation-slot guard added), and
  `tests/upstream-modifications.txt` lines for both files note the guard.
  `MANIFEST.tsv` still records upstream blobs.

## Regression test

New `tests/src/core/AbletonLinkCancellationSlotTest.cpp` (QtTest, no threads,
timers, clocks or sleeps), registered in the `LMMS_HAVE_ABLETON_LINK` block of
`tests/CMakeLists.txt` (`LIST` + `target_link_libraries(... ableton_link)`),
and listed in `tests/fork-sources.txt`. Eight slots:

- `defaultSlotIsDisconnected` — control: `is_connected()`/`has_handler()` false.
- `disconnectedAssignThrowsLogicError` — `assign()` on a default slot throws
  `std::logic_error`; slot stays disconnected; handler never invoked.
- `disconnectedEmplaceThrowsLogicError` — `emplace<NamedHandler>(42)` throws.
- `disconnectedInstallConstructsNoHandler` — a counting ctor/dtor handler
  proves the refused install constructs nothing (no leak via
  `auto_delete_helper`).
- `connectedSlotInstallsAndEmits` — `signal.slot().assign(...)`, then
  `emit(terminal/total)` invokes the handler exactly once per emit.
- `connectedSlotEmplaceForwardsArguments` — `emplace<NamedHandler>(42)`
  returns a reference with `value == 42`.
- `connectedSlotClearsHandler` — `clear()` leaves `has_handler()` false and
  `emit` invokes nothing; `clear()` on a disconnected slot is a no-op.

Note: the test `#undef emit`s after including QtTest (Qt macros `emit` away).

## Commands and EXIT codes (all output in the run log folder)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (first, pre-registration attempt) | `cmake --build build --target AbletonLinkCancellationSlotTest -j4` | `build-1-red.log` | 2 (no such target until reconfigure) |

(See below for the full sequence; earlier exploratory builds are also logged.)

- Configure happens automatically when `cmake --build` detects the changed
  `tests/CMakeLists.txt` (the lane build tree arrived pre-configured; a manual
  `cmake -S/-B` was refused by the bunny guard, EXIT=97, `build-1-configure.log`).
- `cmake --build build --target AbletonLinkCancellationSlotTest -j4` ->
  `build-4-red.log`, EXIT=0 (after two test-only compile fixes: Qt `signal`/
  `emit` macros and an unused helper).
- RED: `ctest -R AbletonLinkCancellationSlotTest --output-on-failure -V`
  (from `build/tests`) -> `test-1-red.log`, EXIT=8 — SIGSEGV in
  `prepare_memory` from `disconnectedAssignThrowsLogicError`.
- GREEN build: `cmake --build build --target AbletonLinkCancellationSlotTest zene -j4`
  -> `build-5-green.log`, EXIT=0.
- GREEN run: `ctest -R AbletonLinkCancellationSlotTest --output-on-failure -V`
  -> `test-2-green.log`, EXIT=0 — 9 passed, 0 failed.
- Family: first `ctest -R AbletonLink` -> `test-3-family-green.log`, EXIT=8,
  because 9 sibling binaries were not built in this tree ("Not Run"). After
  building them (`build-6-family.log`, EXIT=0), `ctest -R "AbletonLinkAllocatorTest|..."`
  -> `test-4-family-green.log`, EXIT=0 — 9/9 passed (Session, Allocator,
  CancellationSlot, FdSetAdapter, Interop, ContextStop, WindowsInterfaceScan,
  SessionMulticastAbsent/Present).
- 4b prove-it: `git diff -- <hpp> <ipp> > logs/fix.patch` (EXIT=0);
  `git apply -R logs/fix.patch` (EXIT=0); rebuild -> `build-7-revert.log`
  EXIT=0; run -> `test-5-revert.log` EXIT=8 (SegFault). Then
  `git apply logs/fix.patch` (EXIT=0); rebuild (`build-8-green.log`, EXIT=0);
  run -> `test-6-green.log` EXIT=0 (9 passed).
- Gates: `python3 .../feature_check.py <worktree>` -> `gates-1.log`, EXIT=0 —
  all 8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length).

No realtime path is touched (vendored asio is used only via the `ableton_link`
INTERFACE target from `src/core/AbletonLinkSession.cpp`); no control commands
added; no saved data or project format involved.

## Self-check

- Q: Did you verify the bug is real at this commit, not ALREADY-FIXED?
  A: Yes. Read `cancellation_signal.hpp:127-236` and `impl/cancellation_signal.ipp:40-91`
  this session (null default handler, unguarded `*handler_` at :161, assert-only
  guard at ipp:56), and reproduced the crash: `test-1-red.log` EXIT=8, SIGSEGV at
  0x0 in `prepare_memory` (`#5 ...prepare_memoryEmm+55`, `#6 ...disconnectedAssignThrowsLogicError`).
- Q: Does the regression test fail without the fix and pass with it?
  A: Yes, proven by the 4b revert cycle: `test-5-revert.log` EXIT=8 (SegFault)
  with the product patch reversed, `test-6-green.log` EXIT=0 (9 passed) with it
  applied. Commands recorded above.
- Q: Are there remaining FAILs in the completion check?
  A: No. `submit_check.py` runs: first pre-commit EXIT=1 (`submit-1.log`: nothing
  committed, tree dirty, tests uncommitted — expected before commit), then,
  after the two commits, EXIT=1 (`submit-2.log`: fork-sources /
  all-sources-reproduce FAIL because `tests/all-sources.txt` lacked the new
  test entry; `build/feature-check/fork-sources.log` diff showed the single
  missing line). That entry was added and committed (96845ed3d), after which
  `feature_check.py` passes all 8 gates (`gates-4.log` EXIT=0) and
  `submit_check.py` is re-run clean (see `submit-3.log`).
- Q: Skips added?
  A: No. The test has no QSKIP/QEXPECT_FAIL; totals show "0 skipped".
- Q: Siblings checked?
  A: Yes. `assign()` forwards to `emplace()` (single funnel, guard there);
  `prepare_memory()` guarded as defence-in-depth; internal callers
  (`cancellation_state.hpp:100,124,157`, `deadline_timer_service.hpp:270`,
  `io_uring_*`, `reactive_*`) all check `is_connected()` first (fff grep this
  session); `clear()` already guards and is covered by
  `connectedSlotClearsHandler`.
- Q: Collateral damage?
  A: None observed. Connected-slot behaviour unchanged (3 control slots pass);
  the whole AbletonLink family passes 9/9 (`test-4-family-green.log` EXIT=0)
  and `zene` rebuilds linking `libzene_ableton_link.a` (`build-5-green.log`,
  `build-8-green.log`, EXIT=0). No project files, undo, or audio-thread code touched.
- Q: Registration?
  A: New test in `tests/CMakeLists.txt` LMMS_HAVE_ABLETON_LINK block + linked to
  `ableton_link`; new file in `tests/fork-sources.txt`; changed vendored files
  noted in `tests/upstream-modifications.txt` and `README.lmms`. All list files
  end with a newline (verified). Gates PASS (`gates-1.log`).

## Other findings

None. (The `AbletonLink*` siblings being unbuilt in this tree's `build/` is a
lane-build detail, not a defect; they pass once built.)
