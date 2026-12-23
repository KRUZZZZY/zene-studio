FIXED

# new-p16-324-port: macOS bundle lookup includes `.clap` in the executable name

## Verdict evidence

REAL bug, fixed on the target base `8eb749029` (which already carries the
target's UTF-8 `clap_entry.init()` path change).

- Before the fix, `moduleBinaryPath()` at
  `plugins/ClapEffect/ClapLoader.cpp:66` built its only bundle candidate as
  `Contents/MacOS/<bundle.fileName()>` at line 71. For a bundle directory named
  `Fixture.clap` that candidate is `Contents/MacOS/Fixture.clap`, including the
  `.clap` suffix. A bundle whose executable is named after the bundle stem
  (`Fixture.clap/Contents/MacOS/Fixture`, the canonical macOS CLAP layout)
  therefore found no candidate and returned the bundle directory itself to
  `open()`; `dlopen`/`LoadLibraryW` of a directory fails with
  `LibraryUnavailable`. Reproduced by the RED run below: `HostedPlugin::load`
  failed with "Fixture.clap: cannot read file data: Is a directory".
- The target's existing UTF-8 path change is preserved unchanged:
  `library.pathUtf8 = modulePath.toUtf8()` and its comment remain in
  `load()`, and target claim 12 plus `testEntryInitReceivesTheUtf8Path()` /
  `testEntryPathIsEncodedAsUtf8()` are kept intact.
- This port applies only the `moduleBinaryPath()` hunk, not the original
  branch's test file or any `ClapBundle` refactor.

## Fix

`plugins/ClapEffect/ClapLoader.cpp:66-76` (`moduleBinaryPath`):

1. Non-directory paths pass through unchanged (line 69).
2. Probe `Contents/MacOS/<bundle.fileName()>` first (lines 70-72), preserving
   the pre-existing candidate and its precedence when both executable names
   exist in one bundle.
3. Fall back to `Contents/MacOS/<bundle.completeBaseName()>` only when the
   stem is non-empty and is a file (lines 73-74) -- the canonical macOS layout
   that previously missed.
4. If neither exists, return the original path unchanged (line 75), so a
   bundle directory with no binary still fails with the typed
   `LibraryUnavailable` error from `open()`.

`moduleBinaryPath` has exactly one caller, `open()` in the same file
(`plugins/ClapEffect/ClapLoader.cpp:246`), reached by both the instance path
(`HostedPlugin::load`) and the scan path (`listClasses`). No other product code
constructs a `Contents/MacOS` candidate. No header changed.

## Regression tests

In `tests/src/plugins/ClapLoaderErrorTest.cpp`:

- Claim 13 (lines 63-66) and claim 14 (lines 67-68) added after the target's
  claim 12.
- `testBundleDirectoryPrefersLegacyBinary` (lines 356-373): both names exist
  and are distinguishable (good fixture at `Fixture.clap`, no-symbol broken
  fixture at `Fixture`); loading succeeds only if the legacy suffixed
  candidate keeps priority.
- `testBundleDirectoryLoadsStemBinary` (lines 375-400): only
  `Fixture.clap/Contents/MacOS/Fixture` exists; asserts the bundle loads via
  `HostedPlugin::load` AND via `listClasses`.
- `testBundleDirectoryWithoutBinaryIsLibraryUnavailable` (lines 402-414):
  empty `Contents/MacOS` yields `library-unavailable` and not loaded.
- Existing `testBundleDirectoryLoadsItsContentsBinary` and all target UTF-8
  tests/helpers/includes/slots/definitions remain untouched.

Test matrix:
- normal path: only-suffixed bundle loads (pre-existing test); only-stem
  bundle loads on instance and scan paths.
- priority/reconfiguration: both names present prefers suffixed.
- failure: bundle with no binary is typed `LibraryUnavailable`, not loaded.
- exhaustion/undo/realtime: not applicable; pure load/scan-time path
  resolution, no state, no audio-thread code, no commands or undo touched.
- platform: path code is not `#ifdef __APPLE__`-guarded and is exercised on
  this Linux host; macOS/Windows execution was not run this session.

## Commands and EXIT codes (this session, from the numbered logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-324-port.r3/logs`

Logs written this session:
- `build-1-red.log` / `test-1-red.log`
- `build-2-green.log` / `test-2-green.log`
- `build-3-red.log` / `test-3-red.log`
- `build-4-green.log` / `test-4-green.log`
- `build-5-family.log` / `test-5-family.log`
- `feature-check-before.log` / `feature-check-1.log`

1. RED (tests added, product unfixed):
   `cmake --build build --target ClapLoaderErrorTest -j4 > .../logs/build-1-red.log 2>&1`
   -> BUILD_EXIT=0.
   `(cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure > .../logs/test-1-red.log 2>&1)`
   -> TEST_EXIT=8. Only `testBundleDirectoryLoadsStemBinary` failed:
   `'plugin.load(bundle, ...)' returned FALSE. (Could not load CLAP module
   '.../Fixture.clap': ... cannot read file data: Is a directory)` at
   `tests/src/plugins/ClapLoaderErrorTest.cpp(391)`. The other 20 tests
   passed (including the target UTF-8 tests).
2. GREEN (fix applied):
   `cmake --build build --target ClapLoaderErrorTest -j4 > .../logs/build-2-green.log 2>&1`
   -> BUILD_EXIT=0.
   `(cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure > .../logs/test-2-green.log 2>&1)`
   -> TEST_EXIT=0.
3. 4b proof against product revert:
   `git diff -- plugins/ClapEffect/ClapLoader.cpp > .../logs/fix.patch` -> DIFF_EXIT=0.
   `git apply -R .../logs/fix.patch` -> REVERT_EXIT=0.
   `cmake --build build --target ClapLoaderErrorTest -j4 > .../logs/build-3-red.log 2>&1`
   -> BUILD_RED_EXIT=0.
   `(cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure > .../logs/test-3-red.log 2>&1)`
   -> TEST_RED_EXIT=8. Same `testBundleDirectoryLoadsStemBinary` failure at
   line 391 ("Is a directory").
   `git apply .../logs/fix.patch` -> REAPPLY_EXIT=0.
   `cmake --build build --target ClapLoaderErrorTest -j4 > .../logs/build-4-green.log 2>&1`
   -> BUILD_GREEN_EXIT=0.
   `(cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure > .../logs/test-4-green.log 2>&1)`
   -> TEST_GREEN_EXIT=0.
4. Wider CLAP family:
   `cmake --build build --target ClapLoaderErrorTest ClapBusMapTest ClapEffectIntegrationTest ClapHostTest ClapInstrumentViewTest ClapNoteQueueTest ClapTestInstrumentUnitTest zene -j4 > .../logs/build-5-family.log 2>&1`
   -> BUILD_EXIT=0.
   `(cd build/tests && ctest -R '^(ClapLoaderErrorTest|ClapBusMapTest|ClapEffectIntegrationTest|ClapHostTest|ClapInstrumentViewTest|ClapNoteQueueTest|ClapTestInstrument.*)$' --output-on-failure > .../logs/test-5-family.log 2>&1)`
   -> TEST_EXIT=0 (9/9 passed: ClapBusMapTest, ClapNoteQueueTest,
   ClapHostTest, ClapTestInstrumentStateTest,
   ClapTestInstrumentEventCountTest,
   ClapTestInstrumentActivationCountersTest, ClapLoaderErrorTest,
   ClapEffectIntegrationTest, ClapInstrumentViewTest).
5. Gates:
   `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-324-port > .../logs/feature-check-1.log 2>&1`
   -> EXIT=0; RESULT: PASS; all 8 rows PASS (`fork-sources`,
   `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`,
   `no-tautology`, `doc-figures`, `complexity`, `file-length`).
   Both changed files are already registered: `plugins/ClapEffect/ClapLoader.cpp`
   in `tests/fork-sources.txt:1632`, `tests/src/plugins/ClapLoaderErrorTest.cpp`
   in `tests/upstream-modifications.txt:5584`, so no registration edit was
   required.

## Self-check

- The regression test FAILS with your product change reverted and PASSES
  with it (exit codes).
  Yes: `test-3-red.log` (reverted, `testBundleDirectoryLoadsStemBinary` fails
  at line 391) gave TEST_RED_EXIT=8; `test-4-green.log` (fix re-applied) gave
  TEST_GREEN_EXIT=0. The RED-first run before any product edit
  (`test-1-red.log`) also gave TEST_EXIT=8 on the same test.
- The test is deterministic: no wall-clock timing, sleeps or races.
  Yes: each test builds a fixed tree in a `QTemporaryDir` and drives the real
  loader synchronously through `HostedPlugin::load` / `listClasses`; the
  priority test distinguishes the candidates by file content (good fixture at
  suffixed name, no-symbol broken fixture at stem name). No sleeps, timers,
  threads or wall-clock values.
- The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent.
  Yes: `moduleBinaryPath` has one caller (`open()`), used by instance and scan
  paths; the stem test exercises both. No other product code builds a
  `Contents/MacOS` candidate. Non-directory paths return early unchanged; the
  no-candidate fallback returns the original path unchanged. Both candidate
  checks use `QFileInfo::isFile()` and the stem is guarded by non-empty
  `completeBaseName()`.
- No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately
  exceed it.
  Yes: no limit or new rejection was added. The suffixed candidate keeps
  priority so every previously-loading bundle resolves to the same binary
  (including both-names bundles, proven by the priority test); only
  stem-only bundles change from fail to load. Plain module files are
  unaffected; a no-binary directory still yields typed `LibraryUnavailable`.
  Saved projects store module paths, not resolved binary paths. No header
  changed; all 9 family tests pass and `zene` rebuilt cleanly (`build-5-family.log`,
  TEST_EXIT=0). Nothing new runs on the audio thread: this is load/scan-time
  path resolution only. macOS/Windows execution was not verified in this
  session (Linux host only); the changed code is shared platform-independent
  path logic.
- If your verdict is ALREADY-FIXED or FALSE-POSITIVE: not applicable (FIXED).
- Target port checkpoint: applied only the `moduleBinaryPath()` hunk to the
  target's `ClapLoader.cpp`, preserved the target's existing `toUtf8()` path
  change, kept all target UTF-8 helpers/includes/slots/definitions and claim
  12 in `ClapLoaderErrorTest.cpp`, renumbered bundle claims to 13/14, and
  added the three bundle tests beside the existing bundle test; the test file
  was not replaced wholesale. Verified by `git diff --stat` showing only the
  two files changed and by the still-passing `testEntryInitReceivesTheUtf8Path`
  / `testEntryPathIsEncodedAsUtf8` cases in `test-2-green.log`.

## Other findings

- A bundle whose `CFBundleExecutable` differs from both the stem and the full
  bundle name is still not resolved via Info.plist; it falls back to the
  original path and fails typed. Left unchanged as out of scope.
