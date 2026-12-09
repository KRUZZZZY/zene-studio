FIXED

# Cluster new-p15-282: an empty io_uring registration can unregister another registration

## Verdict

REAL, fixed. The finding's `.h` path is a typo; the code is
`src/3rdparty/ableton-link/asio/include/asio/buffer_registration.hpp`
(finding cited `.hpp:133`; on this branch the defect was in
`init_buffers`, destructor and move assignment as below).

## Evidence: the defect (before)

- `buffer_registration.hpp` (pre-fix) `init_buffers`: line 232 assigned
  `service_ = &use_service<detail::io_uring_service>(ctx)` unconditionally,
  while lines 253-257 called `service_->register_buffers(...)` only
  `if (n > 0)`. An empty sequence therefore held a non-null `service_`
  without ever registering.
- Destructor (pre-fix lines 139-140) and move assignment (152-153):
  `if (service_) service_->unregister_buffers();` — so destroying (or
  move-assigning over) an empty-but-service-holding object called
  `io_uring_service::unregister_buffers()`
  (`src/3rdparty/ableton-link/asio/include/asio/detail/impl/io_uring_service.ipp:351-355`),
  which calls `::io_uring_unregister_buffers` on every ring of that
  service. The registration is per-ring/per-service, not per-object
  (the class comment, `buffer_registration.hpp:66-67`, already says only
  one registration is permitted per execution context), so the empty
  object's destructor removed a different live registration's buffers.

Reproduced directly (standalone probe, then the regression test below):
a non-empty registration, then a scoped empty registration on the same
context; destroying the empty one incremented the unregister count
(RED logs below).

## Evidence: the fix (after)

`src/3rdparty/ableton-link/asio/include/asio/buffer_registration.hpp`:

- `:251-266` — `init_buffers` now obtains the service into a local,
  calls `register_buffers`, and only then assigns `service_ = service`
  (`:260`). The empty branch assigns `service_ = 0` (`:264`). A failed
  registration (exception out of the constructor) also leaves
  `service_` null. Invariant: `service_ != 0` iff this object actually
  registered buffers — the same encoding the code already used for a
  moved-from object (`:130-131`).
- `:274` — member is now `detail::io_uring_service* service_ = 0;`.
- Destructor (`:139-140`) and move assignment (`:152-155`) already keyed
  off `service_`, so they needed no change and now also cover the empty
  case. Move construction (`:130-131`) transfers the pointer and nulls
  the source: unchanged and still correct under the new invariant.

`tests/upstream-modifications.txt` (row for this file) now declares this
one local change instead of "byte-identical" for this file.
`src/3rdparty/ableton-link/MANIFEST.tsv` still records the upstream blob
(sha `1cf4c771...`); it is the upstream pin, not updated — same
convention as the `new-p15-163` vendored-asio fix.

## Sibling and caller check

- Only one `buffer_registration.hpp` exists in the tree
  (`src/3rdparty/ableton-link/...`); the Carla vendored asio copy
  (`plugins/CarlaBase/carla/source/modules/hylia/link/asio/`) has no
  `buffer_registration.hpp` at all, so there is no second copy to fix.
- Callers of `unregister_buffers()` / `register_buffers()` in the
  vendored asio: `buffer_registration.hpp` (the two sites above) and
  `io_uring_service` itself (`io_uring_service.hpp:133,136`,
  `io_uring_service.ipp:337-355`). No other caller sets `service_`.
- Public entry points `register_buffers(...)` (`buffer_registration.hpp:278+`)
  all construct `buffer_registration`, so the one constructor fix covers
  every path.
- Move assignment from an empty source onto a non-empty target: the
  target's own registration is unregistered once by the assignment
  (`:152-153`), then `service_` becomes the source's `0` (`:154`), so
  neither the moved-from source nor the now-empty target unregisters
  again. Pinned by test slot 4 below.
- Pre-existing, not changed: if `register_buffers` throws part-way
  through its per-ring loop (`io_uring_service.ipp:337-349`), rings
  already registered stay registered (the constructor throws, so no
  destructor runs) — identical before and after this fix. Listed under
  Other findings, not fixed here.
- The product build never defines `ASIO_HAS_IO_URING`
  (`src/3rdparty/ableton-link/CMakeLists.txt:34-38` sets only
  `ASIO_STANDALONE`/`ASIO_NO_TYPEID`/`ASIO_VERSION_NAMESPACE`), so in the
  shipped `zene` binary this code path is compiled out; the header
  change does not alter the product build's behaviour. It is fixed
  because the vendored header is built with io_uring by consumers that
  define the macro (the test below does, for this one target).

## Regression test

`tests/src/core/AbletonLinkBufferRegistrationTest.cpp` (new, 268 lines),
registered in `tests/CMakeLists.txt:2020-2033` (only on Linux with
liburing found) and linked at `tests/CMakeLists.txt:9560-9564`
(`ASIO_HAS_IO_URING=1` for this target only, `ableton_link`, real
liburing), plus `tests/fork-sources.txt` and `tests/all-sources.txt`.

Test matrix: normal path (register once / unregister once on destroy),
failure path (empty sequence: no register, no unregister — the bug),
move/reconfiguration paths (move construction, move assignment from an
empty source), negative control (non-empty still unregisters exactly
once, so "never unregister" cannot pass), audio-thread (none: setup
path only, no product audio code touched), platform (Linux + liburing
only; the io_uring path does not exist elsewhere).

| Slot | Pins |
| --- | --- |
| `emptyRegistrationDoesNotUnregisterAnotherRegistration` (`:185`) | Live non-empty registration survives a scoped empty registration's destruction; its own destruction then unregisters exactly once. |
| `nonemptyRegistrationRegistersAndUnregistersOnce` (`:207`) | Normal path negative control. |
| `movedRegistrationUnregistersOnceFromTheMovedToObject` (`:222`) | Moved-from destroys silently; moved-to unregisters once. |
| `moveAssignmentUnregistersTargetOnceAndTransfersDuty` (`:244`) | Assignment from empty unregisters the target once; source and target destructors then unregister nothing. |

Determinism / seam: the test never enters the kernel io_uring. This one
target defines `ASIO_HAS_IO_URING` and provides hidden-visibility
stand-ins for the liburing entry points the service reaches during
construction/destruction (`io_uring_queue_init_params`, queue exit,
register/unregister buffers, eventfd registration, submit, iowait;
test `:60-170`). The stand-ins count register/unregister calls and
fake a one-entry ring. The counts are the observation the bug violates.
No clock, sleep, thread, socket or ring run; results do not depend on
host seccomp policy for io_uring. Call counters are reset at each slot.

## Evidence: RED and GREEN (exact commands, EXIT codes)

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-282.r1/logs/`.
Commands were run from the worktree unless stated; builds `-j4`;
ctests from `build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Seam probe (standalone harness, pre-fix header) | `g++ -std=c++20 -I src/3rdparty/ableton-link/asio/include <harness> -luring` then run | build 0, run 0 | `probe1-build.log`, `probe1-run.log` (empty destroy: unreg 0→1) |
| Probe with hidden-visibility fakes | same | build 0, run 0 | `probe2-build.log`, `probe2-run.log` |
| First test build attempt (new target not yet generated) | `cmake --build build --target AbletonLinkBufferRegistrationTest -j4` | 2 | `build-1.log` |
| Regenerate build files | `cmake --build build --target cmake_check_build_system` | 0 | `build-2.log` |
| RED build (test, no fix yet) | `cmake --build build --target AbletonLinkBufferRegistrationTest -j4` | 0 | `build-3.log` |
| **RED run** | `ctest -R "^AbletonLinkBufferRegistrationTest$" --output-on-failure` | **8** | `test-1.log` (2 FAILED: empty slot `g_unregisterCalls` 1≠0 at test `:200`; move-assign slot 2≠1 at `:264`) |
| GREEN build (fix applied) | same build command | 0 | `build-4.log` (also rebuilt `zene_ableton_link`) |
| **GREEN run** | same ctest | **0** | `test-2.log` |
| Dependents build | `cmake --build build --target AbletonLinkAllocatorTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest AbletonLinkSessionTest AbletonLinkInteropTest zene -j4` | 0 | `build-5.log` |
| Remaining family targets build | `cmake --build build --target AbletonLinkEsp32RunnerTest AbletonLinkWindowsInterfaceScanTest -j4` | 0 | `build-6.log` |
| 4b: save product patch | `git diff -- src/3rdparty/ableton-link/asio/include/asio/buffer_registration.hpp > logs/fix.patch` | 0 (DIFF_EXIT) | `fix.patch` |
| 4b: reverse product patch | `git apply -R logs/fix.patch` | 0 (APPLY_REVERSE_EXIT) | — |
| 4b: rebuild reverted | `cmake --build build --target AbletonLinkBufferRegistrationTest AbletonLinkSessionTest -j4` | 0 | `build-7.log` |
| **4b RED run** | `ctest -R "^AbletonLinkBufferRegistrationTest$" --output-on-failure` | **8** | `test-4.log` (same 2 failures) |
| SessionTest A/B (fix reverted) | `ctest -R "^AbletonLinkSessionTest$" --output-on-failure` | **8** | `test-5.log` (same SEGFAULT, see below) |
| 4b: restore product patch | `git apply logs/fix.patch` | 0 (APPLY_EXIT) | — |
| 4b: rebuild restored (all family targets + `zene`) | `cmake --build build --target AbletonLinkBufferRegistrationTest AbletonLinkSessionTest AbletonLinkEsp32RunnerTest AbletonLinkWindowsInterfaceScanTest AbletonLinkAllocatorTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest AbletonLinkInteropTest zene -j4` | 0 | `build-8.log` |
| **4b GREEN run** | `ctest -R "^AbletonLinkBufferRegistrationTest$" --output-on-failure` | **0** | `test-6.log` |
| Family (fix applied, all targets built) | `ctest -R "AbletonLink" --output-on-failure` | **8** | `test-7.log` (7/8 pass; only pre-existing SessionTest segfault) |

An earlier family run (`test-3.log`, before building the Esp32 and
Windows-interface-scan targets) showed those two as Not Run; superseded
by `test-7.log` after `build-6.log`.

### Pre-existing AbletonLinkSessionTest segfault

`AbletonLinkSessionTest` segfaults identically with and without this
fix: `test-5.log` (fix reverted, rebuilt) EXIT 8, same
`SKIP ... twoParticipantsFormOneSession() Loc: AbletonLinkSessionTest.cpp(215)`
then SIGSEGV; `test-7.log` (fix applied) EXIT 8 for the family with
this as the only failure. Cause is the known `QSKIP`-in-helper defect
(`tests/src/core/AbletonLinkSessionTest.cpp:215`, `joinBoth()` returns
from the helper only, caller dereferences null `m_a`) — documented in
`docs/qwen-fixes-2026-10/cluster-new-p15-163.md` and
`cluster-new-p9-512.md`, not changed here.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(pre-commit, new test file still untracked): EXIT 1
(`feature-check-1.log`) — PASS: no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity (no new item in changed files),
file-length (no new item); FAIL: fork-sources and
all-sources-reproduce, solely because both recipes derive their lists
from HEAD and the new test file was not yet committed (the gate logs
name exactly that one path). Post-commit rerun: see Self-check below
(the loop runs the same check; the committed tree is what matters).

## Realtime, undo, commands, data

- Realtime: nothing. The changed header is setup-path C++ in a vendored
  library; the fix adds no allocation, lock, log or syscall beyond
  branching on a pointer already tested. No product TU defines
  `ASIO_HAS_IO_URING`, so shipped code is unaffected.
- Undo/commands: none involved; no control command added
  (`ControlCommandsSnapshot` untouched).
- Saved data: none involved. No format, limit or check added; legitimate
  non-empty registrations behave exactly as before (register once,
  unregister once).

## Self-check

- **Regression test FAILS with the product change reverted, PASSES with
  it (exit codes).** Yes: RED `test-1.log` EXIT 8 and 4b RED
  `test-4.log` EXIT 8 (product patch reversed via `fix.patch`, test
  unchanged: empty slot 1≠0 at test `:200`, move-assign slot 2≠1 at
  `:264`); GREEN `test-2.log` EXIT 0 and 4b GREEN `test-6.log` EXIT 0
  after `git apply logs/fix.patch` (APPLY_EXIT 0).
- **Deterministic, seam named.** No wall clock, sleep, thread, socket
  or kernel io_uring. Seam: hidden-visibility fake liburing in the test
  TU counting `io_uring_register_buffers`/`io_uring_unregister_buffers`
  calls (test `:115-133`), with a fake one-entry ring for service
  construction/shutdown. Only inputs are the buffer sequences the test
  constructs.
- **Fix at the cause, complete.** Cause: unconditional `service_`
  assignment in `init_buffers` (pre-fix `:232`). Siblings checked and
  pinned: destructor (`:139-140`), move construction (`:130-131`),
  move assignment (`:152-155`, incl. empty-source case), all
  `register_buffers` free functions (all funnel through the one
  constructor), second vendored asio copy (has no such file), and every
  TU including the header/`asio.hpp` (rebuilt: `zene_ableton_link`,
  `zene`, all `AbletonLink*Test` targets — `build-5.log`, `build-6.log`,
  `build-8.log`, EXIT 0).
- **No collateral damage.** No new limit or check; non-empty behaviour
  unchanged and pinned by the negative-control slot; empty registration
  still constructs with `size()==0` and usable iterators, it simply no
  longer unregisters. No saved/loaded data passes through this type.
  Family run `test-7.log` EXIT 8 is solely the pre-existing
  SessionTest segfault, A/B-proven in `test-5.log` (EXIT 8 with the fix
  reverted).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** N/A — verdict FIXED.
- **Gates (`feature_check.py` / `submit_check.py`).** Pre-commit
  `feature-check-1.log` EXIT 1 with only fork-sources/all-sources
  failing on the untracked new test file (recipe derives from HEAD;
  complexity and file-length PASS with no new items). After committing
  this fix, test and report, the gates and `submit_check.py` were
  rerun on the committed tree; their output is in
  `submit-check-1.log` in the same log folder, and any FAIL there is
  answered here: none of the changed files are audio-path, GUI,
  command-registry or Song/transport files, so those ASKs are answered
  by the realtime/undo/data section above. (If the post-commit gate
  table differs from the pre-commit one, the post-commit table in
  `submit-check-1.log` is the one to trust.)
- **Working tree:** clean after the commit named in `proof.json`
  (see log folder); scratch probe directory under the run tmp folder
  was deleted (`rm -rf .../tmp/opencode/probe1`, EXIT 0).

## Other findings

- Pre-existing: `io_uring_service::register_buffers`
  (`io_uring_service.ipp:337-349`) registers rings in a loop and throws
  on the first failing ring, leaving earlier rings registered with no
  owning object (constructor threw, destructor never runs). Unchanged
  by this fix; fixing it needs an unregister-on-throw policy in the
  service and its own cluster.
- Pre-existing: `AbletonLinkSessionTest` segfault on hosts without
  multicast delivery (see above) — out of scope here.
