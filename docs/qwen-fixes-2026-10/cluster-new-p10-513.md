FALSE-POSITIVE
Cluster new-p10-513 — "Sequenced packet async initiation returns a dangling executor reference"

Verdict: FALSE-POSITIVE. The report's premise — that the inherited
`basic_socket::get_executor()` returns by value, so the initiation getters bind
a reference to a destroyed temporary — does not hold in this tree's vendored
asio (1.38.2). `basic_socket::get_executor()` returns `const executor_type&`
to a stored member, so the initiation getters return a reference to that same
live member. No temporary exists; nothing dangles while the socket lives, and
the initiation objects already dereference the socket pointer `self_` in
exactly the same way.

Evidence (verified by reading the headers this session):
- src/3rdparty/ableton-link/asio/include/asio/basic_seq_packet_socket.hpp:760 — `const executor_type& get_executor() const noexcept { return self_->get_executor(); }` (initiate_async_send)
- src/3rdparty/ableton-link/asio/include/asio/basic_seq_packet_socket.hpp:794 — same pattern in initiate_async_receive_with_flags
- src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:372 — `const executor_type& get_executor() noexcept { return impl_.get_executor(); }` — returns by reference, contrary to the report's premise
- src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:1846 — `impl_` is `detail::io_object_impl<detail::reactive_socket_service<Protocol>, Executor> impl_;` (all platform branches are io_object_impl)
- src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:113 — `const executor_type& get_executor() noexcept { return executor_; }`, and :170 declares the stored member `executor_type executor_;` — no temporary is created anywhere in the chain
- src/3rdparty/ableton-link/asio/include/asio/associated_executor.hpp:111 — associated-executor requirements explicitly allow return type "type or a (possibly const) reference to type", and :144 copies it out by value (`get_associated_executor(const T& t)` returns `type`), so a reference return type is the sanctioned, intended contract
- src/3rdparty/ableton-link/asio/include/asio/basic_io_object.hpp:104 — the by-value `executor_type get_executor()` the report apparently assumed exists only on the legacy basic_io_object, which basic_socket does not use

Siblings checked — identical pattern, so a change would have to be tree-wide, not seq-packet-only:
- src/3rdparty/ableton-link/asio/include/asio/basic_datagram_socket.hpp:1232 (also :1266, :1300, :1334)
- src/3rdparty/ableton-link/asio/include/asio/basic_stream_socket.hpp:1101
- src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:1865 (initiate_async_connect; initiate_async_wait at :1908)

Vendored code: tests/upstream-modifications.txt declares this tree byte-identical
to upstream asio 1.38.2, with hashes in src/3rdparty/ableton-link/MANIFEST.tsv.
Changing these lines would diverge from upstream and from every sibling socket
type using the same pattern, for no behavioural gain. No product change made.

Deterministic probe (compiled and run this session; log: probe-2.log):
- static_assert that decltype(socket.get_executor()) is const executor_type&
- asserted &socket.get_executor() identical across repeated calls (stored-member address)
- The addresses matched (e.g. addr1==addr2), confirming a live stored member, not a temporary.

Commands run (EXIT codes; full output in the run logs folder):
- g++ -std=c++20 -I src/3rdparty/ableton-link/asio/include probe.cpp … ; COMPILE_EXIT=0, RUN_EXIT=0 (probe-2.log). A first probe (probe-1.log) used the wrong executor type (io_context::executor_type instead of the socket's any_io_executor) and failed to compile — corrected, not a product issue.
- python3 feature_check.py <worktree> ; EXIT=0, RESULT: PASS (feature-check-1.log)
- python3 submit_check.py <worktree> new-p10-513 ; see below / log submit-check-1.log

## Self-check
- Regression test FAILS without the fix / PASSES with it: N/A — no product change; verdict is FALSE-POSITIVE. The probe above passes on the unmodified tree, which is itself the evidence that there is no temporary to dangle. A "fix" (by-value return) would change nothing observable and would diverge from upstream vendoring.
- Deterministic, no timing/sleeps/races: the probe is a compile-time static_assert plus address-identity comparison on a live socket; no threads, no clocks, no I/O beyond the socket object itself.
- Fix at the cause and complete / siblings consistent: checked every sibling initiation getter (basic_datagram_socket.hpp:1232, basic_stream_socket.hpp:1101, basic_socket.hpp:1865/:1908) — all use the identical reference pattern against the same reference-returning callee, and that pattern is explicitly permitted by associated_executor.hpp:111. No change made anywhere keeps them consistent by construction.
- No collateral damage: no product code changed; vendored tree stays byte-identical to upstream asio 1.38.2 per tests/upstream-modifications.txt and MANIFEST.tsv. Old projects/saved data unaffected (no code path touched).
- ALREADY-FIXED / FALSE-POSITIVE evidence: basic_socket.hpp:372 (reference return), io_object_impl.hpp:113/:170 (stored member), associated_executor.hpp:111 (reference return explicitly allowed). The by-value getter the report assumed belongs to basic_io_object.hpp:104, a different class basic_socket does not derive from.
- Audio thread / undo / commands: no product change; nothing added to any audio, undo, or command path. No control commands added.

## Other findings
- None within scope. (Note, not a defect: plugins/CarlaBase carries its own older vendored asio copy whose basic_socket::get_executor() at plugins/CarlaBase/carla/source/modules/hylia/link/asio/basic_socket.hpp:366 does return by value — but that is a separate vendored copy outside this finding, and its io_object_impl there likewise returns a stored member, so it is benign for the same reason. Not changed here.)
