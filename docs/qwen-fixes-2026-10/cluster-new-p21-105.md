FIXED

# Cluster new-p21-105 — a Windows control write can spin forever on a zero-byte completion

BUG 6. `src/core/ControlServerWin32.cpp` (`writeAll`, historical line 182; the loop was at
`:185-202` before the fix).

## Verdict: REAL

1. The loop advanced its offset by whatever a completed `WriteFile` reported and had no
   zero-progress case: `src/core/ControlServerWin32.cpp:200-201` before the fix
   (`sent += static_cast<int>(written);` / `if (written > 0) { *idleDeadlineMs = … }`)
   inside `while (sent < bytes.size())` at `:185`. A completion reporting `0` adds nothing,
   so the next iteration offers the SAME range with the SAME size, for ever, on that
   client's thread — and only a positive count refreshed the connection's idle deadline, so
   the deadline could not end it either.
2. A `TRUE` return with zero bytes is a documented outcome. The WriteFile reference
   (learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-writefile) says of
   `lpNumberOfBytesWritten`: "WriteFile sets this value to zero before doing any work or
   error checking. Use NULL for this parameter if this is an asynchronous operation to avoid
   potentially erroneous results." This call passes an `OVERLAPPED` (`:192-193` before the
   fix), which is that asynchronous case.
3. The read side of the same transport already ends on a zero-byte completion:
   `src/core/ControlServerWin32.cpp:296` — `if (got == 0) { return false; } // a clean EOF`.
   The write side lacked the matching rule, so the sibling contract was inconsistent.
4. `writeAll` is file-local (`namespace {` at `:85`): its only callers are in this file,
   `win32WriteEvents` (`:589`) and `win32ServeBuffer` (`:616`, `:625`, `:635`), and all four
   treat `false` as "the connection is over" (break, `DisconnectNamedPipe`, `CloseHandle`) —
   which is what a stalled pipe needs.

The product fix is the one round 1 shipped and the review accepted ("the zero-progress
guard matches the reported defect"): `include/NamedPipeWrite.h:74` —

```cpp
if (written == 0) { return PipeWriteEnd::Stalled; }
```

— inside the portable chunked-write loop, with `writeAll` (`src/core/ControlServerWin32.cpp:187-209`)
as the pipe adapter over it. The same `OVERLAPPED`/`ResetEvent`/`WriteFile`/`waitForIo`
statements as before, no new Windows call, no new wait, no allocation; the progress
callback runs only after a chunk that moved the offset, so the idle deadline behaves
exactly as before. Product code is unchanged in round 2.

## Round 2: the send-back and what changed

The review rejected the **proof**, not the guard:

> [test-proves-nothing] The regression switches to a handwritten loop and unconditional
> failure when the product header is absent, so its red run does not establish that the same
> test detects the product bug. … Replace the unconditional fallback with a deterministic
> regression that exercises the actual product behavior in both red and green
> configurations. … without relying on a copied loop or unconditional failure.

What changed (test files only):

- `tests/src/core/ControlShutdownHookTest.cpp:65-70` now includes `NamedPipeWrite.h`
  unconditionally — there is no `__has_include` and no `LMMS_HAVE_NAMED_PIPE_WRITE`.
- `tests/src/core/ControlShutdownHookTestParts2.h:266` — the BUG 6 case has no `#if`,
  `#else` or `QFAIL`. Every phase calls the product's own `writeAllChunked()`; the
  assertions are identical in the fixed and the pre-fix tree.
- The stall phase (`:301-322`) is bounded *in the fake writer*, not in the test's verdict:
  the writer refuses the peer after three identical offers, so a loop without the guard
  stops and reports through the assertions instead of hanging the run. With the guard the
  FIRST offer ends the write.
- The `.h`-absent fallback, the copied pre-fix loop and the unconditional failure are gone.
  The red run below fails a real assertion inside the same case:
  `'end == PipeWriteEnd::Stalled' returned FALSE`.

The two other review notes are environment, not code, and are answered under "Self-check".

## Test matrix

One QTest slot, `ControlShutdownHookTest::namedPipeWriteStopsWhenAChunkTakesNothing`
(declared `tests/src/core/ControlShutdownHookTest.cpp`, defined
`tests/src/core/ControlShutdownHookTestParts2.h:266`). It drives the product loop with a
writer that plays the pipe: no sleeps, no threads, no pipe, no clock, no filesystem.

| path | assertion |
|---|---|
| normal | 300 bytes taken 128 at a time → `Complete`, offsets `0,128,256`, progress 3 |
| failure | the second chunk is refused → `PeerGone`, offsets `0,128`, the refused chunk does not refresh the deadline (progress 1) |
| exhaustion / the bug | a completed chunk reports 0 bytes → `Stalled` after ONE offer (offsets `0`, progress 0); the writer bounds a retrying loop so it fails the assertion instead of hanging |
| exhaustion | one byte per call finishes 4 bytes; an empty payload calls the writer zero times |
| reconfiguration | the pipe's appetite changes mid-write (1,2,3,4 bytes) → `Complete`, offsets `0,1,3,6` |
| audio thread | not involved: a control client thread, and the loop neither allocates, locks nor logs |
| platform builds | Linux (here): the loop is compiled and driven. Windows (CI only): `ControlServerWin32.cpp` is `#if defined(Q_OS_WIN)`, so MSVC/MinGW is the platform verdict for the adapter, as `docs/CONTROL-NAMED-PIPE.md` §4 records |

## Proof: the same test, both product states

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-105.r2/logs`. Every command below
writes its own log there and its exit code is copied from `<log>.exit`; none is reported
through a pipe. Every build runs with `CCACHE_DISABLE=1` (see Other findings) and `-j4`.

`fix.patch` is the product-side delta of this round: the two lines that carry the fix, so
applying it restores the pre-fix product and `git apply -R` restores the fix.

```
$ git diff -- include/NamedPipeWrite.h src/core/ControlServerWin32.cpp > logs/fix.patch   # DIFF_EXIT=0
diff --git a/include/NamedPipeWrite.h b/include/NamedPipeWrite.h
@@ -71,9 +71,8 @@ PipeWriteEnd writeAllChunked(int totalBytes, WriteChunk&& writeChunk, OnProgress
 		{
 			return PipeWriteEnd::PeerGone;
 		}
-		if (written == 0) { return PipeWriteEnd::Stalled; }
 		sent += static_cast<int>(written);
-		onProgress();
+		if (written > 0) { onProgress(); }
 	}
 	return PipeWriteEnd::Complete;
```

| # | state | command (cwd = worktree unless it says build/tests) | result | EXIT | log |
|---|---|---|---|---:|---|
| 1 | fixed | `CCACHE_DISABLE=1 cmake --build build --target ControlShutdownHookTest -j4` | `Built target ControlShutdownHookTest` | 0 | `build-1-green.log` |
| 2 | fixed | `cd build/tests && ctest -R '^ControlShutdownHookTest$' --output-on-failure` | `100% tests passed out of 1` | 0 | `test-1-green.log` |
| 3 | pre-fix guard removed (`git apply fix.patch`, APPLY_UNFIX_EXIT=0) | build + ctest as above | `FAIL!  : …namedPipeWriteStopsWhenAChunkTakesNothing() 'end == PipeWriteEnd::Stalled' returned FALSE. (a completed zero-byte chunk was not reported as a stall: the same range was offered again instead of the write ending)`, `Totals: 16 passed, 1 failed` | **8** | `build-3-red.log` (0), `test-3-red.log` |
| 4 | fixed (`git apply -R fix.patch`, RESTORE_APPLY_EXIT=0) | build + ctest as above, target `zene ControlShutdownHookTest` | `100% tests passed out of 1` | 0 | `build-4-restored.log` (0), `test-4-green.log` |
| 5 | fixed | `cd build/tests && ./ControlShutdownHookTest namedPipeWriteStopsWhenAChunkTakesNothing` | `PASS : …namedPipeWriteStopsWhenAChunkTakesNothing()`, `Totals: 3 passed, 0 failed, 0 skipped` | 0 | `qt-test-1-green.log` |
| 6 | fixed | `cmake --build build --target ControlRegistryTest -j4` then `ctest -R '^(ControlShutdownHookTest\|ControlRegistryTest)$'` | `2/2 Test #105 … Passed`, `100% tests passed out of 2` | 0, 0 | `build-5-sibling.log`, `test-6-family.log` |
| 7 | fixed | `FEATURE_CHECK_LOG_DIR=…/feature-check python3 …/feature_check.py <worktree>` | 8 rows, every one PASS, `RESULT: PASS` | 0 | `gates-1.log` |

Rows 3 and 4 are the 4b proof in both directions, on the same test binary: the only
difference between the red and the green run is the two lines of the product loop. Row 3's
failure is an assertion about product behaviour, not a fallback, and the run does not hang.

## Verification limits (unverified)

This host is Linux and has no MinGW, MSVC or Windows SDK, so the Windows adapter
(`src/core/ControlServerWin32.cpp:187-209`) was not compiled or run here; Windows CI is its
build verdict. What was compiled and run is the loop it delegates to and the test that
drives it. `nm -C build/src/CMakeFiles/lmmsobjs.dir/core/ControlServerWin32.cpp.o` on this
POSIX build lists no defined symbol (`U qt_version_tag`, `u qt_version_tag_use`), so nothing
from the patch reaches the Linux product binary.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Row 3 vs rows 1-2/4: guard removed → ctest **8** with
  `'end == PipeWriteEnd::Stalled' returned FALSE`; guard restored → ctest **0**. The test
  source is identical in both runs (`git diff` at that point touches only
  `include/NamedPipeWrite.h`), so the same assertions produced both outcomes.
- **The test is deterministic.** No wall-clock timing, sleeps, threads, pipe or filesystem:
  the product loop takes its chunk writer and progress callback as parameters, so each phase
  is a pure function of fixed arguments. The stall phase's writer bounds itself at three
  offers purely so a *pre-fix* loop terminates; the fixed loop stops on the first offer, and
  both the outcome (`Stalled`) and the attempt count (`0`) are asserted.
- **The fix is at the cause and complete.** The cause is "advance by `written`, retry the
  remainder" with no zero-progress case; the rule now lives in one function and returns
  `Stalled`. Callers: `:589`, `:616`, `:625`, `:635` already treat `false` as
  end-of-connection. Siblings: the read side had the rule already (`:296`); the POSIX path
  (`src/core/ControlServer.cpp`) writes through its own socket and does not compile
  `ControlServerWin32.cpp` at all. The counter type is unchanged in domain (the old loop's
  `sent` was already an `int`; control replies are bounded far below `INT_MAX`).
- **No collateral damage.** No data format, project file, model, command or undo path
  changed; the only product behaviour that differs is that a write which completes with
  zero bytes ends the connection instead of looping. No limit was added, so no caller that
  legitimately exceeds one can be rejected.
- **The ALREADY-FIXED / FALSE-POSITIVE ask is not applicable.** The verdict is `FIXED`; the
  evidence is under "Verdict: REAL".
- **Send-back point: "red run fails in an unconditional test fallback".** Fixed as described
  in "Round 2": the fallback, the copied loop and the `QFAIL` are deleted
  (`ControlShutdownHookTestParts2.h:266-368` has no `#if`/`#else` for this case), and row 3
  fails the assertion `end == PipeWriteEnd::Stalled` against the product loop.
- **Send-back point: "the focused test passes with TMPDIR=/tmp; without it existing socket
  tests fail because their paths exceed the Unix socket length limit".** That is a
  pre-existing property of the two POSIX socket slots in this fixture, not of the new case:
  they build a socket path from `QDir::tempPath()`. I did not set `TMPDIR` in any run (the
  environment's default is used), and the new case never touches the filesystem — it passes
  on its own (row 5, `0 skipped`) and inside the binary (rows 2, 4, 6). Not fixed here:
  changing those slots is outside this cluster.
- **Send-back point: "two untracked Testing/Temporary files were left untouched".** They are
  ctest's own artifacts under the build tree (`build/tests/Testing/Temporary/…`), and the
  whole `build/` tree is git-ignored (`git status --ignored` reports `!! build/`).
  `git status --porcelain` is clean apart from this cluster's own files, and nothing in that
  directory is a build input or is committed. I left them in place.
- **Pre-submit check.** `python3 …/submit_check.py <worktree> new-p21-105` printed
  `RESULT: PASS - submit` with no FAIL item (exit 0, `submit-1.log` in this run's log
  folder; re-run on the final commit as `submit-2.log`).

## Other findings

- ccache (the configured compiler launcher) returns a stale object when a header appears or
  disappears behind `__has_include`; round 1's `build-3-green.log` relinked a stale object
  for exactly that reason. Every build in this round therefore runs with
  `CCACHE_DISABLE=1`. Not a product defect.
- The broad `^Control` ctest family has 93 failures in this lane's environment (missing
  plug-in set: `The plugin "tripleoscillator" wasn't found or could not be loaded!`, `FAIL:
  plugin.list is not broken down by format: {'ladspa': 10}`, no ALSA sequencer), as recorded
  in round 1 (`runs/new-p21-105.r1/logs/test-7-family.log`). Unrelated to this patch, whose
  POSIX object is empty; not fixed here.
- The two POSIX socket slots in `ControlShutdownHookTestParts2.h` depend on a short temp
  path (`QDir::tempPath()` + socket name vs `sun_path`). Pre-existing, not this cluster.
