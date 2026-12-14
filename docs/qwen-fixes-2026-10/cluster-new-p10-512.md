FALSE-POSITIVE

# Cluster new-p10-512: readable pipe executor getters can return dangling references

## Verdict

FALSE-POSITIVE. The finding's premise — "If `io_object_impl::get_executor()` returns an executor by value" — is false in this vendored Asio. `io_object_impl::get_executor()` returns a `const executor_type&` to the stored `executor_` member, so neither the pipe getter nor `initiate_async_read_some::get_executor()` can bind a reference to a destroyed temporary. No product code changed; a guard test pins the contract.

## Evidence

- `src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:113-116`: `const executor_type& get_executor() noexcept { return executor_; }` — a reference, not a value.
- `src/3rdparty/ableton-link/asio/include/asio/detail/io_object_impl.hpp:170`: `executor_type executor_;` is a stored member, initialised at `:50` (`executor_(ex)`) and `:59` (`executor_(context.get_executor())`), so the reference's lifetime is the pipe object's lifetime.
- `src/3rdparty/ableton-link/asio/include/asio/basic_readable_pipe.hpp:273-276`: public getter `const executor_type& get_executor() noexcept { return impl_.get_executor(); }`.
- `src/3rdparty/ableton-link/asio/include/asio/basic_readable_pipe.hpp:599-602`: initiation getter `const executor_type& get_executor() const noexcept { return self_->get_executor(); }` — the same stored executor.
- `src/3rdparty/ableton-link/asio/include/asio/basic_readable_pipe.hpp:613-615`: initiation `operator()` passes `self_->impl_.get_executor()` directly to the service, consistent with a stored-member reference.
- `src/3rdparty/ableton-link/asio/include/asio/basic_readable_pipe.hpp:627`: the pipe holds `detail::io_object_impl<...>` `impl_`; it does not use `basic_io_object`.
- `src/3rdparty/ableton-link/asio/include/asio/basic_io_object.hpp:104-107`: the by-value getter the finding cites (`executor_type get_executor() noexcept { return service_.get_io_context().get_executor(); }`) belongs to the deprecated `basic_io_object`, which stores no executor and is not used by the pipes.
- Sibling (same pattern, same conclusion): `basic_writable_pipe.hpp:273-275` (public) and `:595` (initiation) use the identical `io_object_impl`-backed `const executor_type&` form; `basic_file.hpp:398` likewise. The vendored Asio pipe/file family is uniformly `io_object_impl`-backed, so a readable-pipe-only by-value change would be an inconsistent one-off against the byte-identical vendoring pinned at `tests/upstream-modifications.txt:1526` and `src/3rdparty/ableton-link/MANIFEST.tsv:22`.
- Lifetime caveat (either way): a `const&` getter is valid only while the pipe (and its `impl_`) lives; holding it past pipe destruction is caller UB. `io_object_impl` move-assignment reconstructs `executor_` in place (`io_object_impl.hpp:105-106`).

## Sanitizer probe (logs/pipe_executor_probe.cpp)

`g++ -std=c++20 -DASIO_STANDALONE -I src/3rdparty/ableton-link/asio/include -fsanitize=address,undefined -fno-sanitize-recover=all`: build EXIT=0, run EXIT=0. All five checks print 1: both pipe getters' `decltype` is `const Executor&`; the address is stable across calls (`0x7bcd425f00d8 == 0x7bcd425f00d8`); distinct pipes return distinct addresses; the held reference's context is the pipe's own `io_context`; the address survives copying the value out. No sanitizer report while holding and using the reference with the pipe alive.

## Change made

- `tests/src/core/AbletonLinkPipeExecutorTest.cpp` (new): five QTest slots pinning address stability across calls (readable and writable), distinct addresses for distinct pipes, and that each held reference's context is the pipe's `io_context`; compile-time `static_assert`s pin `decltype(pipe.get_executor())` as `const Executor&`. Deterministic: no I/O, threads, clock or sleeps. Guarded by `ASIO_HAS_PIPE` (`detail/config.hpp:1106-1120`); elsewhere it compiles to the no-op main, like `AbletonLinkFdSetAdapterTest`'s Windows branch.
- Registrations: `tests/src/core/AbletonLinkPipeExecutorTest.cpp` in `tests/fork-sources.txt` and `tests/all-sources.txt` (both in recipe byte order — `...InteropTest`, `...PipeExecutorTest`, `...SessionTest`); `tests/CMakeLists.txt` adds it to the `LMMS_HAVE_ABLETON_LINK` list and links `ableton_link`; two lines in `tests/upstream-modifications.txt` recording the test and the CMakeLists registration.
- No product file changed. The suggested by-value return would diverge a byte-identical vendored header (`tests/upstream-modifications.txt:1526`, `MANIFEST.tsv:22`) and contradict the documented Asio API, to fix a defect that does not exist.

## Commands and exit codes

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `g++ -std=c++20 -DASIO_STANDALONE -I src/3rdparty/ableton-link/asio/include -fsanitize=address,undefined ... pipe_executor_probe.cpp` | 0 | `probe-build.log` |
| 2 | `.../pipe_executor_probe_asan` | 0 | `probe-run.log` (all checks 1) |
| 3 | `cmake --build build --target AbletonLinkPipeExecutorTest -j4` (before regen) | 2 | `build-1.log` (`No rule to make target` — Makefile predated the CMakeLists edit) |
| 4 | `make -C build/tests rebuild_cache` | 0 | `rebuild-cache.log` |
| 5 | `cmake --build build --target AbletonLinkPipeExecutorTest -j4` | 0 | `build-3.log` |
| 6 | `ctest -R '^AbletonLinkPipeExecutorTest$' --output-on-failure` (from `build/tests`) | 0 | `test-1.log` (`1/1 Passed`) |
| 7 | `./AbletonLinkPipeExecutorTest -v2` | 0 | `test-2-binary.log` (`Totals: 7 passed, 0 failed`) |
| 8 | `ctest -R '^AbletonLink'` (family, before building siblings) | 8 | `test-3-family.log` (10 `Not Run` — unbuilt binaries, not failures) |
| 9 | `cmake --build build --target AbletonLinkAllocatorTest AbletonLinkFdSetAdapterTest AbletonLinkWorkDispatcherTest -j4` | 0 | `build-4-siblings.log` |
| 10 | `ctest -R '^(...)$'` (new test + three nearest siblings) | 0 | `test-4-siblings.log` (`4/4 Passed`) |
| 11 | `python3 .../feature_check.py <worktree>` (round 1) | 1 | `gates-1-feature-check.log` (fork-sources, all-sources-reproduce FAIL) |
| 12 | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-4.log` (`REPRODUCES`) |
| 13 | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources-4.log` (`PASS`) |
| 14 | `python3 .../feature_check.py <worktree>` (final) | 0 | `gates-2-feature-check.log` (all 8 PASS) |

RED/GREEN (step 4b) does not apply: there is no product change to revert. The guard test passes on the unchanged code (commands 6, 7), which is the expected result for a contract that already holds; it is a guard, not regression proof.

## Self-check

1. **Regression fails with the change reverted, then passes.** Not applicable — no product change. The new test passes on the unchanged code (commands 6-7), so it is a contract guard.
2. **Deterministic.** Yes. Construction plus address/context comparisons only: no timing, sleeps, threads, sockets or clock.
3. **Fix at the cause and complete.** No fix needed. Every sibling of the changed (none) code was checked: writable pipe (`basic_writable_pipe.hpp:273,595`), `basic_file` (`:398`), the initiation getters and `operator()` (`basic_readable_pipe.hpp:599-615`) — all `io_object_impl`-backed references to stored members.
4. **No collateral damage.** No product code changed, so no project, save format or caller behaviour changes; the vendored headers stay byte-identical to their pins.
5. **Verdict evidence.** `io_object_impl.hpp:113-116,170`, `basic_readable_pipe.hpp:273-276,599-615,627`, `basic_io_object.hpp:104-107`, plus the ASan/UBSan probe (commands 1-2).
6. **Audio thread.** Nothing added to any audio path; the test runs only in its own binary.
7. **Old projects load and render as before.** Unchanged: no product code.
8. **Portability.** Guarded by `ASIO_HAS_PIPE`; the no-pipe branch is a no-op main returning 0 (same shape as `AbletonLinkFdSetAdapterTest`'s Windows branch). Verified on Linux here; not verified on Windows/IOCP — the `io_object_impl` member is platform-independent (`detail/io_object_impl.hpp` has no platform branches), so the contract reading holds there too.
9. **Sibling commands.** No command files changed; no control commands added.

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-512` → EXIT=0 (`submit-check-1.log`): commits on the branch PASS, working tree clean PASS, report PASS, tests added or changed PASS (claim-only closure), new test files registered PASS, gates PASS. RESULT: PASS - submit. The five ASK items are answered in the Self-check above (1: no product change to revert — guard test, commands 6-7; 2: deterministic construction/address comparisons; 3: siblings checked — writable pipe, basic_file, initiation paths; 4: no product code changed; 5: `io_object_impl.hpp:113-116,170` and the probe).
