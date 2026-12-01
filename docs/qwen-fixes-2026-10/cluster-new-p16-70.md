FIXED

# cluster new-p16-70 — a directory can be accepted as the stem CLI path

## Finding

`locateCli()` in `src/core/ExternalProcessStemSeparator.cpp` accepted any path that
`QFileInfo::exists()` said exists. `QFileInfo::exists()` is true for a directory, so
`LMMS_STEM_CLI=/some/directory` was returned as the CLI script. The CLI is one leg of
availability: `isAvailable()` calls `locateCli()`, and `ControlStemSupport`'s
`probe()`/`fetchable()` (`src/core/ControlStemSupport.cpp:402,420`) reach it when the
build runs the external-process backend. Availability therefore reported the backend
usable and the separation then handed a directory to Python as the script argument.

Verdict: **REAL**. Reproduced on the branch before any product change: the regression
test's first assertion failed against the unfixed code (log `test-1.log`, EXIT=8):

    708: FAIL!  : StemSplitPipelineTest::testCliPathMustBeAReadableRegularFile()
         'ExternalProcessStemSeparator::locateCli(&error).isEmpty()' returned FALSE.
         (a directory must not be accepted as the stem CLI)

## Evidence (file:line, before the fix)

- `src/core/ExternalProcessStemSeparator.cpp:157` — `if (QFileInfo::exists(env))`
  inside the `LMMS_STEM_CLI` branch of `locateCli()` (function starts at `:152`).
  Qt's `QFileInfo::exists()` is "the file exists", not "the file is a regular file":
  it is true for a directory.
- `src/core/ExternalProcessStemSeparator.cpp:175` — `if (QFileInfo::exists(candidate))`,
  the same test for the discovered candidates (`LMMS_STEM_CLI_DEFAULT`, the two
  `<appdir>/…/stem_split_cli.py` locations), so a directory at any of them was accepted too.
- `src/core/ExternalProcessStemSeparator.cpp:207` (pre-fix, inside `isAvailable()` at
  `:196`; the finding's historical 217 has drifted) — `const auto cli =
  locateCli(&localError)`: a directory made availability true while `separate()` could
  not run it. Same discovery through `src/core/ControlStemSupport.cpp:402`
  (`fetchable()`) and `:420` (`probe()`).
- The intended contract of the value: `separate()` passes `m_cli` to the interpreter
  as the script to run (`python <cli> …`), which only accepts a readable regular file.
  The sibling model check already states that contract:
  `src/core/StemModelStore.cpp:144` — `!info.exists() || !info.isFile()` → "Model file not found".

## Fix

`src/core/ExternalProcessStemSeparator.cpp` (product file; no header change needed —
`locateCli()` keeps its signature):

- `:64-72` — new file-local helper `isReadableFile()`:
  `info.exists() && info.isFile() && info.isReadable()`.
- `:167` — the `LMMS_STEM_CLI` branch now accepts the path only through that helper;
  the error for a rejected path became
  `LMMS_STEM_CLI is not a readable file: <path>` (`:171`), because "does not exist"
  was untrue for a directory. No test or doc asserted the old wording.
- `:185` — the candidate loop uses the same helper, so an unreadable or non-regular
  candidate is skipped and the next location is tried instead of being returned.

Callers and siblings checked:

- `isAvailable()` (`:206`, `locateCli()` at `:217`) and `separate()` (`:242`) consume
  `locateCli()` / `m_cli`; nothing else had to change. `isAvailable()` was already the
  single availability gate used by `ControlStemSupport.cpp:402,420`, `StemSplitController`
  and the tests.
- `ExternalProcessStemSeparator::locatePython()` (`src/core/StemPythonDiscovery.cpp:393`)
  accepts an interpreter only by probing `import onnxruntime`, so a directory cannot
  pass it — no sibling fix needed.
- `StemModelStore::isModelPresent()` already requires `isFile()` (`:144`), so the CLI
  now matches the model leg of availability.
- No new limit reaches another caller: a readable regular file is accepted exactly as
  before, which the new normal-path test asserts.

## Regression test

`tests/src/core/StemSplitPipelineTest.cpp` (the existing test file for this backend,
next to `testAvailabilityHonoursConfiguredModelPath`):

- `:227 testCliPathMustBeAReadableRegularFile()` — the regression. `LMMS_STEM_CLI`
  points at an existing directory: `locateCli()` must return empty with an error naming
  the path, and an instance configured with an interpreter and the stub model must
  report `isAvailable() == false` with the same reason. Fails on the unfixed code.
- `:250 testCliPathAcceptsAReadableRegularFile()` — normal path: the real
  `tools/stem_split_cli.py` is returned unchanged and availability stays true.
- `:264 testCliPathRefusesAMissingFile()` — failure path: a path with no file stays
  refused and the reason names it.
- Helpers `:105 EnvironmentGuard` (restores `LMMS_STEM_CLI` on scope exit, so an early
  `QVERIFY` return cannot leak the directory into another test) and
  `:131 configuredInterpreter()` (never executed; it only skips the blocking
  interpreter discovery, so the test needs no Python probe).
- No `QSKIP`/`QEXPECT_FAIL` added anywhere; nothing new on the audio thread (test-only
  plus a file-system predicate on the discovery path, which already stats files).

Test matrix:

| Path | Test | Expectation |
|---|---|---|
| normal | `testCliPathAcceptsAReadableRegularFile` | real script returned, availability true |
| failure (the bug) | `testCliPathMustBeAReadableRegularFile` | directory refused by `locateCli()` and by `isAvailable()`, error names it |
| exhaustion / missing | `testCliPathRefusesAMissingFile` | empty result plus a reason |
| reconfiguration | `testCliPathAcceptsAReadableRegularFile` runs after the refusing tests (same process, env restored by `EnvironmentGuard`) | a directory in one test does not decide the next |
| audio thread | not applicable — `locateCli()` runs on discovery/worker/GUI paths only, and the change adds `stat()` calls to a function that already stat'ed | no allocation/lock/log added |
| platform | `QFileInfo::exists/isFile/isReadable` are portable Qt 5 and Qt 6 API (no Qt-6-only call, no POSIX assumption) | builds on Qt 5.15 / MSVC |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-70.r1/logs`.
All builds/tests run inside the worktree; ctest from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| build the test (unfixed code, new test) | `cmake --build build -j4 --target StemSplitPipelineTest` | 0 | build-1.log |
| RED regression | `ctest -R StemSplitPipelineTest --output-on-failure` | 8 | test-1.log |
| rebuild after the fix | `cmake --build build -j4 --target zene StemSplitPipelineTest` | 0 | build-2.log |
| GREEN regression | `ctest -R StemSplitPipelineTest --output-on-failure` | 0 | test-2.log |
| GREEN, per-function lines | `ctest -R StemSplitPipelineTest -V` | 0 | test-3.log |
| build the stem family | `cmake --build build -j4 --target StemPythonDiscoveryTest StemPythonDiscoveryServiceTest StemSplitMenuTest StemSplitBackgroundTest StemJobManagerTest StemModelStoreTest` | 0 | build-3.log |
| family run | `ctest -R '^(StemPythonDiscoveryTest\|StemPythonDiscoveryServiceTest\|StemSplitMenuTest\|StemSplitBackgroundTest\|StemJobManagerTest\|StemModelStoreTest\|StemSplitPipelineTest)$' --output-on-failure` | 0 | test-4.log |
| 4b: product patch out | `git diff -- src/core/ExternalProcessStemSeparator.cpp > …/fix.patch` | 0 | fix.patch (44 lines) |
| 4b: revert | `git apply -R …/fix.patch` | 0 | — |
| 4b: rebuild reverted | `cmake --build build -j4 --target zene StemSplitPipelineTest` | 0 | build-4.log |
| 4b: RED again | `ctest -R StemSplitPipelineTest -V` | 8 | test-5.log |
| 4b: restore | `git apply …/fix.patch` | 0 | — |
| 4b: rebuild fixed | `cmake --build build -j4 --target zene StemSplitPipelineTest` | 0 | build-5.log |
| 4b: GREEN again | `ctest -R StemSplitPipelineTest -V` | 0 | test-6.log |
| availability docs gate + control commands | `ctest -R '^(StemAvailabilityDocsGate\|ControlStemCommands)$' --output-on-failure` | 0 | test-7.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (FEATURE_CHECK_LOG_DIR=…/logs/feature-check) | 0 | feature-check-1.log |

Key output lines seen this session:

- test-1.log: `1/1 Test #708: StemSplitPipelineTest ...***Failed 4.13 sec`, EXIT=8,
  failing test `testCliPathMustBeAReadableRegularFile` (assertion quoted above).
- test-3.log: `708: PASS : …testCliPathMustBeAReadableRegularFile()`,
  `…testCliPathAcceptsAReadableRegularFile()`, `…testCliPathRefusesAMissingFile()`,
  `708: Totals: 20 passed, 0 failed, 0 skipped, 0 blacklisted, 4261ms`, EXIT=0.
- test-4.log: 7/7 stem tests Passed (`StemJobManagerTest`, `StemModelStoreTest`,
  `StemSplitPipelineTest`, `StemSplitMenuTest`, `StemSplitBackgroundTest`,
  `StemPythonDiscoveryTest`, `StemPythonDiscoveryServiceTest`), EXIT=0.
- test-5.log: `Totals: 19 passed, 1 failed`, the one failure is the regression test,
  EXIT=8 (proves the test catches the bug).
- test-6.log: `Totals: 20 passed, 0 failed, 0 skipped`, EXIT=0.
- feature-check-1.log: every row PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
  file-length), `RESULT: PASS`, EXIT=0.

## Files committed

- `src/core/ExternalProcessStemSeparator.cpp`
- `tests/src/core/StemSplitPipelineTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p16-70.md`

No registration change: the product file is already in `tests/fork-sources.txt`
(`:2133`) and the test file in `tests/upstream-modifications.txt` (`:2141`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted (`git apply -R …/fix.patch`, EXIT=0) → `ctest -R StemSplitPipelineTest -V`
  EXIT=**8** (test-5.log, 19 passed / 1 failed). Restored (`git apply …/fix.patch`,
  EXIT=0) → same command EXIT=**0** (test-6.log, 20 passed / 0 failed / 0 skipped).
  Before the fix existed at all, the first run of the new test also failed (test-1.log,
  EXIT=8).
- **The test is deterministic.** No wall clock, sleep, thread or race: the only inputs
  are an environment variable the test sets itself (restored by a scope guard), a
  `QTemporaryDir` (a real existing directory), and the committed
  `tests/data/stub-4stem-linear.onnx` fixture. `configuredInterpreter()` keeps
  `isAvailable()` off the interpreter-discovery path (no probe process, no waiting), and
  `locateCli()` is a pure file-system predicate. No injected timestamps are needed
  because nothing in this path reads a clock.
- **The fix is at the cause and complete.** The cause was `QFileInfo::exists()` in
  `locateCli()`; both occurrences (the `LMMS_STEM_CLI` branch, `:157`, and the candidate
  loop, `:175`) now go through one `isReadableFile()` predicate, so the two paths into
  the function stay consistent. Consumers were checked: `isAvailable()` (`:206`),
  `separate()` (`:242`), `ControlStemSupport.cpp:402` and `:420` (reached when the build
  uses the external-process backend; this build compiles the in-process ONNX Runtime one),
  and the tests that construct the backend without an explicit CLI
  (`StemSplitPipelineTest.cpp:177`, `StemSplitMenuTest.cpp:176`). The
  interpreter leg (`locatePython()`) and the model leg (`StemModelStore::isModelPresent()`)
  were checked and need no change; the model leg already required a regular file.
- **No collateral damage.** A readable regular file is accepted exactly as before, and
  the same absolute path is returned (the normal-path test asserts string equality); a
  symlink to a script keeps working, because `QFileInfo::isFile()` resolves it
  (Qt 6 reference, https://doc.qt.io/qt-6/qfileinfo.html#isFile);
  a nonexistent path is still refused with a reason that still contains the path, so
  callers that surface the message keep working (`ControlStemCommands` and
  `StemAvailabilityDocsGate` both pass, test-7.log). No project, save-file or undo
  format is touched: the only product change is a file-system predicate in path
  discovery, no limit or check moved to another caller. Nothing was added to the audio
  thread; `locateCli()` is not reachable from render code.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict is FIXED, with
  the pre-fix code quoted above (`src/core/ExternalProcessStemSeparator.cpp:157` before
  this change) and the reproduction in test-1.log.

## Other findings

- `isAvailable()` (`src/core/ExternalProcessStemSeparator.cpp:206`) re-runs
  `locateCli()` instead of validating the instance's `m_cli`, so an explicitly
  configured `cliPath` (`:156`, `m_cli(cliPath.isEmpty() ? locateCli() : std::move(cliPath))`)
  is still not what availability checks — the same class of bug that cluster new-p8-120
  fixed for the model path. Not fixed here (outside this finding's scope); no product
  caller passes an explicit CLI path today.
- `separate()` (`:242`) only tests `m_cli.isEmpty()`, so a caller that passes a
  directory explicitly (not through the environment or the candidates) still reaches
  Python with it. Same reason: explicit-path callers are the caller's contract, and this
  finding is about path discovery.
