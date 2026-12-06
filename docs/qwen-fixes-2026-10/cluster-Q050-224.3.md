IMPLEMENTED

# Q050-224.3 - frames attributed to loaded modules in post-processing (stage 3/4 of Q050-224)

Branch `feat/050-Q050-224.3-oc`, worktree `kads-Q050-224.3`. Logs named below are in
`~/.config/kads/zene/state/runs/Q050-224.3.r1/logs/`, which also holds `proof.json`. Builds ran from the worktree
root, tests from `build/tests`, with `QT_QPA_PLATFORM=offscreen` and output redirected to a log (never piped). The
product code tested is commit `453b614177` (tests `85315edca4`, `770cbb43dc`). Feature record:
`docs/050-features/Q050-224.3.md`; design: `docs/CRASH-REPORTER.md` section 2.8.

## Round 2: the review point (weakened test)

Round 1's `fault_inside_a_shared_library_names_the_library` ended in `QSKIP` on non-Linux platforms, which the
submit check flagged as a weakening. Round 2 (`fd5a9d1207`) removes the skip: the case now runs on every POSIX platform
(`strlen` faults inside a system library there: `libc.so.6` on Linux, `libsystem_platform.dylib` on macOS). It asserts
that frame[0] is attributed to a library that is not the test binary, that a module row names that file, that the address
lies in the row's range and that `address - bias == offset`; the stricter `libc` name check stays, under `#if defined(__linux__)`
as an added assertion, not a skip. No other file changed.

Round 2 evidence (logs in `.../runs/Q050-224.3.r2/logs/`): `build-1.log` exit 0; `run-1.log` exit 0, 16 passed, 0 failed,
0 skipped; `test-1.log` exit 0 (`CrashReporterModulesTest`, `CrashReporterFramesTest`, `ControlCrashReporter`,
`ControlCrashReportResolution`, 4/4). Red for the changed case: with only the handler's `appendModules()` call removed,
`build-red.log` exit 0, `run-red.log` **exit 2**, `FAIL! fault_inside_a_shared_library_names_the_library() ... the faulting
frame inside the library was not attributed` (14 passed, 2 failed); restored, `build-green.log` exit 0 and `run-green.log`
**exit 0** (16 passed). The round-1 red/green results below stand (the product code is unchanged).

Delegation (round 2): Haiku ran the build and the four-test run; I ran the red/green probe.

## What was built

Three steps that never share a context (`include/CrashReporterModules.h`, `src/core/CrashReporterModules.cpp`):

1. **Outside signals** - `recordLoadedModules()` (`dl_iterate_phdr` on Linux, `_dyld_*` on macOS) fills a fixed,
   double-buffered table of executable mappings (start, end, bias, path tail). Called from `install()` and after
   `Plugin::instantiate()`; it takes the loader lock and allocates, so it is never on the audio thread or in the handler.
2. **In the handler** - `appendModules()` compares the already-captured frames against that table (integer compares,
   no loader, allocation or lock) and writes `modules=<n>` plus at most 12 `module[j]=0x<start> 0x<end> 0x<bias> <path>` rows.
3. **Next start** - `main()` calls `resolvePendingReport()` after `install()`, before anything offers the report.
   `resolveReportText()` (pure text) rewrites each `frame[i]` as `<file>+0x<offset>` or `unresolved` and appends
   `resolution=v1`, `frames_resolved=`, `frames_unresolved=`. Reports with no frame data, with frames but no `modules=`
   (written before this step), already resolved, over 4096 bytes, or a row cut by the byte cap are left as they were.

Changed inherited files (all already in the divergence ledger; the gate passes): `src/core/Plugin.cpp` (one refresh call
after instantiation), `src/core/main.cpp` (one call plus the include), `src/core/CrashReporter.cpp` (two calls),
`src/core/CMakeLists.txt`, `tests/CMakeLists.txt`.

## Acceptance

| # | Criterion | Test | Log | Exit |
|---|---|---|---|---|
| 1 | Module names are resolved outside signal context and appear with frame addresses in the local report | `CrashReporterModulesTest::real_fault_names_the_module_of_the_faulting_frame` (forked real SIGSEGV; handler report has rows and no `resolution=`; text post-processing gives frame[0] `<binary>+0x<offset>`, offset = address - row bias, address in the row's range, counts consistent) and `fault_inside_a_shared_library_names_the_library` (frame[0] named `libc...`) | `run-green2.log` (16 passed, 0 failed) | 0 |
| 1e2e | The same through the product | `ControlCrashReportResolution`: the running `zene` is sent SIGSEGV (dies by -11), a second real instance on the same working directory resolves the file before offering it; frame[0] attributed with a matching row, raw rows kept. A real before/after is in `e2e-report.log` | `test-4.log`, `test-5.log` | 0 |
| 2 | Unresolvable addresses are explicit; existing reports without frame data remain readable | `unresolvable_addresses_are_written_unresolved`, `faulting_frame_at_a_range_edge_is_exact`, `a_report_with_no_module_rows_marks_every_frame_unresolved`, `a_row_cut_by_the_byte_cap_is_not_believed`, `a_hostile_module_name_cannot_reshape_the_report`, `reports_without_frame_data_come_back_identical`, `reports_from_before_this_step_come_back_identical`, `oversized_input_is_not_treated_as_a_report`, `resolving_twice_changes_nothing_more`, `resolve_pending_report_rewrites_the_file_once`, `resolve_pending_report_leaves_an_old_report_and_a_missing_one_alone` | `run-green2.log` | 0 |
| - | Neighbours | `ctest -R 'CrashReporterModulesTest\|CrashReporterFramesTest\|CrashReporterTest\|CrashReporterArmTest\|ControlCrashReporter\|WorkerAltStackTest'`: 6/6; the earlier 7-test run also held `CrashReporterAppleSignalCheck`. `CrashReporterFramesTest::fatal_handler_enters_neither_allocator_nor_loader` (the handler that now writes the rows) still passes | `test-3.log`, `test-2.log`, `test-5.log` | 0 |

## Self-check

**? Each new test FAILS with your product change reverted, then PASSES restored.**
Yes, both new tests, this session.
- Unit test: with `CrashReporter.cpp` (the `appendModules()` and `recordLoadedModules()` calls), `Plugin.cpp` and
  `main.cpp` reverted to the parent of `453b614177` and `resolveReportText()` / `resolvePendingReport()` stubbed to do
  nothing (the API is kept so the test links), `build-red.log` exit 0, `run-red.log` **exit 9**, `Totals: 7 passed, 9
  failed` (e.g. `the report carries no module row count`, `resolvePendingReport() returned FALSE`; the 7 that pass are
  the "unchanged report" guards, which hold with or without the feature). Restored with `git checkout HEAD --`:
  `build-green.log` exit 0, `run-green.log` **exit 0**, `16 passed, 0 failed`; `test-3.log` exit 0 (6/6).
- End-to-end: with only `main.cpp`'s `resolvePendingReport()` call reverted, `build-red2.log` exit 0,
  `test-red2.log` **exit 8** (`the next start did not resolve the report`); restored, `build-green2.log` exit 0,
  `test-green2.log` **exit 0**.

**? Every acceptance criterion is proven by a test you ran yourself.**
Criterion 1: `real_fault_names_the_module_of_the_faulting_frame`, `fault_inside_a_shared_library_names_the_library`
(`run-green2.log`, exit 0) and `ControlCrashReportResolution` (`test-5.log`, exit 0). Criterion 2: the eleven cases in the
table (`run-green2.log`, exit 0).

**? Each edit is ONE undo step, and every new or changed command has an honest reversibility class.**
No command is added or changed and no model or project data is edited, so there is no undo step; the behaviour is
`not_mutating`. The `crash.*` commands do not read the report's fields, so the snapshot, `doc-figures-gate.py` (exit 0,
`gate-docfig2.log`) and the A16 line are unaffected.

**? Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a signal.**
`recordLoadedModules()` (loader lock, mutex, allocation) runs from `install()` (main/control thread) and from
`Plugin::instantiate()` (GUI/control side); neither is a render or JACK callback, and the render/JACK paths still only
call `noteThreadStackMarker()` as before. `appendModules()` runs only in the fatal handler: integer compares, raw loads
of a static table and the capped appenders - no loader call, allocation, lock or I/O;
`fatal_handler_enters_neither_allocator_nor_loader` still passes with it. `resolvePendingReport()` runs once at start-up.
TSan does not run on this box: the table hand-off (one writer under a mutex, two tables, release/acquire publication) is
an argument; the residual race (a refresh that begins while a handler still reads the previous table could tear one row)
is stated in the feature record, and the handler clamps indexes and bounds string reads so it cannot read out of range.
`submit_check.py` reports `PASS no allocation, lock, signal or I/O added inside audio-path functions`.

**? Old projects still load and render exactly as before; new data round-trips through save and load.**
No project, serialization, song, transport or engine file is touched, and the report is not project data. Old reports
round-trip untouched by design (`reports_without_frame_data_come_back_identical`, `reports_from_before_this_step_come_back_identical`).

**? Completeness: real user path and agent path; the edge case tried.**
User path: a real SIGSEGV of the real `zene` writes the report; the next start resolves it, then the existing offer
dialog (or stderr offer) shows it - `ControlCrashReportResolution`. Agent path: `crash.list_reports` already returns the
file; there is no new action, so no new command. Edge cases tried: both range edges, the return-address (`address - 1`)
rule, an address in no module (`unresolved`, seen for real in `e2e-report.log`: frame[1] of a Qt-library crash), a row cut
by the byte cap, a hostile module name, an old or frame-less report, an oversized file, a missing file, resolving twice,
a fault inside libc, and `offered` sentinel untouched.

**? The GUI test drives the visible control and checks the SAME registered command ran.**
Not applicable: no GUI action and no command is added or changed (`submit_check.py` WARNs "no GUI file changed", "no command
file changed" correspond to this). The existing offer dialog is unchanged.

**? Qt 5.15 / MSVC / macOS < 10.15 portability.**
`resolveReportText()` is plain `std::string` code compiled everywhere; everything POSIX (`open`, `rename`, `dl_iterate_phdr`,
`readlink`, `<link.h>`) is under `#ifndef LMMS_BUILD_WIN32`, with Windows stubs in the same file. The test's POSIX helpers
and `fork` are under `#ifndef Q_OS_WIN`, with a Windows slot asserting the no-op. Darwin code (`_dyld_*`, `getsegmentdata`,
`__LP64__`) predates 10.15 and is compile-only here; hosted CI compiles it. No Qt-6-only API, no `std::filesystem`, no
`small`/`near`/`far`/`interface`/`min`/`max` identifiers. `WasmWorkerPoolTest` (which compiles the reporter units itself)
gains `CrashReporterModules.cpp`; `WANT_WASM` is off on this box, so that target is not built here.

**Gates.** `feature_check.py` could not run: it needs `git checkout` in its shared baseline cache and the lane guard refuses
it (`bunny-guard: ... is not allowed in a Bunny lane`; `feature-check-1.log`). I ran its eight gates myself against the final tree
(with lizard installed in a venv outside the worktree, `lizard-install.log` exit 0): `fork-sources-gate.sh` exit 0
(`gate-fork2.log`), `all-sources-reproduce.sh` exit 0 (`allsrc-3.log`, REPRODUCES), `no-upstream-regression-gate.sh` exit 0
(`gate-noup2.log`), `tests/scripted/check-namespace` exit 0 (`gate-namespace.log`), `no-tautology-gate.sh` exit 0
(`gate-notaut.log`), `doc-figures-gate.py` exit 0 (`gate-docfig2.log`), `complexity-gate.sh --check` exit 0 with no
`REGRESSION:` line (`gate-complexity2.log`), `file-length-gate.sh --check` exit 0 with none (`gate-filelen2.log`). That is
stronger than the wrapper's "nothing new in your files" rule, but it is not the wrapper's own run.
`submit_check.py`: `submit-check-1.log` (before this report) failed only on the missing report and on the wrapper's blocked checkout.

Delegation: Haiku ran the first builds and the 7-test ctest set (it found my test's syntax error and the hostile-name
assertion; I fixed both), and one start was wasted on a no-op call, which used up its budget before the red cycle; I ran the
red/green cycles, the end-to-end test and the gates myself. DeepSeek was not needed.
