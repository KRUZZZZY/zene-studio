FIXED

# Cluster new-p17-162 - A partial script-file read can be executed as a successful run

**Verdict: FIXED** (the finding is REAL; round 2 changes how the regression is driven).

Round-1 review: the regression drove a reader overload that the product change itself had
added, so reversing the product change broke the test build instead of failing the test.
That is fixed below: the regression now uses only API that exists before the fix, builds
with the complete product change reverted, and fails at runtime.

## Evidence that the bug was real

- `src/core/ScriptEngine.cpp:333-339`: `runFile()` returns `ScriptResult::ScriptError` only
  when `readScriptSource(path, MaxScriptSourceBytes, source, error)` returns false; any
  other outcome is treated as a complete script and handed to the worker to run.
- Before the fix, the reader (`include/ScriptEngine.h:118-141` at the base commit) ended its
  64 KiB chunk loop on `chunk.isEmpty()`. A FAILED read also yields an empty chunk, and
  nothing looked at `QFile::error()` afterwards, so a read that errors mid-file handed
  `runFile()` a syntactically complete PREFIX of the script, which ran and could report
  `Ok` while silently skipping the rest - exactly what the finding describes.
- The finding's line 337 has moved: `runFile()` no longer reads the file itself (cluster
  new-p14-292 replaced the `readAll()` with the bounded reader), so the read lives in
  `include/ScriptEngine.h` and `runFile()` is at `src/core/ScriptEngine.cpp:333`.

## The fix (at the cause, one code path)

`include/ScriptEngine.h`, in `readScriptSource(QFile&, path, limit, source, error)`
(`:101`, the reader; the path overload at `:150` opens the file, keeps its size-before-read
refusal verbatim, and delegates at `:170`):

- After the loop, `:127-133` refuses the read when the device reported an error:
  `if (file.error() != QFileDevice::NoError)` -> `cannot read script '<path>': <file
  errorString()>`.
- `source` is assigned only after that check, so no prefix can reach Lua.
- The guard consults the file's ERROR STATE only. It never compares byte counts with the
  file's reported size: a size that is stale (a network share) or larger than the readable
  content (`/sys` attributes report 4096 bytes for a few bytes of text) describes a
  COMPLETE read, and a size heuristic would refuse it. Round 1 had such a comparison; it
  is removed here, both because it could reject a legitimate caller and because it is not
  what the finding asks for ("check the read error after loading the file").
- Unchanged on purpose: the "cannot open script" and both "too large" messages, the
  size-before-read refusal, the bounded read, and `runFile()`'s own logic.
- The pattern is the one this codebase already uses for a file read that must be known
  complete: `src/core/Song.cpp:3141` (`file.error() != QFileDevice::NoError` ->
  `ExportOutcome::Incomplete`), `src/core/CollabSessionSync.cpp:206`,
  `src/core/ControlCommandsProjectLifecycle.cpp:124`,
  `src/core/ControlCommandsScript.cpp:116`.

Callers (checked; both already turn a non-`Ok` result into a failure and neither reads
`source`): `src/core/ControlCommandsScript.cpp:224` (`script.run`, failure branch `:339`)
and `src/core/main.cpp:1645-1656` (headless `--script` prints `lua: <error>` and sets
`EXIT_FAILURE`).

The remaining reader of script-like files, `ScriptImport::readModule`
(`src/core/ScriptImport.cpp:365-391`, the Lua `require` path), has the same shape; it is
reported under Other findings rather than patched here (different subsystem, outside this
finding, no seam that a deterministic test could drive).

## The regression: base-era API only, RED at runtime

`tests/src/core/ScriptEngineTest.cpp`:

- `testScriptFileWithReadErrorIsRefused`: drives the public
  `ScriptEngine::runFile("/proc/self/mem")`. That device opens and fails every read with
  EIO - the shape a filesystem or network share produces mid-read - and the path has
  nothing to do with the script, so the refusal can only come from the read's error state.
  Asserts `ScriptError`, the `cannot read` message, and that no log line was produced (the
  bytes never reached Lua). Left out where the device does not exist (guarded by
  `QFileInfo::exists`, no skip macro).
- `testScriptFileSourceIsReadToTheEnd`: the valid-prefix control. A file whose header and
  first `print` statement form a complete, runnable prefix followed by a second statement
  must run BOTH statements - the reader does not stop at the first complete statement. This
  is the half of the finding that says a prefix must not stand in for the whole file.

Neither test names anything the product change adds; both compile against the base
product (proven below, build exit 0 with the complete product change reverted).

Why the prefix is not delivered by a failing device: a device that delivers a NON-EMPTY
prefix and then a read error cannot be reached through a path on this platform. Probes
(sources and output kept in the log folder, `probe-*.c`, `probe-1.out`..`probe-3.out`):

- `/proc/self/mem` is the one device that errors (EIO), but its reads start at address 0,
  which is unmapped; `vm.mmap_min_addr` is 65536 here, so page 0 cannot be mapped. A seek
  past it needs a file handle, i.e. a product seam - the thing this round removes.
- A seeked `/proc/self/mem` over a guard page does return a full 64 KiB chunk
  (`probe-2.out`: `mem direct, 64 KiB across a guard page: r=65536`), so the mechanism
  exists; a PATH cannot carry the offset (`probe-2.out`: a regular file reopened through
  `/proc/self/fd/N` read from offset 0, and `/proc/self/mem` through that path failed at
  offset 0).
- A pty slave whose master closed returned EOF, not EIO, and the buffered prefix was gone
  (`probe-1.out`: `pty read1=0`).
- Sockets cannot be opened through `/proc/self/fd` (`probe-3.out`: `ENXIO`), although a TCP
  RST does leave queued data readable before `ECONNRESET` (`probe-3.out`: read1=37,
  read2=-1 errno=104). Pipes are openable but end in EOF, never an error.

The guard does not inspect the delivered bytes (it tests `file.error()`), so the empty and
the non-empty prefix take the identical branch; the control test covers the "the whole
file's tail runs" side.

## Verification record

`R=/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-162.r2/logs`;
`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-162`.

| Check | Exact command | Exit |
|---|---|---:|
| Full product change saved | `git diff 34b5e30a245fd42db92770b54f8079204dad0a45 -- include/ScriptEngine.h > $R/product-change-full.patch` | 0 |
| RED: complete product change reverted (base product, base + my test file) | `git apply -R $R/product-change-full.patch` (`$R/1a-red-revert.log`: `REVERSE_EXIT=0`, both files still modified) then `cmake --build build --target zene ScriptEngineTest -j4 > $R/1b-red-build.log 2>&1` | reverse 0, **build 0** - the test COMPILES without the product change |
| RED test run (must fail) | from `$W/build/tests`: `./ScriptEngineTest testScriptFileWithReadErrorIsRefused testScriptFileSourceIsReadToTheEnd > $R/1c-red-test.log 2>&1` | **1** - `FAIL! ... testScriptFileWithReadErrorIsRefused() Actual (int(result)): 2 Expected ...: 1` (`VersionError` from the empty prefix, not a read error); `Totals: 3 passed, 1 failed` |
| GREEN: fix restored | `git apply $R/product-change-full.patch` (`$R/2a-green-apply.log`: `APPLY_EXIT=0`) then `cmake --build build --target zene ScriptEngineTest -j4 > $R/2b-green-build.log 2>&1` | 0, 0 |
| GREEN test run | same two-test run > `$R/2c-green-test.log 2>&1` | **0** - `Totals: 4 passed, 0 failed`; `cannot read script '/proc/self/mem': Input/output error`; `whole script logs: prefix ran\ntail ran` |
| header rebuild (every target present in this tree that includes it) | `for t in zene ScriptEngineTest ScriptBindingsTest ScriptCommandBridgeTest ScriptDawBindingTest ControlAutomationScriptTest ScriptDawModelRegistrationTest ScriptDawEffectsTest ScriptMemoryBudgetTest ScriptImportTest ScriptDawPairReservationTest; do cmake --build build --target "$t" -j4; done > $R/3a-targets.log 2>&1` | 0 for all eleven (`$R/3a-targets.log`) |
| family | from `$W/build/tests`: `ctest -R ScriptEngineTest --output-on-failure > $R/3b-family.log 2>&1` | **0** - 1/1 passed |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W > $R/4a-gates.log 2>&1` | **0** - `RESULT: PASS`, eight rows PASS (`$R/4a-gates.log`) |

Round-1 numbers remain in `.../new-p17-162.r1/logs` (the guard-disabled red/green, the
wider `-R Script` sweep and the pre-existing `ScriptMemoryBudgetTest` failure); this round
does not rely on them.

## Self-check

- **The regression FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: build **0** (it compiles - the round-1 blocker), test run **1**, the failing
  assertion is `testScriptFileWithReadErrorIsRefused` (`$R/1c-red-test.log`). Restored:
  build **0**, test run **0** (`$R/2c-green-test.log`), family `ctest -R ScriptEngineTest`
  **0** (`$R/3b-family.log`).
- **Deterministic.** No sleeps, no wall clock, no threads, no race. The failing read is
  `/proc/self/mem`, which opens and returns EIO for every read with a reported size of 0;
  the control writes a temporary file. The only environment dependence is the existence of
  that device, checked with `QFileInfo::exists` (not a skip macro).
- **Fix at the cause and complete.** One read loop, one caller (`runFile`,
  `src/core/ScriptEngine.cpp:336`); its two callers (`ControlCommandsScript.cpp:224`,
  `src/core/main.cpp:1645`) already turn a non-`Ok` result into a failure and never read
  `source`. The sibling reader for Lua `require` (`ScriptImport::readModule`,
  `src/core/ScriptImport.cpp:365-391`) has the same shape and is listed under Other
  findings, not changed here.
- **No collateral damage.** Complete reads are untouched: the control test runs a
  two-statement script and sees both statements, and the whole `ScriptEngineTest` file
  passes (`$R/3b-family.log`), including the oversized-file refusal, the 2 MiB comment
  script under a 1 MiB Lua budget, and every script file in `data/scripts`. The guard reads
  only `file.error()`, so a read that reached the end of the file cannot be refused; the
  round-1 size comparison that could have refused a complete read of a file with a stale or
  larger reported size is removed. No saved data, no serialization, no undo step and no
  control command is touched (the `ControlCommandsSnapshot` canary is unchanged).
- **The verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.** The unfixed reader is quoted
  above and was executed red.

## Review points from round 1

- *Test-proves-nothing (reader overload).* Removed: the test uses `runFile` and a real
  device only; the reader overload stays product-internal (no test names it), so reversing
  the whole product change compiles the test and fails it at runtime (rows above).
- *Untracked `Testing/` directory.* Removed from the worktree (`build/tests/Testing`, a
  ctest scratch directory) together with `tests/__pycache__`; `git status --porcelain
  --ignored` now lists only the ignored build tree.
- *Proof log directory read-only.* Diagnosed: the round-1 directory
  (`.../new-p17-162.r1/logs`) is on a READ-ONLY mount in this session - `chmod` there fails
  with `Read-only file system` (`$R/5a-permissions.log`), while its files are still readable
  (`head -1 ...r1/logs/gates-1.log` succeeds). This round's proofs are in the writable
  `.../new-p17-162.r2/logs` (`drwxr-xr-x`, files `-rw-r--r--`, same log); nothing this
  report cites depends on writing to the round-1 directory.

## Other findings

- `src/core/ScriptImport.cpp:365-391` (`ScriptImport::readModule`, the Lua `require` path)
  has the SAME defect: `*source = file.read(MaxModuleBytes + 1)` with no `error()` check,
  so a partial module read is loaded as a successful module. Not fixed here (different
  subsystem, outside the finding, and no seam a deterministic test could drive).
- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails on
  this machine with or without this change (an "impossible" allocation succeeds - memory
  overcommit); evidence in `.../new-p17-162.r1/logs/9b-budget-test-without-fix.log`.
- Six tests matching `-R Script` are `Not Run` because their binaries are not built in this
  build tree (`ControllerScriptTest`, `ScriptDawRemovalUndoTest`, `ScriptDawQueueFullTest`,
  `ScriptClockTest`, `ScriptStabilisationTest`, `ScriptBudgetActionTest`), and no plugin
  module was built here until `tripleoscillator` was built
  (`.../new-p17-162.r1/logs/test-8-family-script.log`).
