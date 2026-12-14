FIXED

Cluster new-p10-457: "Windows IOCP context passes an incompatible operation pointer".

## Verdict evidence

The finding is not a real compile error on this branch, but the hazard it
points at is real and was fixed at the cause: the IOCP header now includes
the header that defines the `operation` type it uses.

- `src/3rdparty/ableton-link/asio/include/asio/detail/operation.hpp:31`
  typedefs `operation` to `win_iocp_operation` under `ASIO_HAS_IOCP`
  (`typedef win_iocp_operation operation;`), so
  `win_iocp_io_context::do_dispatch` (win_iocp_io_context.hpp:159-162)
  passing `op` to `post_immediate_completion(win_iocp_operation*, bool)`
  (line 126) is a same-type pass, not an incompatible conversion. The
  finding's premise ("`win_iocp_operation` does not derive from
  `operation`") overlooks the typedef alias.
- The fragility: win_iocp_io_context.hpp used the `operation` spelling
  (`do_dispatch` at :159, `abandon_operations` at :166, `schedule_timer`
  at :199) without including operation.hpp itself; it arrived only
  transitively via wait_op.hpp:19 / timer_queue_base.hpp:21. A
  transitive-include cleanup would produce exactly the compile error the
  finding describes, on the Windows IOCP path that no hosted Linux lane
  compiles.
- Fix (smallest at the cause): one direct include added in both vendored
  copies of the header:
  `src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_io_context.hpp:25`
  and the matching Carla hylia copy, same line position relative to its
  includes. Sibling check: `abandon_operations(op_queue<operation>&)` and
  the `schedule_timer(..., wait_op*)` signature use the same spelling and
  are covered by the same include; the impl
  (`detail/impl/win_iocp_io_context.ipp:363-372`) already matches the
  declaration with `op_queue<win_iocp_operation>&`, the same type under the
  typedef. No behaviour change: includes cannot change overload resolution,
  and the Linux build does not compile this header at all (ASIO_HAS_IOCP is
  Windows-only, config.hpp:847-857).

## Test matrix

- Normal path: gate passes with the fix (ctest below, EXIT 0).
- Failure path: gate fails when the direct include is removed from either
  vendored copy (revert proof below, ctest EXIT 8).
- Exhaustion/reconfiguration/audio-thread: not applicable - a source gate
  over a vendored Windows-only header; no code runs, no wall-clock, no
  sleeps, no races. Deterministic text predicate with negative/positive
  probes in the established WorkerAltStackRegistration style.
- Supported-platform build: a real IOCP compile needs a Windows SDK /
  MinGW cross-compiler; none exists on this Linux box (`winsock2.h` absent,
  `x86_64-w64-mingw32-g++` not found - probe-1.log EXIT 1), so the gate is
  the supported-platform proxy and the Windows hosted lane owns the compile.

## Commands and EXIT codes (all output in the run log folder)

- RED (gate before the fix, direct run):
  `python3 tests/win-iocp-operation-type-check.py --root .` EXIT=1
  (red-2.log: both headers FAIL, all probes PASS).
- GREEN (direct run after the fix): same command EXIT=0 (green-2.log).
- Build: `cmake --build build --target zene` EXIT=0 (build-1.log).
- ctest GREEN: `ctest -R WinIocp --output-on-failure` from build/tests
  EXIT=0 (test-green-1.log, and again test-green-2.log after the restore).
- 4b RED proof: `git diff -- <both product headers> > fix.patch` EXIT=0,
  `git -C plugins/CarlaBase/carla diff ... > fix-carla.patch` EXIT=0,
  `git apply -R fix.patch` EXIT=0, `git -C plugins/CarlaBase/carla apply -R
  fix-carla.patch` EXIT=0, rebuild EXIT=0 (build-red-1.log),
  `ctest -R WinIocp --output-on-failure` EXIT=8 (test-red-1.log).
- 4b GREEN proof: `git apply fix.patch` EXIT=0, carla apply EXIT=0, rebuild
  EXIT=0 (build-green-2.log), ctest EXIT=0 (test-green-2.log).
- Family: `ctest -R "WinIocp|WorkerAltStack|LinkAudioCodecClangParse|ClangTemplateKeyword"`
  EXIT=0, 5/5 passed, after building WorkerAltStackTest (test-family-2.log;
  the first family run, test-family-1.log EXIT=8, failed only because that
  binary had not been built - "Could not find executable", unrelated).
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS
  (feature-check-2.log; the first run, feature-check-1.log EXIT=1, flagged
  only `run@103-158` at CCN 13 in the new test script - split into
  helpers `_report/_check_one/_check_headers/_check_typedef_file/_check_probes`,
  then PASS).

## Files changed

- `src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_io_context.hpp` (+include, registered in upstream-modifications.txt)
- `plugins/CarlaBase/carla/source/modules/hylia/link/asio/detail/win_iocp_io_context.hpp` (+include, submodule change, registered)
- `tests/win-iocp-operation-type-check.py` (new gate, registered in fork-sources.txt)
- `tests/CMakeLists.txt` (registers WinIocpOperationTypeCheck, registered)
- `tests/fork-sources.txt`, `tests/upstream-modifications.txt` (registrations; both end with a newline)

No control commands added; no audio-thread, undo or realtime surface touched;
old projects unaffected (vendored header text only, compiled only on Windows).

## Self-check

- "Is the verdict backed by file:line evidence?" Yes:
  operation.hpp:31 typedef makes the flagged conversion same-type;
  win_iocp_io_context.hpp:159-162 vs :126 is the flagged call; the missing
  direct include is shown by the gate's FAIL lines (red-2.log).
- "Does the regression test fail without the fix and pass with it?" Yes,
  twice over: direct-script RED EXIT=1 / GREEN EXIT=0, and the ctest 4b
  revert proof EXIT=8 -> EXIT=0 (test-red-1.log, test-green-2.log), with
  rebuilds EXIT=0 between each step.
- "Did you check every caller and sibling?" Yes: abandon_operations and
  schedule_timer use the same spelling (same include covers them); the impl
  in win_iocp_io_context.ipp:363-372 already matches; both vendored copies
  were fixed and gated; scheduler's non-IOCP do_dispatch is a separate class
  and unaffected.
- "Any collateral damage?" None possible: a single #include line in a
  Windows-only header (config.hpp:847-857); the Linux zene build and the
  five-test family all pass after it.
- "Realtime/undo/commands?" None touched; no new control commands.
- "Registration and gates?" fork-sources.txt + upstream-modifications.txt
  entries in this commit, both lists newline-terminated; feature-check
  RESULT: PASS (feature-check-2.log).
- "Can the Windows compile be proven here?" No - no Windows SDK/MinGW on
  this box (probe-1.log EXIT=1, winsock2.h missing). The compile is owned by
  the hosted Windows lane; the source gate is the deterministic proxy, and
  the finding's own claim is disproven by the typedef regardless.

## Other findings

- The same transitive spelling exists in the Carla hylia copy's other IOCP
  headers (e.g. win_iocp_socket_service_base.hpp includes operation.hpp
  itself - verified; the io_context header was the outlier that used the
  spelling without the include). No further instance found in the two trees.
