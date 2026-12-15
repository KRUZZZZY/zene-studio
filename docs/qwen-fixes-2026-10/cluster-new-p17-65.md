FALSE-POSITIVE

# Cluster new-p17-65 — "Nonblocking descriptor reads can hide EOF"

new-p17-65: FALSE-POSITIVE

## The claim

> `src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_descriptor_read_op.hpp:84` (also
> `io_uring_descriptor_read_at_op.hpp`): the internal nonblocking branches return before the code that converts a
> successful zero-byte read to `asio::error::eof`, so a descriptor read that reaches EOF while the descriptor is
> internally nonblocking — including after an earlier `would_block` — completes with success and 0 bytes.

The structure the finding describes is real, but its conclusion is not: the conversion to `asio::error::eof` is not
only in the `after_completion` block of `do_perform`. The helpers that the nonblocking branches call do it themselves,
so both paths report EOF.

## Evidence from the code (current line numbers)

Nonblocking branch, read op (`src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_descriptor_read_op.hpp`):

- `:82-97` — `if ((o->state_ & descriptor_ops::internal_non_blocking) != 0)` returns
  `descriptor_ops::non_blocking_read1(...)` (`:86-89`) or `descriptor_ops::non_blocking_read(...)` (`:93-96`).
- `:98-102` — the `after_completion` conversion `if (!o->ec_ && o->bytes_transferred_ == 0) o->ec_ = asio::error::eof;`
  covers the path that does *not* call a helper (io_uring's own readv completion).
- `:164-165` — `do_complete` hands `o->ec_` and `o->bytes_transferred_` to the handler, so whatever the helper put in
  `ec_` is what the completion reports.

The helpers it calls convert a zero-byte read to EOF themselves
(`src/3rdparty/ableton-link/asio/include/asio/detail/impl/descriptor_ops.ipp`):

- `:324-360` `non_blocking_read` (readv): `:333-338` `if (bytes == 0) { ec = asio::error::eof; return true; }`
- `:362-398` `non_blocking_read1` (read): `:371-376` the same check.
- `:634-670` `non_blocking_read_at` (preadv): `:643-648` the same check.
- `:672-708` `non_blocking_read_at1` (pread): `:681-686` the same check.

Read-at sibling (`src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_descriptor_read_at_op.hpp`):

- `:79-100` — identical nonblocking branch, calling `non_blocking_read_at1` (`:89`) / `non_blocking_read_at` (`:96`);
  `:101-105` the `after_completion` conversion.

Callers and siblings checked (definition of done item 3):

- epoll reactor path, `src/3rdparty/ableton-link/asio/include/asio/detail/descriptor_read_op.hpp:52-79`: calls the same
  `non_blocking_read1` / `non_blocking_read` (`:63`, `:71`) and has no separate EOF conversion either — same contract.
- socket sibling, `src/3rdparty/ableton-link/asio/include/asio/detail/impl/socket_ops.ipp` `non_blocking_recv` /
  `non_blocking_recv1`: `if (is_stream && bytes == 0) { ec = asio::error::eof; return true; }` — the same pattern.
- No Zene-owned code repeats the pattern: `multi_grep` for `would_block` under `src/ !3rdparty/` returns 0 matches.

Intended contract: `async_read_some` on a stream completes with `asio::error::eof` and 0 bytes at end of stream; the
io_uring op reports exactly that, from either path.

## Runtime check (out-of-tree probe, this session)

The probe is scratch in the log folder, not a product test: `logs/probe-nonblocking-eof.cpp`. It compiles the
vendored asio header-only with `-DASIO_HAS_IO_URING` (the path Zene's build leaves off, see Other findings), and calls
`do_perform` directly on the object the finding names, plus the helpers it delegates to, on descriptors that are at
EOF. No threads, no sleeps, no io_uring runtime: `perform(true)` is invoked directly as the seam.

`logs/probe-run.log` (RUN_EXIT=0, `failures=0`), ec value 2 is `asio::error::eof`:

```
PASS  non_blocking_read (readv) on descriptor at EOF           returned=true ec=2/End of file bytes=0
PASS  non_blocking_read1 on descriptor at EOF                  returned=true ec=2/End of file bytes=0
PASS  non_blocking_read1, empty pipe with writer still open    returned=false ec=11/Resource temporarily unavailable
PASS  non_blocking_read1 after an earlier would_block, now at EOF returned=true ec=2/End of file bytes=0
PASS  non_blocking_read_at (preadv) at end of file             returned=true ec=2/End of file bytes=0
PASS  non_blocking_read_at1 past end of file                   returned=true ec=2/End of file bytes=0
PASS  io_uring read op, internal_non_blocking branch (single buffer) perform()=true ec=2/End of file bytes=0
PASS  io_uring read op, internal_non_blocking branch (buffer sequence) perform()=true ec=2/End of file bytes=0
PASS  io_uring read op, io_uring completion with 0 bytes       perform()=true ec=2/End of file
PASS  io_uring read-at op, internal_non_blocking branch        perform()=true ec=2/End of file bytes=0
```

The fourth line is the finding's own sequence: `would_block` first (ec 11, helper returns false, `do_perform` sets
`internal_non_blocking` and re-arms the poll at `:104-108`), then EOF — reported as `eof`, not as success with 0 bytes.

The expected fix ("apply the zero-byte EOF check to the nonblocking branch too") would change nothing observable:
the branch returns a boolean and has already set `ec_` from the helper; a second check would be dead code.

## Commands and exit codes

```
$ g++ -std=c++20 -O0 -DASIO_STANDALONE -DASIO_HAS_IO_URING \
    -I<worktree>/src/3rdparty/ableton-link/asio/include \
    <logs>/probe-nonblocking-eof.cpp -o <logs>/probe-nonblocking-eof > <logs>/probe-build.log 2>&1
BUILD_EXIT=0

$ <logs>/probe-nonblocking-eof <logs> > <logs>/probe-run.log 2>&1
RUN_EXIT=0            (10 checks PASS, failures=0)

$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-65 > <logs>/gate-1.log 2>&1
GATE_EXIT=0           (RESULT: PASS, all 8 gate rows PASS)

$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-65 new-p17-65 \
    > <logs>/submit-1.log 2>&1
SUBMIT_EXIT=0         (RESULT: PASS - submit; 5 checks PASS, no FAIL, five ASK items answered below.
                       Logged on commit 0451fbbf9c, the commit that holds this report.)

$ git status --porcelain
(empty)
```

`<worktree>` is `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-65`, `<logs>` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-65.r1/logs`.

No product file is changed by this job, so there is no RED/GREEN product edit and no product regression test: the
closure for a FALSE-POSITIVE is the code reference above plus the runtime probe, which fails if any of those helpers
stops reporting EOF.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable:
  there is no product change (this is a claim-only closure, `git diff` against the base touches docs only). The
  equivalent evidence is the probe: it asserts `ec == asio::error::eof` on all ten paths; RUN_EXIT=0 with
  `failures=0` this session, and the three `would_block`/EOF lines would flip to FAIL if the helpers stopped setting
  eof. The expected fix would not change any observable outcome, which is why no test can separate "fixed" from
  today's code — that is the finding's error.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  The probe uses kernel EOF only: a pipe with its write end closed, a pipe whose writer is closed after one
  `would_block`, and `pread` at/past a 4-byte file's end. It calls `do_perform`/`perform(true)` directly instead of
  running an io_uring event loop (the seam), so there is no scheduler, no readiness wait and no timing input.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** No fix was made. Callers and siblings were checked and are consistent: the io_uring read op
  (`io_uring_descriptor_read_op.hpp:82-96`), the io_uring read-at op (`io_uring_descriptor_read_at_op.hpp:79-100`),
  the epoll reactor read op (`descriptor_read_op.hpp:52-79`), and the four helpers in
  `impl/descriptor_ops.ipp:324-360`, `:362-398`, `:634-670`, `:672-708` all report EOF on a zero-byte read; the socket
  sibling `impl/socket_ops.ipp` `non_blocking_recv`/`non_blocking_recv1` does the same for stream sockets. No code
  under `src/` outside `3rdparty/` matches `would_block` (0 matches).
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
  hit other callers.** No product file is modified, so save format, load paths and every existing check are unchanged.
  The only files this job adds are `docs/qwen-fixes-2026-10/cluster-new-p17-65.md`.
- **The code (file:line) or the intended contract that shows the FALSE-POSITIVE.**
  `src/3rdparty/ableton-link/asio/include/asio/detail/impl/descriptor_ops.ipp:333-338` and `:371-376` (read/readv),
  `:643-648` and `:681-686` (read-at/preadv-at): zero bytes sets `asio::error::eof` and returns `true`. Those are the
  functions `io_uring_descriptor_read_op.hpp:86/:93` and `io_uring_descriptor_read_at_op.hpp:89/:96` return, and
  `do_complete` at `io_uring_descriptor_read_op.hpp:164-165` forwards that `ec_` to the handler. Contract: a stream read
  at end of stream completes with `asio::error::eof` and 0 bytes, which is what the probe measured.
- **Realtime, undo and commands.** Not applicable: no audio-thread, undo or command code is touched, and no control
  command is added, so the `ControlCommandsSnapshot` canary does not move.

## Other findings

- Zene's build never enables this io_uring code: `multi_grep` for `IO_URING`/`io_uring` over `*.txt`, `*.cmake` and
  `CMakeLists.txt` in the worktree returns 0 matches, and asio's `detail/config.hpp` only tests
  `defined(ASIO_HAS_IO_URING)` (`:932`) — it never defines it. ableton-link therefore runs asio's epoll reactor
  (`descriptor_read_op.hpp`), so even a genuine defect in these headers would not reach the shipped binary without a
  build change and a linked liburing. Left alone, as it is outside this finding.
- `plugins/CarlaBase/carla/source/modules/hylia/link/asio/` carries its own copy of asio. It is a separate vendored
  tree and was not touched.
