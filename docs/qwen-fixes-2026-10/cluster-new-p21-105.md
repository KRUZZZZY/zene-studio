FIXED

# Cluster new-p21-105 — a Windows control write can spin forever on a zero-byte completion

BUG 6. `src/core/ControlServerWin32.cpp` (`writeAll`, historical line 182; the loop
was at `:185-202` before this change).

## Verdict: REAL

1. The loop advanced its offset by whatever a completed `WriteFile` reported and had
   no zero-progress guard: `src/core/ControlServerWin32.cpp:200-201` before the change
   (`sent += static_cast<int>(written);` / `if (written > 0) { *idleDeadlineMs = … }`)
   inside `while (sent < bytes.size())` at `:185`. A completion reporting `0` adds
   nothing, so the next iteration offered the SAME range with the SAME size, forever,
   on that client's thread — and the only thing that refreshed the connection's idle
   deadline was a positive count, so the deadline could not end it either.
2. A `TRUE` return with zero bytes is a documented outcome, not an impossible one. The
   WriteFile reference (learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-writefile,
   fetched this session) says of `lpNumberOfBytesWritten`: "WriteFile sets this value to
   zero before doing any work or error checking. Use NULL for this parameter if this is an
   asynchronous operation to avoid potentially erroneous results." This code passes an
   `OVERLAPPED` (`:192-193` before the change), which is exactly the asynchronous case.
3. The read side of the same transport already ends on a zero-byte completion:
   `src/core/ControlServerWin32.cpp:296` — `if (got == 0) { return false; } // a clean
   EOF`. The write side lacked the matching rule, so the sibling contract was
   inconsistent, not merely absent.
4. The function is file-local (`namespace {` at `:85`), so its only callers are in this
   file: `win32WriteEvents` (`:589`) and `win32ServeBuffer` (`:616`, `:625`, `:635`).
   All four treat `false` as "the connection is over" (break, `DisconnectNamedPipe`,
   `CloseHandle`), which is what a stalled pipe needs.

## Fix (at the cause)

- `include/NamedPipeWrite.h` (new, fork code): `writeAllChunked()` is the chunked write
  loop, kept out of the Windows-only translation unit because everything in
  `ControlServerWin32.cpp` is inside `#if defined(Q_OS_WIN)` and this host compiles none
  of it. `include/NamedPipeWrite.h:74` — `if (written == 0) { return PipeWriteEnd::Stalled; }`:
  a completed chunk that takes no bytes is a stall, not progress. Progress callback
  (`onProgress`) still runs only after a chunk that moved the offset, so the idle
  deadline behaves exactly as before.
- `src/core/ControlServerWin32.cpp:187-209`: `writeAll` is now the pipe adapter — the same
  `OVERLAPPED`/`ResetEvent`/`WriteFile`/`waitForIo` statements, moved into the chunk
  callback — over that loop. No new Windows API call, no new wait, no new allocation:
  the loop only compares counters and calls the caller's callbacks.
- Same pattern as the existing seam from cluster 3118 (`include/RestartableThread.h`), which
  is the accepted way to test this `Q_OS_WIN`-only transport on a POSIX host.

Callers and siblings checked: the four call sites above keep their behaviour (`false` →
connection retired); the read sibling `readChunk` (`:296`) already had the rule; `written`
stays a 32-bit count (it was `DWORD`; the loop's `sent` was already an `int`, and control
replies are bounded far below `INT_MAX` — `control.commands_list` is a few hundred KB);
no control command, undo step, model or render path is touched, and the idle deadline is
refreshed on the same events as before.

## Test matrix

One QTest slot, `ControlShutdownHookTest::namedPipeWriteStopsWhenAChunkTakesNothing`
(declared in `tests/src/core/ControlShutdownHookTest.cpp`, defined in
`tests/src/core/ControlShutdownHookTestParts2.h:263`). It drives the real loop with a
writer that plays the pipe: no sleeps, no threads, no pipe, no clock.

| path | assertion |
|---|---|
| normal | 300 bytes taken 128 at a time → `Complete`, offsets `0,128,256`, progress 3 |
| failure | the second chunk is refused → `PeerGone`, offsets `0,128`, the refused chunk does not refresh the deadline (progress 1) |
| exhaustion / the bug | a completed chunk reports 0 bytes → `Stalled` after ONE offer (offsets `0`, progress 0). Pre-fix the same range is offered again, and again |
| exhaustion | one byte per call finishes 4 bytes; an empty payload calls the writer zero times |
| reconfiguration | the pipe's appetite changes mid-write (1,2,3,4 bytes) → `Complete`, offsets `0,1,3,6` |
| audio thread | not involved: this runs on a control client thread, and the loop neither allocates, locks nor logs |
| platform builds | Linux (here): the loop is compiled and driven. Windows (CI only): `ControlServerWin32.cpp` is `#if defined(Q_OS_WIN)`, so MSVC/MinGW is the platform verdict for the adapter, as `docs/CONTROL-NAMED-PIPE.md` §4 records |

The regression lives in the existing control-transport test file because a lane build tree
cannot be reconfigured (the guard refuses `cmake -S`), so no new test target can be added.

## Commands and exit codes (this session)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-105.r1/logs`.
Every line below is copied from those logs; no command is reported through a pipe.

| # | command (cwd) | fragment of the output | EXIT | log |
|---|---|---|---:|---|
| 1 | `cmake --build build --target ControlShutdownHookTest -j4` (worktree) | `error: … namedPipeWriteOffsets … defined but not used [-Werror=unused-function]` (first RED attempt; helper now inside the seam branch) | 2 | `build-1-red.log` |
| 2 | same, after the guard | `Built target ControlShutdownHookTest` | 0 | `build-2-red.log` |
| 3 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `FAIL!  : …namedPipeWriteStopsWhenAChunkTakesNothing() a completed zero-byte pipe write re-offered the same 300-byte range 8 times without advancing the offset: the write never ends`, `0% tests passed` | **8** | `test-1-red.log` |
| 4 | `cmake --build build --target ControlShutdownHookTest -j4`, then `touch tests/src/core/ControlShutdownHookTest.cpp`, `CCACHE_DISABLE=1 cmake --build …`, (worktree) | `Built target ControlShutdownHookTest` | 0, 0 | `build-4-green.log`, `build-5-green.log` |
| 5 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `100% tests passed out of 1` | 0 | `test-4-green.log` |
| 6 | `cd build/tests && ./ControlShutdownHookTest namedPipeWriteStopsWhenAChunkTakesNothing` | `PASS   : …namedPipeWriteStopsWhenAChunkTakesNothing()`, `Totals: 3 passed, 0 failed, 0 skipped` | 0 | `qt-test-1-green.log` |
| 7 | `git diff -- include/NamedPipeWrite.h src/core/ControlServerWin32.cpp > logs/fix.patch` (after `git add -N` the new header) | patch written, `new file mode 100644` | 0 (`DIFF_EXIT=0`) | `fix.patch` |
| 8 | `git apply -R logs/fix.patch` | product hunks reversed, header deleted | 0 (`REVERSE_APPLY_EXIT=0`) | shell, stdout captured below |
| 9 | `touch tests/src/core/ControlShutdownHookTest.cpp && CCACHE_DISABLE=1 cmake --build build --target ControlShutdownHookTest -j4` (reversed) | `Built target ControlShutdownHookTest` | 0 | `build-6-reversed.log` |
| 10 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` (reversed) | `FAIL!  : …namedPipeWriteStopsWhenAChunkTakesNothing() a completed zero-byte pipe write re-offered the same 300-byte range 8 times …` | **8** | `test-5-reversed.log` |
| 11 | `git apply logs/fix.patch` | product hunks restored | 0 (`RESTORE_APPLY_EXIT=0`) | shell |
| 12 | `touch … && CCACHE_DISABLE=1 cmake --build build --target zene ControlShutdownHookTest -j4` (restored) | `Built target ControlShutdownHookTest` | 0 | `build-7-restored.log` |
| 13 | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` (restored) | `100% tests passed out of 1` | 0 | `test-6-restored.log` |
| 14 | `cd build/tests && ctest -R '^Control' --output-on-failure -j4` (the family) | `49% tests passed, 93 tests failed out of 181`; `Test #105: ControlShutdownHookTest … Passed`, see the note below | 8 | `test-7-family.log` |
| 15 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 …/feature_check.py <worktree>` | 8 rows, every one PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`), `RESULT: PASS` | 0 | `gates-1.log` |

Rows 7–13 are the required 4b proof on the current tree: with the product change reversed
the regression fails (ctest exit 8) and restored it passes (exit 0).

Note on row 14: the 93 failures are this lane's environment, not this patch. The failing
tests are control *driver* tests that need the full plug-in set: their own output says
`The plugin "tripleoscillator" wasn't found or could not be loaded! Reason: "Plugin not
found."`, `FAIL: plugin.list is not broken down by format: {'ladspa': 10}` and
`ALSA lib seq_hw.c … open /dev/snd/seq failed` (`test-8-sample.log`, EXIT=8; the same two
tests fail alone, serially). The patch cannot reach them on this platform:
`nm -C build/src/CMakeFiles/lmmsobjs.dir/core/ControlServerWin32.cpp.o` lists no defined
symbol (`U qt_version_tag`, `u qt_version_tag_use` only — the TU is empty on POSIX by
design), and `NamedPipeWrite.h` is included only by that TU and by the test
(`evidence-win32-tu-empty.log`). I did not re-run the family on the base tree; that
comparison is the one claim here I did not execute.

Build note (not a product defect): `ccache` is the configured compiler launcher, and it
returns a stale object when a header appears or disappears behind `__has_include`
(`build-3-green.log` relinked a stale object; `touch` alone did not refresh it). The
reversed/restored builds therefore run with `CCACHE_DISABLE=1`, which is why rows 9 and 12
say so.

## Verification limits (unverified)

This host is Linux and has no MinGW, MSVC or Windows SDK, so the Windows adapter
(`src/core/ControlServerWin32.cpp:187-209`) was NOT compiled or run here; the Windows CI
job is its verdict. What was compiled and run is the loop it delegates to, and the test
that drives it. The `__has_include` fallback branch of the test (`ControlShutdownHookTestParts2.h:361-379`)
drives the pre-fix loop, bounded at 8 attempts — that bound is the only thing there the
product did not have, and it exists so a reversed run reports the defect instead of hanging.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Rows 8–13: `git apply -R` → build 0 → ctest **8** (`FAIL!` with the defect
  message); `git apply` → build 0 → ctest **0**. The first RED run (rows 1–3) failed before
  any product change existed.
- **The test is deterministic.** It has no wall-clock timing, sleeps, threads or pipe: the
  seam `writeAllChunked()` takes the chunk writer as a template parameter and every phase
  passes a pure lambda with fixed sizes, so each result is a function of the arguments
  only. The one time-shaped value in the product (the idle deadline) is passed as a
  callback and asserted by counting calls, not by measuring time.
- **The fix is at the cause and complete.** The cause is the "advance by `written`, retry
  the remainder" rule with no zero-progress case; that rule now lives in one place and
  returns `Stalled`. Callers: all four `writeAll` call sites (`:589`, `:616`, `:625`,
  `:635`) already treat `false` as end-of-connection, so nothing else had to change.
  Siblings: the read side had the rule already (`:296`); the POSIX path is untouched
  (`src/core/ControlServer.cpp` writes through the socket's own `write`, and the POSIX
  build does not compile `ControlServerWin32.cpp` at all).
- **No collateral damage.** No data format, project file, model or command changed; the
  only product behaviour that differs is that a write which completes with zero bytes now
  ends the connection instead of looping. No limit was added, so no caller that
  legitimately exceeds one can be rejected. Old projects and saved data are not touched.
- **Verdict evidence (REAL).** `src/core/ControlServerWin32.cpp:185`, `:200-201` (pre-fix
  loop), `:296` (the read sibling's rule), `:187-209` (post-fix adapter),
  `include/NamedPipeWrite.h:74` (the stall rule), and the WriteFile reference quoted above.
- **The ALREADY-FIXED / FALSE-POSITIVE ask is not applicable.** The verdict is `FIXED`;
  the code that shows the defect and the contract it broke is cited under "Verdict: REAL"
  above, and there is no claim that the tree already had the fix.
- **Pre-submit check.** `python3 …/submit_check.py <worktree> new-p21-105` printed
  `RESULT: PASS - submit` with no FAIL item (exit 0, `submit-1.log`).

## Other findings

- `tests/src/core/ControlShutdownHookTestParts2.h` still contains pre-existing
  `QSKIP("the control socket is AF_UNIX only …")` lines in other slots. I added none and
  changed none; they are out of this cluster's scope.
- The 93 environment failures of the `^Control` family (missing plug-in set / no ALSA
  sequencer) are a property of this lane's build tree, not of this cluster. Not fixed
  here.
