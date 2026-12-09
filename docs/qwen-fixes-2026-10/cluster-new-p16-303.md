FALSE-POSITIVE

# Cluster new-p16-303 - Executor accessors return dangling references

## Verdict

FALSE-POSITIVE. The finding's premise - "`io_object_impl::get_executor()`
returns an executor by value" - is false for the vendored tree it names.
In `src/3rdparty/ableton-link/asio`, `io_object_impl::get_executor()` returns
`const executor_type&` bound to a stored member, so every named accessor that
forwards it returns a reference to live storage owned by the I/O object, not
to a destroyed temporary. No product change is made.

## Evidence (file:line, this branch)

The shared implementation all four named classes use:

- `src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:113-116`
  - `const executor_type& get_executor() noexcept { return executor_; }`
- Same file, `:170` - the member `executor_type executor_;` it returns.
- Same file, `:47-62` - `executor_` is initialised from the constructor's
  executor / execution context and lives as long as the `io_object_impl`.

Named sites, each forwarding that member reference with no conversion
(`executor_type` is exactly the `Executor` template argument stored in
`impl_`):

| Site | Public accessor | Initiation accessor |
| --- | --- | --- |
| `asio/posix/basic_descriptor.hpp` | `:260-263` `return impl_.get_executor();` | `:750-753` `initiate_async_wait::get_executor()` returns `self_->get_executor()` |
| `asio/basic_file.hpp` | `:398-401` `return impl_.get_executor();` | none in this file (async ops live in the derived file types) |
| `asio/windows/basic_object_handle.hpp` | `:247-250` | `:463-466` `initiate_async_wait::get_executor()` returns `self_->get_executor()` |
| `asio/windows/basic_overlapped_handle.hpp` | `:246-249` | none in this file |

`impl_` types: `basic_descriptor.hpp:730-733`,
`basic_file.hpp:918-922`, `basic_object_handle.hpp:485-486`,
`basic_overlapped_handle.hpp:446-447` - all
`io_object_impl<service, Executor>`.

Siblings checked: the same `const executor_type& get_executor()` forwarding
`impl_.get_executor()` pattern occurs throughout this Asio copy (47 matches
for `const executor_type& get_executor` under
`src/3rdparty/ableton-link/asio/include/asio/`, e.g.
`basic_socket.hpp:372-374`). Changing only the four named files to return by
value would leave the other sites inconsistent and would diverge the
byte-identical vendored tree (commit `3fe2d9bac7`, "every file is
byte-identical to upstream", asio 1.38.2; `git show` EXIT=0) for no defect.

Likely origin of the false premise: the older, separate Asio copy under
`plugins/CarlaBase/carla/source/modules/hylia/link/asio/` does use by-value
returns at both levels - its `detail/io_object_impl.hpp:137-140` returns
`executor_type` by value and its `posix/basic_descriptor.hpp:187-189` also
returns by value - so it has no dangling reference either. The finding mixes
the two copies: the by-value premise from the Carla copy applied to the
const-reference accessors of the ableton-link copy.

Platform limits of the runtime evidence: the two Windows headers are guarded
by `ASIO_HAS_WINDOWS_OBJECT_HANDLE` (`basic_object_handle.hpp:21-22`) and
`ASIO_HAS_WINDOWS_RANDOM_ACCESS_HANDLE`/`_STREAM_HANDLE`
(`basic_overlapped_handle.hpp:20-22`), and `basic_file`'s `impl_` is
IOCP/io_uring-only (`basic_file.hpp:918-922`); none of those compile on this
Linux host. The verdict for them rests on the same
`io_object_impl.hpp:113-116,170` source lines above, which do compile and run
via the POSIX descriptor probe below. They are not runtime-verified on
Windows here.

## Runtime probe (corroboration, not a regression test)

Standalone probe against the ableton-link headers
(`logs/probe/probe.cpp`, in the log folder): constructs a
`posix::stream_descriptor` on an `io_context`, takes two
`get_executor()` references, clobbers 8 KiB of stack, then checks the
references still share one address and name the same context.

| Command | EXIT | Log |
| --- | --- | --- |
| first compile against `basic_descriptor` directly | 1 | `probe-build-1.log` (its destructor is protected; probe switched to `stream_descriptor`) |
| `g++ -std=c++20 -I src/3rdparty/ableton-link/asio/include probe.cpp -pthread` | 0 | `probe-build-2.log` |
| run probe | 0 | `probe-run-1.log`: `same_address=1 same_context=1` |

Address equality alone could in principle come from a reused stack slot, so
the verdict rests on the source lines above; the probe only corroborates
that the returned reference stays usable after unrelated stack traffic.

## Existing test run

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target AbletonLinkSessionTest -j4` | 0 | `build-ableton-1.log` |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (from `build/tests`) | 8 | `test-ableton-1.log` |
| same ctest, rerun | 8 | `test-ableton-2.log` |

`AbletonLinkSessionTest` segfaults deterministically on this unmodified tree
(`git status` clean, EXIT=0, before any edit; this job changes no product
file) after its multicast `SKIP`, in `AbletonLinkSession::numPeers()`. The
same segfault was already recorded as pre-existing/unrelated in
`docs/qwen-fixes-2026-10/cluster-new-p9-16.md:99-103`. It is not caused by
this verdict and is not fixed here; see "Other findings".

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
on the clean tree before this report: EXIT=0, all 8 rows PASS
(`gates-0.log`). Re-run with this report staged (`git add` EXIT=0,
`gates-1.log`): EXIT=0, all 8 rows PASS, "1 changed files". The final
`submit_check.py` run on the committed tree is recorded in the session
output and in `submit-final.log` in the log folder.

## Self-check

1. **Regression test fails without the fix / passes with it:** not applicable
   - claim-only closure. There is no product change to revert: the verdict is
   FALSE-POSITIVE, so no regression test is added. The probe above (build
   EXIT=0, run EXIT=0) is corroboration only and is not presented as a
   RED/GREEN regression test. `submit_check.py` treats a
   FALSE-POSITIVE verdict with no `src/` change as claim-only closure
   ("tests added or changed" PASS via `claim`).
2. **Deterministic:** the probe uses no wall clock, sleeps, threads or races -
   it compares two returned references' addresses and context identity after
   a fixed stack-clobber buffer. The existing-test segfault reproduced with
   identical EXIT=8 twice (`test-ableton-1.log`, `test-ableton-2.log`).
3. **Cause and completeness:** no code changed. Every named site and its
   initiation sibling was read (table above); the two headers that have no
   initiation class were read in full. All other `get_executor()` siblings in
   the ableton-link copy (47 const-ref sites) use the identical
   `impl_.get_executor()` forwarding to the same member, so a by-value change
   to only four files would be incomplete as well as unnecessary. The only
   by-value `io_object_impl` in the tree is the separate Carla copy, whose
   accessors are also by value.
4. **No collateral damage:** zero product files changed - only this report is
   added. No saved data, projects, limits, checks or control commands are
   touched; nothing on the audio thread changes. The one failing existing
   test fails identically on the unmodified tree (EXIT=8 twice, clean
   `git status`), so it is pre-existing, not collateral from this job.
5. **FALSE-POSITIVE evidence:** the intended contract is in code -
   `src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:113-116`
   returns `executor_` (member at `:170`), and each named accessor forwards
   exactly that reference (`basic_descriptor.hpp:260-263,750-753`;
   `basic_file.hpp:398-401`; `basic_object_handle.hpp:247-250,463-466`;
   `basic_overlapped_handle.hpp:246-249`). A reference to a member cannot
   dangle while its owner lives, and no temporary is created by any of these
   returns.

## Other findings

- Pre-existing, not fixed here: `AbletonLinkSessionTest` SEGFAULT
  (ctest EXIT=8, twice) on the unmodified tree, after the multicast SKIP, in
  `lmms::AbletonLinkSession::numPeers()` called with a null `this`
  (`test-ableton-1.log`). Also recorded in `cluster-new-p9-16.md:99-103`.
  This job changes no product code, so it cannot be a regression from here.
