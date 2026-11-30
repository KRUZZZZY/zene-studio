FALSE-POSITIVE

# Cluster new-p20-105 — "Socket `async_wait` drops per-operation cancellation"

## The finding

`src/3rdparty/ableton-link/asio/include/asio/detail/reactive_socket_service_base.hpp:193`
(historical line), quoted from Luna's patrol:

> `async_wait` obtains the handler's cancellation slot but never registers a cancellation
> callback. A cancellation signal therefore cannot cancel this wait.
> ... Attach a cancellation slot to a socket, start `async_wait(wait_read)`, then emit
> cancellation before data arrives. The handler remains pending until readiness or
> whole-socket cancellation.
> Fix: Register `reactor_op_cancellation` for the wait's actual operation type.

## Verdict: FALSE-POSITIVE

The registration the finding asks for is already in that function, keyed to the wait's own
operation type, in the revision this tree ships — and it works when run. The line number
does not land on `async_wait` in this copy (`:193` is a blank line inside the synchronous
`wait()`), so the report was written against a different revision of asio; the copy this
branch builds already has the callback.

Evidence, all read or executed this session at `HEAD` = `34b5e30a24` (the commit named in
`proof.json`).

### 1. The registration is there, with the wait's operation type

`src/3rdparty/ableton-link/asio/include/asio/detail/reactive_socket_service_base.hpp:199-249`:

```cpp
  template <typename Handler, typename IoExecutor>
  void async_wait(base_implementation_type& impl,
      socket_base::wait_type w, Handler& handler, const IoExecutor& io_ex)
  {
    ...
    associated_cancellation_slot_t<Handler> slot
      = asio::get_associated_cancellation_slot(handler);
    ...
    int op_type;
    switch (w)
    {
    case socket_base::wait_read:
      op_type = reactor::read_op;
      break;
    case socket_base::wait_write:
      op_type = reactor::write_op;
      break;
    case socket_base::wait_error:
      op_type = reactor::except_op;
      break;
    default:
      p.p->ec_ = asio::error::invalid_argument;
      start_op(impl, reactor::read_op, p.p,
          is_continuation, false, true, false, &io_ex, 0);
      p.v = p.p = 0;
      return;
    }

    // Optionally register for per-operation cancellation.          <-- :238
    if (slot.is_connected())                                        //  :239
    {                                                               //  :240
      p.p->cancellation_key_ =                                      //  :241
        &slot.template emplace<reactor_op_cancellation>(            //  :242
            &reactor_, &impl.reactor_data_, impl.socket_, op_type); //  :243
    }                                                               //  :244
                                                                    //  :245
    start_op(impl, op_type, p.p, is_continuation,                   //  :246
        false, false, false, &io_ex, 0);
    p.v = p.p = 0;
  }
```

The callback does exactly what the finding says is missing — it cancels by descriptor,
per-descriptor data, operation type and cancellation key
(`reactive_socket_service_base.hpp:706-736`):

```cpp
  class reactor_op_cancellation                     //  :707
  {
    ...
    void operator()(cancellation_type_t type)       //  :719
    {
      if (!!(type & (cancellation_type::terminal
              | cancellation_type::partial
              | cancellation_type::total)))
      {
        reactor_->cancel_ops_by_key(descriptor_,    //  :726
            *reactor_data_, op_type_, this);        //  :727
      }
    }
```

`reactor_op` carries the key the registration writes (`asio/detail/reactor_op.hpp:34-35`,
`void* cancellation_key_;`), and the reactor this platform uses implements the targeted
cancel (`asio/detail/epoll_reactor.hpp:149-154`,
`ASIO_DECL void cancel_ops_by_key(socket_type descriptor, per_descriptor_data&, int op_type, void* cancellation_key);`).

### 2. The file is upstream asio 1.38.2, unmodified

`src/3rdparty/ableton-link/README.lmms` says every vendored file except three (none of them
this one) is a byte-identical copy. Checked directly (`logs/evidence-1-code.log`):

```
manifest: asio/include/asio/detail/reactive_socket_service_base.hpp  chriskohlhoff/asio@8806a6803cde7054c3049d3666d3ec36786568c5  74eed1fa42026ec78450bdb3fdc3eeb3469f7a78
local git hash-object: 74eed1fa42026ec78450bdb3fdc3eeb3469f7a78
```

`git blame -L 238,244` attributes the whole registration block to the vendor import commit
`3fe2d9bac7` ("vendor Ableton Link 4.1 + asio 1.38.2", the only commit that touches the
file). So nothing on this branch added or removed it: the code is upstream's, and it was
never broken here.

### 3. Runtime: the wait is cancelled, and removing that block reproduces the reported hang

A scratch program (source kept at
`logs/demo-asio-cancel.cpp`; the scratch build tree was deleted afterwards) binds a loopback
UDP socket, starts `async_wait(wait_read)` through `asio::bind_cancellation_slot`, emits
`cancellation_type::terminal` before `io_context::run()`, and prints what happened. Nothing
is ever sent to the socket, so readiness can never mask the result, and there is no sleep
or timer in the program.

| # | command | log | EXIT | result |
|---|---|---|---|---|
| 1 | `c++ -std=c++20 -O0 -g -Wall -Wextra -pthread -DASIO_STANDALONE=1 -DASIO_NO_TYPEID=1 -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 -I <worktree>/src/3rdparty/ableton-link/asio/include demo.cpp -o demo-unmodified` | `build-1.log` | 0 | builds against the worktree headers |
| 2 | `timeout 60 ./demo-unmodified` | `test-1.log`, repeated with its exit code in `test-3.log` | 0 | `handler_called=1 error="Operation aborted."` / `RESULT: CANCELLED-OPERATION-ABORTED` |
| 3 | copy of the same include tree with lines 238-245 of `reactive_socket_service_base.hpp` deleted, then `diff -u` against the worktree original and `c++ ... -I <copy> demo.cpp -o demo-mutated` | `build-2.log` | `DIFF_EXIT=1` (the removed block, as expected), `BUILD_EXIT=0` | the only difference is the eight deleted lines of the registration |
| 4 | `timeout 30 ./demo-mutated` | `test-2.log`, repeated with its exit code in `test-4.log` | 124 | no output: `io_context::run()` never returns, the handler stays pending — exactly the reported symptom |

So the described defect is what the code would do without that block, and this tree has the
block. The mutation was made in a scratch copy; the worktree was never touched
(`git status` clean at the point of writing).

### 4. The documented contract matches the code

`src/3rdparty/ableton-link/asio/include/asio/basic_socket.hpp:1803-1812` documents
`async_wait` as supporting per-operation cancellation for `terminal`, `partial` and
`total`; the registration above implements terminal/partial/total and nothing else.

### 5. Siblings and the one path that does not register

| path | site | cancellation | consistent? |
|---|---|---|---|
| POSIX reactive socket `async_wait` (the finding) | `reactive_socket_service_base.hpp:238-244` | registers with `read_op`/`write_op`/`except_op` | yes |
| POSIX reactive socket, invalid `wait_type` | `:230-235` | no registration, but `start_op(..., noop=true)` completes the op immediately with `invalid_argument` (`impl/reactive_socket_service_base.ipp`, `do_start_op`: `if (!noop) { ... } on_immediate(...)`), so no wait stays pending | yes |
| Windows IOCP socket `async_wait` | `win_iocp_socket_service_base.hpp:232-239`, `:263-268` | registers, and re-keys with the reactor op type actually used | yes for read/write (see Other findings for `wait_error`) |
| `io_uring` socket service | `io_uring_socket_service_base.hpp` | not built: `src/3rdparty/ableton-link/CMakeLists.txt:33-37` defines only `ASIO_STANDALONE`, `ASIO_NO_TYPEID`, `ASIO_VERSION_NAMESPACE`; `ASIO_HAS_IO_URING_AS_DEFAULT` is not defined | n/a |
| callers in the product | `link/include/ableton/platforms/asio/Socket.hpp` uses `send_to`/`async_receive_from` only; no `async_wait` anywhere under `src/3rdparty/ableton-link/link/include` (fff grep, 0 matches) | none | n/a |

The finding has no product-reachable caller either way, so no product behaviour depends on
this function on this branch.

## Test matrix

| path | what a test would need | result |
|---|---|---|
| normal path (wait becomes ready) | a socket that becomes readable | `async_wait` completes through the reactor; unchanged by this report — no product code changed |
| failure path (invalid `wait_type`) | `async_wait(static_cast<wait_type>(99), h)` | completes immediately with `invalid_argument` through `noop=true` (`impl/reactive_socket_service_base.ipp`); nothing pending to cancel |
| the reported path (cancel before readiness) | a cancellation slot and an emit before `io_context::run()` | covered by the scratch program: `test-1.log` EXIT 0, handler called with `Operation aborted.`; without the registration the same program hangs (`test-2.log` EXIT 124) |
| exhaustion | no readiness ever, no cancellation | the wait stays pending by design until whole-socket cancellation or close; upstream semantics, not the finding |
| reconfiguration | all three wait types | mapped to `read_op`/`write_op`/`except_op` at `:218-229` and registered with that same value at `:243` |
| audio thread | n/a | no product change; asio runs on Link's own io_context worker thread, never the audio thread |
| supported platforms | POSIX (epoll/select reactor) and Windows (IOCP) | POSIX read in this copy and exercised by the scratch program on this box; Windows IOCP read at the lines above, not built here (no MSVC on this machine) |

No regression test ships with this report because there is no product change to make red:
the tree already behaves correctly, and a test added under `tests/` would pass before and
after any "fix" — the definition of a test that proves nothing. The defect's symptom is
reproduced instead by deleting the registration from a scratch copy of the header (row 3-4
above), which is the red/green pair for the claim without touching the product.

## What was run

| # | command | log | EXIT |
|---|---|---|---|
| 1 | `c++ -std=c++20 ... -I <worktree>/src/3rdparty/ableton-link/asio/include demo.cpp -o demo-unmodified` | `build-1.log` | 0 |
| 2 | `timeout 60 ./demo-unmodified` (from the scratch dir) | `test-1.log`, `test-3.log` | 0 (`RESULT: CANCELLED-OPERATION-ABORTED`) |
| 3 | scratch copy + `sed -i '238,245d'` + `diff -u` + `c++ ... -I <copy> demo.cpp -o demo-mutated` | `build-2.log` | `DIFF_EXIT=1` (expected: the copy differs), `BUILD_EXIT=0` |
| 4 | `timeout 30 ./demo-mutated` | `test-2.log`, `test-4.log` | 124 (no output: handler never ran) |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 — eight rows PASS, `RESULT: PASS` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-105` | `submit-check-1.log` | 0 — `RESULT: PASS - submit`, five rows PASS, no FAIL |

The code reads behind evidence 1-5 (function body, blame, manifest hash, contract, the
callback class) are captured in `logs/evidence-1-code.log` (EXIT 0).

## Self-check

The completion check's five questions for a code-fact closure, answered in order:

1. **Regression test red/green.** Not applicable, and deliberately so: this report changes
   no product code (`git diff` against the base has no `src/`, `include/` or `plugins/`
   path), so there is nothing to revert and a test would pass before and after. The red/green
   pair that does exist is the mutation of a scratch copy: with the registration,
   `test-1.log` EXIT 0 and the handler reports `Operation aborted`; with the eight lines
   deleted, `test-2.log` EXIT 124 and the handler never runs. That is the finding's own
   scenario, executed.
2. **Determinism.** The program has no sleeps, timers or threads: cancellation is emitted
   synchronously before `io_context::run()`, the socket is bound but has no sender, so the
   only two possible outcomes are "handler called with `operation_aborted`" or "run() still
   waiting". The waiting case is bounded by `timeout`, not by a race.
3. **Cause and completeness.** `async_wait` registers `reactor_op_cancellation` with the
   op type it computed for the requested wait (`reactive_socket_service_base.hpp:218-229`,
   `:238-244`); the callback cancels that queue by key (`:719-729`); the reactor implements
   the call (`epoll_reactor.hpp:149-154`). Siblings checked: the invalid-`wait_type` branch
   (completes immediately, nothing pending), the Windows IOCP implementation (registers,
   `win_iocp_socket_service_base.hpp:232-239`, `:263-268`), the io_uring service (not built
   with this target's defines), and the caller side (Link never calls `async_wait`).
4. **No collateral damage.** No product file changed; the only added file is this report.
   Old projects, saved data, undo, commands and the audio thread are untouched. The gate
   table is green with zero changed files before the report, and `submit_check.py` re-runs
   it with the report in place.
5. **FALSE-POSITIVE evidence.** `reactive_socket_service_base.hpp:238-244` (the
   registration), `:706-736` (the callback), `:218-229` (the wait type mapping),
   `asio/detail/reactor_op.hpp:34-35` (the key member), `asio/basic_socket.hpp:1803-1812`
   (the documented contract), the MANIFEST blob match (upstream asio 1.38.2, `git
   hash-object` = `74eed1fa42026ec78450bdb3fdc3eeb3469f7a78`), and the executed demo
   (`test-1.log` EXIT 0 versus `test-2.log` EXIT 124).

## Other findings

- The finding's line number (`:193`) is a blank line inside the synchronous `wait()` in this
  copy; `async_wait` is at `:199-249`. Recorded so the line drift is visible, not a defect.
- While checking the Windows sibling: `win_iocp_socket_service_base.hpp:251-253` starts a
  `wait_error` wait on the `except_op` queue but then registers its cancellation key with
  `select_reactor::read_op` (`:252`, `:263-267`), and `select_reactor::start_op` queues by
  the op type it was given (`impl/select_reactor.ipp`, `op_queue_[op_type]`). A targeted
  cancel of a `wait_error` wait on that Windows reactor fallback would therefore miss its
  queue. Upstream code, unreachable from Zene (Link never calls `async_wait`), outside the
  finding's file and platform; not changed here. Worth an upstream report if this asio copy
  is ever used for socket readiness waits.
- `src/3rdparty/ableton-link` is vendored verbatim (BSL-1.0) and the README records three
  deliberate local modifications elsewhere; this file is not one of them, so any change to
  it would also change the vendoring contract. Another reason the correct closure here is
  no change.
