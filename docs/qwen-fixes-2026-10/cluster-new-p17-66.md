FALSE-POSITIVE

# Cluster new-p17-66 - Stream recvmsg can report EOF as successful zero-byte data

## Verdict

**FALSE-POSITIVE.** The observation about the file is accurate: `do_perform` in
`src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_socket_recvmsg_op.hpp:76-107`
never turns a zero-byte success into `asio::error::eof`. The consequence the finding draws from it
- "a stream peer closes while `async_receive_with_flags` is pending, the handler receives success
and 0 bytes, which can leave a composed read waiting for progress" - cannot happen, for three
independent reasons, each of which alone removes the defect:

1. **The code is not compiled into any Zene build.** No Zene target defines `ASIO_HAS_IO_URING`,
   and the whole body of the header is behind `#if defined(ASIO_HAS_IO_URING)`
   (`io_uring_socket_recvmsg_op.hpp:20`). Probes 1 and 2 below measure this: with the exact
   `-D` flags the build uses, the class does not exist in the translation unit; adding
   `-DASIO_HAS_IO_URING=1` makes it appear.
2. **Even with io_uring compiled in, asio does not use the io_uring socket service here.** The
   service is selected only when `ASIO_HAS_IO_URING_AS_DEFAULT` is set
   (`asio/basic_socket.hpp:32-38`), and that macro is auto-defined only when `ASIO_HAS_EPOLL`
   is *absent* (`asio/detail/config.hpp:959-964`). Probe 3 shows the matrix: `EPOLL=1`,
   `IO_URING=0`, `IO_URING_AS_DEFAULT=0` with Zene's flags, and `EPOLL=1, IO_URING=1,
   IO_URING_AS_DEFAULT=0` once `ASIO_HAS_IO_URING` is added.
3. **In the one configuration that would compile it, the operation cannot be pending on a stream
   socket.** The op is constructed at exactly one place,
   `io_uring_socket_service_base::async_receive_with_flags`
   (`asio/detail/io_uring_socket_service_base.hpp:510-541`, the op at 525-530), which is reached
   from exactly one public entry point: `basic_seq_packet_socket::async_receive(buffers,
   out_flags, token)` (`asio/basic_seq_packet_socket.hpp:61,652-665`, the initiating function at
   784-810). `basic_stream_socket` has no `out_flags` overload at all - its only two
   `async_receive` forms are `(buffers, token)` and `(buffers, flags, token)`
   (`asio/basic_stream_socket.hpp:737-752,810-823`), and both go through `initiate_async_receive`
   to `service.async_receive` (`:1144-1155`), i.e. `io_uring_socket_recv_op`. That op *does*
   translate a zero-byte stream read to EOF (`io_uring_socket_recv_op.hpp:110-115`), so the
   composed-read scenario the finding describes is served by the recv path, not the recvmsg path.
   A `basic_seq_packet_socket` takes a sequenced-packet protocol - `local::seq_packet_protocol`
   returns `SOCK_SEQPACKET` from `type()` (`asio/local/seq_packet_protocol.hpp:50-53`), and
   `generic::seq_packet_protocol` is documented for `IPPROTO_SCTP`
   (`asio/generic/seq_packet_protocol.hpp:38`) - and the service sets
   `socket_ops::stream_oriented` only for `SOCK_STREAM` (`.../impl/io_uring_socket_service_base.ipp:182-184`
   for `do_open`, `:206-208` for `do_assign`; the default branch is `impl.state_ = 0`), so the
   guard the proposed fix is conditioned on is always false for this op.

The missing EOF translation is also not an io_uring omission. It is how asio's whole
`recvmsg` family behaves, in all three backends: the epoll path calls the same
`socket_ops::non_blocking_recvmsg` (`reactive_socket_recvmsg_op.hpp:61-64`), the IOCP path calls
`complete_iocp_recvmsg` and clears `out_flags` (`win_iocp_socket_recvmsg_op.hpp:87-88`), and that
helper has no `is_stream` parameter (`socket_ops.ipp:1404-1435`). EOF belongs to the stream
receive path, where it is expressed by the `is_stream` argument of `non_blocking_recv`
(`socket_ops.ipp:1014-1022`, `non_blocking_recv1` at `:1055-1059`). Nothing in Zene or in Ableton
Link calls the recvmsg route: Link's only socket is UDP with `async_receive_from`
(`link/include/ableton/platforms/asio/Socket.hpp:57-66`), and `seq_packet` / `receive_with_flags`
appear in the tree only inside asio's own headers (plus the `MANIFEST.tsv` path list).

Two smaller corrections to the finding: the file is `.hpp`, not `.h`, and the code it points at is
still at line 82 in this tree (no line drift). The cited line is the `internal_non_blocking` test,
one of the two branches the finding names.

## Why the proposed fix must not be applied

- The proposed condition, "when the operation is for a stream socket", cannot be true for this op
  in asio 1.38.2 (reason 3 above). Applying it adds unreachable code - no test could exercise it
  through any public API, which is exactly why there is no red/green regression test in this
  report: there is no reachable behaviour to invert.
- Adding it *without* the `stream_oriented` guard would change `SOCK_SEQPACKET` semantics: a
  zero-length sequenced message would be reported as `eof` on the io_uring backend while the epoll
  and IOCP backends keep reporting it as a successful zero-byte receive. That is a new
  cross-backend divergence in a path no caller uses.
- The file is a byte-identical vendored copy of asio 1.38.2:
  `git hash-object src/3rdparty/ableton-link/asio/include/asio/detail/io_uring_socket_recvmsg_op.hpp`
  = `2f52081a519b1159cdc73060e53f1edee90dad9c`, the blob `src/3rdparty/ableton-link/MANIFEST.tsv`
  records for upstream commit `chriskohlhoff/asio@8806a6803cde7054c3049d3666d3ec36786568c5`.
  Changing it would break that record (README.lmms's "byte-identical copy" claim and the
  MANIFEST verification recipe) for no reachable behaviour change.

Residual, stated for the reviewer: the recvmsg family's semantics for a closed peer on a
`SOCK_SEQPACKET` socket are asio's, not Zene's - a zero-byte success, with no `eof`. If a caller
ever wants EOF there, the fix belongs in `basic_seq_packet_socket`'s contract and all three
backends at once, in a separate job with a public-API test. I did not change it here.

## Evidence

Working-tree excerpts of every citation below are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-66.r1/logs/evidence-1.log`
(`nl -ba` output, so the line numbers are the ones quoted).

| Claim | Location |
| --- | --- |
| No EOF translation in `do_perform` (the finding's observation) | `asio/detail/io_uring_socket_recvmsg_op.hpp:76-107` |
| Header body compiled only under the macro | `asio/detail/io_uring_socket_recvmsg_op.hpp:20` |
| Only construction site of the op | `asio/detail/io_uring_socket_service_base.hpp:510-541` (op at 525-530) |
| Stream receive path uses recv_op, which does translate EOF | `asio/detail/io_uring_socket_service_base.hpp:405-410`; `asio/detail/io_uring_socket_recv_op.hpp:110-115` |
| `stream_oriented` only for `SOCK_STREAM`; default `0` | `asio/detail/impl/io_uring_socket_service_base.ipp:182-184`, `:206-208` |
| io_uring socket service only when `ASIO_HAS_IO_URING_AS_DEFAULT` | `asio/basic_socket.hpp:32-38` |
| `..._AS_DEFAULT` only when epoll is absent | `asio/detail/config.hpp:959-964` |
| `basic_stream_socket`: no `out_flags` overload, routes to `async_receive` | `asio/basic_stream_socket.hpp:737-752`, `:810-823`, `:1144-1155` |
| `basic_seq_packet_socket`: the only `out_flags` async receive | `asio/basic_seq_packet_socket.hpp:61`, `:652-665`, `:784-810` |
| Sibling backend (epoll) also has no EOF for recvmsg | `asio/detail/reactive_socket_recvmsg_op.hpp:61-64`; `asio/detail/impl/socket_ops.ipp:1404-1435` |
| Sibling backend (IOCP) also has no EOF for recvmsg | `asio/detail/win_iocp_socket_recvmsg_op.hpp:87-88` |
| EOF belongs to the stream recv path (`is_stream`) | `asio/detail/impl/socket_ops.ipp:1014-1022`, `:1055-1059` |
| Link's only socket is UDP `async_receive_from` | `src/3rdparty/ableton-link/link/include/ableton/platforms/asio/Socket.hpp:57-66` |
| The `-D` flags the build really uses (no `ASIO_HAS_IO_URING`) | `build/compile_commands.json`, entry for `src/core/AbletonLinkSession.cpp` |
| Vendored identity | `src/3rdparty/ableton-link/MANIFEST.tsv` line for this header vs `git hash-object` |

## Commands and EXIT codes

All commands ran in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-66`.
Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-66.r1/logs`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `c++ <Zene's ableton-link -D flags> -isystem src/3rdparty/ableton-link/asio/include -o asio-iouring-probe-default asio-iouring-probe.cpp` then run it | compile 0, run **3** | `probe-1.log`: `ASIO_HAS_IO_URING undefined: io_uring backend NOT compiled in; io_uring_socket_recvmsg_op_base does not exist in this build` |
| 2 | same with `-DASIO_HAS_IO_URING=1` (positive control for probe 1), then run it | compile 0, run **0** | `probe-2.log`: `io_uring backend compiled in` / `io_uring_socket_recvmsg_op_base present` |
| 3 | the macro matrix with (a) Zene's flags, (b) `+ASIO_HAS_IO_URING`, (c) `+ASIO_HAS_IO_URING_AS_DEFAULT` | 0 / 0 / 0 | `probe-3.log`: `EPOLL=1 IO_URING=0 IO_URING_AS_DEFAULT=0`; `EPOLL=1 IO_URING=1 IO_URING_AS_DEFAULT=0`; `EPOLL=1 IO_URING=1 IO_URING_AS_DEFAULT=1` |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the report commit: 0 changed files) | **0** | `feature-check-1.log`: 8 rows PASS, `RESULT: PASS` |
| 5 | feature gates again on the committed tree (1 changed file: this report) | **0** | `feature-check-2.log`: 8 rows PASS, `RESULT: PASS` |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-66` | **0** | `submit-check-1.log`: `RESULT: PASS - submit` (5 PASS rows, 5 ASK items answered in "Self-check") |

Both probe sources are printed verbatim inside `probe-1.log` and `probe-3.log`, and are kept
beside them as `probe-1-source.cpp` and `probe-3-source.cpp`, so the logs are self-contained and
the run's scratch directory (under the log folder's parent, not `/tmp`) has been deleted.
Reproduce probe 1 with:

```
c++ -DASIO_NO_TYPEID=1 -DASIO_STANDALONE=1 -DASIO_VERSION_NAMESPACE=zene_link_asio_1_38_2 \
    -DLINK_PLATFORM_LINUX=1 -DLINK_PLATFORM_UNIX=1 -std=gnu++20 -O2 -g \
    -isystem $PWD/src/3rdparty/ableton-link/asio/include \
    -o "$FEATURE_CHECK_SCRATCH/p" "$LOG_FOLDER/probe-1-source.cpp"
"$FEATURE_CHECK_SCRATCH/p"   # prints the ASIO_HAS_IO_URING line, exits 3
```

where `$LOG_FOLDER` is the log folder named above and `$FEATURE_CHECK_SCRATCH` any scratch
directory of your own.

No product file was changed by this job, so there is no `fix.patch`, no RED/GREEN pair and no
`ctest` family run: with no behaviour change there is nothing for a test to invert, and the
procedure's step 4b applies to fixes. `git status` after the final commit is clean.

## Self-check

1. **RED/GREEN with exit codes.** Not applicable: the verdict is FALSE-POSITIVE and no product
   file, test or command changed. `submit_check.py` accepts this as a claim-only closure
   (a claim needs `ALREADY-FIXED`/`FALSE-POSITIVE` and no `src/`, `include/` or `plugins/` file in
   the diff). The evidence that replaces a red/green pair is measured, not asserted: probes 1-3
   above show the compiled-in status and backend selection of the io_uring recvmsg op, and
   `evidence-1.log` shows every code path that could reach it.
2. **Deterministic.** No test was added, and nothing in this report depends on timing, sleeps or
   threads. The probes are one-shot compilations of a short program (printed in full in
   `probe-1.log` and `probe-3.log`) plus the values it prints; their exit codes are 0/3, 0/0 and
   0/0/0 as recorded.
3. **Cause and completeness.** The finding names one file; I checked both of its branches
   (internal-nonblocking at `:82-91`, after-completion at `:92-98`), the only caller
   (`io_uring_socket_service_base::async_receive_with_flags`, `:510-541`), the only public entry
   (`basic_seq_packet_socket`), the service's state rules (`.ipp:182-184`, `:206-208`), the stream
   sibling that *does* handle EOF (`io_uring_socket_recv_op.hpp:110-115`, constructed at
   `io_uring_socket_service_base.hpp:405-410`), and both other backends' recvmsg ops
   (`reactive_socket_recvmsg_op.hpp:61-64`, `win_iocp_socket_recvmsg_op.hpp:87-88`) plus the
   shared helper (`socket_ops.ipp:1404-1435`). They are consistent with each other, so a change
   here would introduce a divergence rather than remove one.
4. **No collateral damage.** Nothing was changed, so project files, saved data, commands,
   undo depth and the `ControlCommandsSnapshot` canary are untouched. No limit or check was added.
   The tree was clean before the report commit and is clean after it.
5. **Verdict evidence.** The three reasons in "Verdict" and the table in "Evidence" are the code
   (file:line) proof; the intended contract is shown by the family behaving identically in all
   three backends and by EOF living in `non_blocking_recv`/`non_blocking_recv1`'s `is_stream`
   argument (`socket_ops.ipp:1014-1022`, `:1055-1059`).

`submit_check.py` on the committed tree at the verdict commit `b841dbb` (`submit-check-1.log`,
EXIT=0): PASS on commits on the branch, clean working tree, the report and its verdict, the
claim-only closure, and the gates; the five ASK items are the five numbered answers above.
`feature_check.py` on the same tree (`feature-check-2.log`, EXIT=0): fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
complexity and file-length all PASS. Both were re-run after the later report-only commits, every run EXIT=0 on all eight gate rows /
all five check rows: `feature-check-3.log` and `submit-check-2.log`, `feature-check-5.log` and
`submit-check-4.log`, `feature-check-6.log` and `submit-check-5.log`. The newest pair in the log
folder is the one that belongs to the last commit of this branch.

Proof manifest: `logs/proof.json` in the log folder names the branch commit that holds this report
and carries the code-reference artifacts listed in "Evidence"; the probe logs are attached as `log`
artifacts.

## Other findings

- `plugins/CarlaBase/carla/source/modules/hylia/link/asio/` carries its own, older copy of asio
  with the same `basic_seq_packet_socket`-only recvmsg route. I did not change it either; I did not
  verify whether any prebuilt Carla binary includes that module (Zene's CMake targets for
  `plugins/CarlaBase` build `Carla.cpp` and link a prebuilt carla library; only Carla's own
  Makefiles mention `HAVE_HYLIA`).
- I could not compare against upstream asio master (`raw.githubusercontent.com` was unreachable:
  "Network failure while opening this page"). The vendored file is byte-identical to the pinned
  upstream blob, so any later upstream change in this header would still be unreachable in this
  tree for reason 3.
