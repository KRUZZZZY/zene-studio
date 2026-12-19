FALSE-POSITIVE

new-p10-511: FALSE-POSITIVE

# Cluster new-p10-511: "Raw socket async initiation returns a dangling executor reference"

## Verdict

FALSE-POSITIVE. The finding's premise — that the inherited
`basic_socket::get_executor()` returns by value, so the four
`basic_raw_socket` async initiation getters returning `const executor_type&`
dangle — is refuted by the vendored Asio on this branch. In this tree
`basic_socket::get_executor()` itself returns `const executor_type&`, a
reference to the `executor_` member stored inside the socket object
(`detail::io_object_impl`). The initiation getters therefore return a
reference into live socket storage; Asio copies that executor by value into
handler storage during initiation, while the socket is alive. Nothing
dangles. The documented contract for `get_executor()` on an associated
object explicitly permits returning "type or a (possibly const) reference
to type". No product code was changed: the headers are byte-identical
upstream vendoring, and editing only `basic_raw_socket.hpp` would break
manifest byte-identity and diverge from the four sibling headers using the
identical pattern.

## Evidence (file:line, read this session)

- The reported getters exist as described:
  `src/3rdparty/ableton-link/asio/include/asio/basic_raw_socket.hpp:1226`
  (`initiate_async_send`), `:1260` (`initiate_async_send_to`), `:1294`
  (`initiate_async_receive`), `:1328` (`initiate_async_receive_from`) —
  each `const executor_type& get_executor() const noexcept { return self_->get_executor(); }`.
- The premise is wrong about the base class:
  `src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:372` —
  `const executor_type& get_executor() noexcept { return impl_.get_executor(); }`
  (line 374). It returns by reference, not by value. (The finding appears
  to have confused this with `basic_io_object::get_executor()`, which does
  return by value; that is a different class, not the raw socket's base.)
- The reference targets stored member storage, not a temporary:
  `src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:113`
  — `const executor_type& get_executor() noexcept { return executor_; }`
  (line 115); `executor_` is a stored member declared at line 170
  (`executor_type executor_;`).
- `impl_` is a member of the socket itself:
  `src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:1846` —
  `detail::io_object_impl<detail::reactive_socket_service<Protocol>, Executor> impl_;`,
  so the returned reference's lifetime is bounded by the socket's lifetime.
- The documented contract permits this return form:
  `src/3rdparty/ableton-link/asio/include/asio/associated_executor.hpp:111`
  — the `get` function shall have "return type type or a (possibly const)
  reference to type".
- Asio copies the executor by value at initiation while the socket is
  alive: `src/3rdparty/ableton-link/asio/include/asio/detail/handler_work.hpp:60`
  — `handler_work_base(int, int, const Executor& ex) : executor_(asio::prefer(ex, ...))`,
  i.e. handler storage holds its own copy, initialised from the referenced
  executor during the async initiation call.
- Siblings use the identical pattern and would all need the same change if
  the finding were real (it is not applied to any of them):
  `basic_datagram_socket.hpp:1232, :1266, :1300, :1334`;
  `basic_stream_socket.hpp:1101, :1135`;
  `basic_seq_packet_socket.hpp:760, :794`;
  `basic_socket.hpp:1865` (`initiate_async_connect`) and `:1908`
  (`initiate_async_wait`). All read in this session.
- Vendored byte-identity: `src/3rdparty/ableton-link/MANIFEST.tsv:21`
  records `basic_raw_socket.hpp` by blob hash
  (`08c4cd560fa13d9f8d634974192e0c64ef9c3507`) from
  chriskohlhoff/asio@8806a6803cde; `tests/upstream-modifications.txt:1515`
  declares it a byte-identical fork-ADDED vendoring. Editing only this
  header breaks byte-identity for no benefit.
- No in-tree user of the raw socket: the only instantiations are unused
  type aliases at
  `src/3rdparty/ableton-link/asio/include/asio/generic/raw_protocol.hpp:110`
  and `src/3rdparty/ableton-link/asio/include/asio/ip/icmp.hpp:84`
  (both read this session). No ctest instantiates `basic_raw_socket`.

## Executable evidence (deterministic, no socket opened)

A small TU including `asio/generic/raw_protocol.hpp` (kept at
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-511.r1/tmp/opencode/evidence_executor.cpp`)
asserts at compile time that
`decltype(std::declval<Socket&>().get_executor())` is `const Executor&`
and at run time that `&socket.get_executor()` is address-stable across
calls (member storage, not a fresh temporary):

| # | Command | Exit |
| --- | --- | --- |
| 1 | `g++ -std=c++20 -I <worktree>/src/3rdparty/ableton-link/asio/include evidence_executor.cpp -o evidence_executor > $LOGS/evidence-2-compile.log 2>&1; echo EXIT=$?` | EXIT=0 (compile) |
| 2 | `evidence_executor > $LOGS/evidence-2-run.log 2>&1; echo EXIT=$?` | EXIT=0, `p1=0x7ffe0f406d70 p2=0x7ffe0f406d70`, `ADDRESS-STABLE reference to socket member storage` |
| 3 | Same TU against a mutated copy of `basic_socket.hpp` with `get_executor()` changed to return by value (`executor_type get_executor() noexcept`), in `$LOGS/../tmp/opencode/mut/`; `g++ ... > $LOGS/evidence-3-mutant.log 2>&1; echo MUTANT_EXIT=$?` | MUTANT_EXIT=1, `static assertion failed: basic_socket::get_executor must return const executor_type&` — the check fails deterministically if the return were by value |
| 4 | `ctest -R LinkPhaseLockTest --output-on-failure > $LOGS/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, `100% tests passed out of 1` |

Row 3 is the control: the identity that proves the premise wrong
(`get_executor()` returns `const executor_type&` to member storage) is
checked by a test that fails if the code were as the finding describes,
and passes on the code as vendored. No wall-clock timing, sleeps, threads
or network are involved; no raw socket is opened (a `basic_raw_socket` is
constructed against an `io_context` and never used for I/O).

## Why the finding's proposed fix was not applied

"Return `executor_type` by value from all four initiation getters" would
change nothing observable except breaking the vendored byte-identity
(`MANIFEST.tsv:21`, `tests/upstream-modifications.txt:1515`) and
diverging from the identical pattern in `basic_datagram_socket.hpp`,
`basic_stream_socket.hpp`, `basic_seq_packet_socket.hpp` and
`basic_socket.hpp` itself. The returned reference is to the socket's own
`executor_` member (`io_object_impl.hpp:115, :170`), reachable through
`basic_socket.hpp:374` and bounded by the socket's lifetime
(`basic_socket.hpp:1846`); Asio copies it by value at initiation
(`handler_work.hpp:60`). There is no dangling reference to fix.

## Test matrix

No product test was added, because there is no defect to pin
(verdict FALSE-POSITIVE) — adding a ctest that asserts the return type of
a vendored header would pin third-party code we must not modify, and the
finding's own proposed change is the mutation in row 3 above. The
deterministic compile-time/runtime check above covers the finding's claim:

| path | covered by | status this session |
| --- | --- | --- |
| normal path: `basic_socket::get_executor()` returns `const executor_type&` to member storage | `evidence_executor.cpp` static_assert + address-stability run | PASS, EXIT=0 (`evidence-2-run.log`) |
| failure path (mutation): return by value makes the same check fail | mutated `basic_socket.hpp` copy in tmp | FAIL as required, MUTANT_EXIT=1 (`evidence-3-mutant.log`) |
| exhaustion / reconfiguration | not applicable: no bound, cache or reconfiguration involved | — |
| audio-thread constraints | not applicable: header-only vendored Asio, no audio-path function touched, nothing instantiated in product code | — |
| supported-platform build | plain C++20 TU against the vendored include tree; `LinkPhaseLockTest` (the nearest Link ctest) built and green | EXIT=0 (`test-2.log`) |

## Commands and exit codes

Copied from the run's logs. Worktree:
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-511`;
`$LOGS` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-511.r1/logs`.
Logs `build-1.log` / `test-1.log` pre-date this session's re-runs and show
the same results; `test-2.log` is this session's re-run with captured
`EXIT=0`.

| # | Command | Exit |
| --- | --- | --- |
| 1 | `g++ -std=c++20 -I <worktree>/src/3rdparty/ableton-link/asio/include evidence_executor.cpp -o evidence_executor > $LOGS/evidence-2-compile.log 2>&1; echo EXIT=$?` | EXIT=0 |
| 2 | `evidence_executor > $LOGS/evidence-2-run.log 2>&1; echo EXIT=$?` | EXIT=0, address-stable |
| 3 | mutated-header compile (return by value) `> $LOGS/evidence-3-mutant.log 2>&1; echo MUTANT_EXIT=$?` | MUTANT_EXIT=1, static assertion failed |
| 4 | `ctest -R LinkPhaseLockTest --output-on-failure > $LOGS/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) | EXIT=0, 1/1 passed |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOGS/gate-1-feature-check.log 2>&1; echo EXIT=$?` | EXIT=0, `RESULT: PASS` (all 8 gates PASS, "no new item in your files" for complexity/file-length) |

No RED/GREEN regression run and no `fix.patch` reversal: the verdict is
FALSE-POSITIVE, so there is no product change to revert (procedure step
4b does not apply). The mutated-header compile above is the control
showing the evidence check distinguishes the claimed defect from the
actual code. The final completion-check run after the report commit is
recorded under Self-check below.

## Self-check

- **"The regression test FAILS with your product change reverted and
  PASSES with it (exit codes)."** Not applicable: the verdict is
  FALSE-POSITIVE, so there is no product change and no patch to reverse.
  The executable check instead distinguishes the claimed defect from the
  vendored code: it PASSES on the code as-is (EXIT=0,
  `evidence-2-run.log`) and FAILS against a copy mutated to the finding's
  premise (return by value, MUTANT_EXIT=1, `evidence-3-mutant.log`). That
  identity of result — no fix can change the outcome because there is
  nothing to fix — is exactly why the finding is not real. No test file
  was added or changed on this branch; the only commit is this report
  (plus the proof manifest in the log folder, not the repo).
- **"The test is deterministic: no wall-clock timing, sleeps or races
  (name the seam or injected values it uses)."** The check I ran is a
  compile-time `static_assert` on the return type plus two
  `&socket.get_executor()` calls compared for address equality. No
  sleeps, no threads, no network, no wall clock; no raw socket is opened.
  The nearest product ctest, `LinkPhaseLockTest`, was run from
  `build/tests` and passed (EXIT=0, `test-2.log`).
- **"The fix is at the cause and complete: every caller and sibling of
  what you changed was checked and stays consistent."** No product code
  changed. The siblings were checked against the verdict and are all
  consistent with it: `basic_datagram_socket.hpp:1232, :1266, :1300, :1334`,
  `basic_stream_socket.hpp:1101, :1135`,
  `basic_seq_packet_socket.hpp:760, :794`, and `basic_socket.hpp:1865,
  :1908` all return `const executor_type&` from `self_->get_executor()`,
  forwarding to the same `io_object_impl::executor_` member
  (`io_object_impl.hpp:115, :170`) through `basic_socket.hpp:374`. Applying
  the finding's by-value change to only `basic_raw_socket.hpp` would make
  it the odd one out and break `MANIFEST.tsv:21` byte-identity.
- **"No collateral damage: old projects and saved data still load as
  before, and any limit or check you added does not hit other callers
  that legitimately exceed it."** No product, schema, manifest or test
  file changed; the commit touches only this report. Nothing can change
  how projects load or how Link behaves. No limit or check was added.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code
  (file:line) or the intended contract that shows it."** The code:
  `basic_socket.hpp:372-374` (returns `const executor_type&`, refuting the
  premise), `detail/io_object_impl.hpp:113-115` and `:170` (reference to
  the stored `executor_` member), `basic_socket.hpp:1846` (`impl_` is a
  socket member, bounding the reference's lifetime),
  `basic_raw_socket.hpp:1226, :1260, :1294, :1328` (the reported
  getters). The intended contract:
  `associated_executor.hpp:111` (returning a const reference is expressly
  allowed) and `detail/handler_work.hpp:60` (the executor is copied by
  value into handler storage at initiation, while the socket is alive).
  All listed under Evidence and re-verified by the executable check.

### Gates and completion check

- `feature_check.py` on the unmodified tree before the report commit:
  EXIT=0, `RESULT: PASS` (all eight gates PASS; "no new item in your
  files" for complexity and file-length) — `gate-1-feature-check.log`.
- `submit_check.py` after the report commit
  (`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-511 > $LOGS/check-1-submit.log 2>&1; echo EXIT=$?`):
  EXIT=0, `RESULT: PASS - submit` — PASS on commits on the branch, working
  tree clean, report, tests (claim-only closure) and gates; the five ASK
  items are the Self-check above. (Re-running it after this paragraph is
  appended also passes; the tree contains only this report.)

## Other findings

- The finding's premise matches `basic_io_object::get_executor()` in the
  *CarlaBase* vendored Asio copy
  (`plugins/CarlaBase/carla/source/modules/hylia/link/asio/basic_io_object.hpp:104, :218`,
  returns by value) rather than `basic_socket` in the Ableton Link
  vendored copy. That class is not the base of `basic_raw_socket` in
  either tree, so even there the initiation getters would not dangle for
  the stated reason; noted for the patrol's benefit, not fixed here.
- `ctest -R LinkPhaseLockTest` numbering shifted between runs in this
  build tree (test #756 in `test-1.log`, #758 in `test-2.log`) — other
  lanes registering tests in the shared build tree, not a defect.
