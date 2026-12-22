FIXED

# Cluster new-p14-205: non-ASCII model paths may fail on Windows

Round 2 reply to the reviewer's `test-proves-nothing` finding: the round-1
regressions could not show red-to-green on Linux (the loader test called the
new wide overload, so the reversed-product build failed to compile; the effect
test passed against the reversed product on Linux). Both tests now build and
run against the reverted product, fail there at runtime, and pass with the fix
restored - see the seam description under Regression tests and the command
table below. The product fix itself is retained and completed in the loader.

## Finding

`plugins/NeuralAmp/NeuralAmpEffect.cpp` (historical line 186) converted the
`QString` model path with `toStdString()` and passed the resulting narrow
string to `nam::NamModel::loadFromFile`, which opened it with
`std::ifstream(path, ...)`. On Windows a narrow open reads the bytes through
the active ANSI code page, while `QString::toStdString()` produces UTF-8.
A model stored under a path containing characters that code page cannot
represent (or that it maps differently) is therefore missed even though the
file exists.

## Decision: REAL

Evidence seen in round 1, before the fix:

- `plugins/NeuralAmp/NeuralAmpEffect.cpp` (pre-fix): `const std::string
  nativePath = path.toStdString();` then
  `nam::NamModel::loadFromFile(nativePath, &error)`.
- `plugins/NeuralAmp/nam/NamModelLoader.cpp` (pre-fix): the only
  `loadFromFile(const std::string&)` overload opened
  `std::ifstream in(path, std::ios::binary);`. There was no Unicode-capable
  entry point.
- `QString::toStdString()` is UTF-8 and `QString::toStdWString()` is UTF-16
  where `wchar_t` is 2 bytes (Windows) and UTF-32 where it is 4 bytes (POSIX).
  The repo's own wide-path idiom is `std::filesystem::path(x.toStdWString())`
  at `src/core/DataFile.cpp:160-161`, `src/core/BounceInPlace.cpp:306` and
  `src/core/ProjectRevisions.cpp:72`.

## Fix

The effect loads through the wide overload; both loader overloads now open
through the native wide path for valid UTF-8/Unicode input on every platform.

- `plugins/NeuralAmp/NeuralAmpEffect.cpp:213`: `loadOne()` keeps the UTF-8
  rendering only for the status text and calls
  `nam::NamModel::loadFromFile(path.toStdWString(), &error)`. Loading still
  happens only on the existing worker thread; `processImpl()` is untouched.
- `plugins/NeuralAmp/nam/NamModel.h:103`: wide overload
  `loadFromFile(const std::wstring&, std::string*)`. `NamModel.h:91-97`: the
  narrow contract is now stated platform-independently (below).
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:790` (Windows wide open:
  `std::ifstream(std::filesystem::path(path), ...)`) and `:805` (POSIX wide
  overload encodes UTF-32 to the UTF-8 bytes POSIX filenames use via
  `encodeWidePath`, rejecting code points above U+10FFFF and surrogates).
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:771` (round 2): the narrow
  overload decodes valid UTF-8 to a wide path and delegates to the wide
  overload on every platform - `MultiByteToWideChar(CP_UTF8,
  MB_ERR_INVALID_CHARS, ...)` (`:153`) on Windows, the strict portable
  decoder `decodeUtf8Path` (`:332`, helpers `decodeSequenceHead`,
  `consumeContinuations`, `isValidCodePoint`, `appendCodePoint`) on POSIX,
  where the decode/encode round-trip is the identity for valid UTF-8.
  Bytes that are not valid UTF-8 at all (e.g. ANSI-encoded harness argv)
  keep the old narrow open (`:775` reports the narrow selection, then the
  unchanged open), so ASCII and ANSI callers behave exactly as before.
  Delegating means the size refusal and error strings stay in the one
  shared core (`loadFromOpenedFile`) for every entry point.
- `<filesystem>` appears only inside `#ifdef _WIN32` in the loader `.cpp`,
  never in `NamModel.h` or the loader test TU: the macOS deployment target
  below 10.15 never compiles that branch, and
  `NamModelLoaderPortabilityCheck` passes (test-8 below).

Every caller and sibling was checked (round 1, unchanged except as noted):

- Production: `NeuralAmpEffect::loadOne` is the only product caller of
  `loadFromFile`; it uses the wide overload. The path reaches it unchanged
  from `NeuralAmpControls::loadSettings/setModelPath` and the file dialog,
  both `QString` end to end.
- Narrow callers with `toStdString()` (tests, `nam_harness` argv): on Windows
  valid UTF-8 now decodes to the wide name instead of being read as ANSI -
  the same fix, no call-site change needed; invalid UTF-8 keeps the old open.
  `nam_harness` and `nam_profile` build (build-8, EXIT=0).

## Regression tests (round 2: red builds and runs, fails, then passes)

Test matrix: normal path = valid model under a non-ASCII directory/file name
loads; failure = missing file under the same name is refused naming the
non-ASCII path; exhaustion = the existing 16 MiB parse-limit cases run
unchanged through the shared core; reconfiguration = not applicable to a path
fix (sample-rate cases in the family run pass); audio thread = no
process-path change; platforms = POSIX branch executed here, Windows branch
reviewed from code (no Windows toolchain on this host).

The seam. On POSIX a narrow UTF-8 open and a wide open name the same file, so
the Windows failure is not observable through the file alone. The loader
therefore reports, in test builds only, which representation each open used:
`plugins/NeuralAmp/nam/NamModelLoader.cpp:75` declares
`lmms::nam::test_seam::onPathSelected` and `:138` reports through it (a no-op
inline when `ZENE_NAM_TEST_SEAM` is undefined, so production code contains no
hook reference). Crucially the variable is *defined by each test executable*
(`tests/src/core/NamModelLoaderTest.cpp:71`,
`tests/src/plugins/NeuralAmpModelLoadTest.cpp:67`), never by product code -
so with the product reverted the tests still compile and link, the hook is
simply never called, and the wide-selection assertions fail. This is the same
define the effect test already used for `s_testBeforeLoad`
(`tests/CMakeLists.txt:3560`); round 2 adds it to `NamModelLoaderTest`
(`tests/CMakeLists.txt` NamModelLoaderTest block).

- `tests/src/plugins/NeuralAmpModelLoadTest.cpp:426`
  `aModelUnderANonAsciiPathLoads` (assertions retained from round 1, plus the
  selection assertions): writes `caf<U+00E9>-<U+97F3>-<U+1F3B5>/m<U+00F3>del.nam`
  with `QFile`, drives the real effect via `setModelPath(QString)`, requires
  the `loaded unicode ...` status, then requires a missing non-ASCII sibling
  to produce a `load failed` status (both retained). New assertions: the
  loader must have selected the wide path for the load (>= 1 wide, 0 narrow)
  and again for the missing attempt (>= 2 wide, 0 narrow). The recorder is
  installed by an RAII guard and counters are atomic (worker thread reports,
  test thread reads after the status it already waits for - no new timing).
- `tests/src/core/NamModelLoaderTest.cpp:530` `loadsModelFromNonAsciiPaths`
  (assertions retained): same-shaped fixture (created wide on Windows via
  `_wmkdir`/`_wfopen_s`, by UTF-8 bytes on POSIX, removed afterwards), the
  model must load and a missing sibling must be refused with `cannot open
  file:` containing the UTF-8 bytes of U+00E9 (both retained). Round 2
  change: the calls go through the pre-existing narrow overload with UTF-8
  bytes (`loadsModelAtUnicodePath` at `:497`) instead of the new wide
  overload, so the test compiles against the old loader; each helper also
  requires the wide selection to have been recorded. The wide overload
  itself is exercised end-to-end by the effect test above, which now covers
  it in this binary family.
- Determinism: fixed literal names (explicit `\x`/`\u` escapes), real files
  in a temp dir cleaned up by the test, no clocks/sleeps/randomness beyond
  the effect test's existing `waitFor` status poll. No skip anywhere.

Proof of red-to-green, same test binaries, final code (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-205.r2/logs/`):

- GREEN: build-6 EXIT=0, test-6 EXIT=0 (both tests pass with the fix).
- RED (product change reversed): `git diff -- <3 product files> > fix.patch`
  EXIT=0, `git apply -R fix.patch` EXIT=0, rebuild build-7 EXIT=0 (it
  builds), run test-7 EXIT=8 - both tests fail, and only on the new
  assertions (`effect did not load the model through a Unicode wide path`;
  `loader did not open the model through a Unicode wide path`). The other
  8 slots of NeuralAmpModelLoadTest still pass in that run.
- GREEN restored: `git apply fix.patch` EXIT=0, build-8 EXIT=0 (both tests +
  family + `zene` + `neuralamp` + `nam_harness` + `nam_profile`), test-8
  EXIT=0 (6/6 family).
- Extra, pre-compaction sequence (same assertions, before the file-length
  compaction below): reversing to the pristine pre-round-1 product
  (`git checkout 8e48d6bd35 -- <3 product files>`) also built (build-4
  EXIT=0) and failed both tests (test-4 EXIT=8), so the regression is red
  against the original product, not only against round 1's.

## Commands and EXIT codes

All output in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-205.r2/logs/`.
Builds `-j4`; ctest run from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| GREEN build (final) | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest -j4 > build-6-green.log 2>&1` | 0 |
| GREEN test (final) | `ctest -R '^(NamModelLoaderTest\|NeuralAmpModelLoadTest)$' --output-on-failure > test-6-green.log 2>&1` | 0 |
| RED reverse product | `git diff -- plugins/NeuralAmp/nam/NamModelLoader.cpp plugins/NeuralAmp/nam/NamModel.h plugins/NeuralAmp/NeuralAmpEffect.cpp > fix.patch; git apply -R fix.patch` | 0; 0 |
| RED rebuild (final) | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest -j4 > build-7-red.log 2>&1` | 0 (builds with product reverted) |
| RED test (final) | `ctest -R '^(NamModelLoaderTest\|NeuralAmpModelLoadTest)$' --output-on-failure > test-7-red.log 2>&1` | 8 (both tests fail on the wide-selection assertions) |
| GREEN restore | `git apply fix.patch` | 0 |
| GREEN family build | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest NamModelPrewarmTest NamModelMonoOutputTest NeuralAmpWavInputTest zene neuralamp nam_harness nam_profile -j4 > build-8-green-family.log 2>&1` | 0 |
| GREEN family test | `ctest -R '^(NamModelLoaderTest\|NeuralAmpModelLoadTest\|NamModelPrewarmTest\|NamModelMonoOutputTest\|NeuralAmpWavInputTest\|NamModelLoaderPortabilityCheck)$' --output-on-failure > test-8-green-family.log 2>&1` | 0 (6/6) |
| Gates, first run | `python3 feature_check.py <worktree> > gates-1.log 2>&1` | 1 (`FAIL file-length NEW: tests/src/core/NamModelLoaderTest.cpp (515)`) - fixed by compacting the new test helpers (assertions unchanged), then RED/GREEN above re-run on the final file |
| Gates, final | `python3 feature_check.py <worktree> > gates-2.log 2>&1` | 0 (8 PASS lines, `RESULT: PASS`) |

Registration: `tests/upstream-modifications.txt` already carries the
`NamModelLoader.cpp`/`NamModel.h` entries from round 1; no new source file
was added in round 2 (the seam variable lives in the two existing test
files), and `tests/CMakeLists.txt` gains only the compile definition above.
The gates ran with these registrations in the tree and passed
(`no-upstream-regression`, `fork-sources`, `all-sources-reproduce` PASS).

## Limits of the evidence

The `_WIN32` branches (`MultiByteToWideChar` decode, `WideCharToMultiByte`
display rendering, `std::filesystem::path(wide)` open, and the test fixture's
`_wmkdir`/`_wfopen_s`) cannot be compiled or run on this Linux host - there is
no MinGW/MSVC toolchain here. They use only long-stable Windows APIs, and the
wide-to-`std::filesystem::path` idiom is the one already shipped at
`src/core/DataFile.cpp:160`. Executed proof here: the portable UTF-8 decoder
and both overloads' shared parse core (every loader case incl. the size
limit), the effect's `QString -> toStdWString() -> loader` wiring, the
recorded wide selections, and the full NAM family. A Windows CI run of
`NamModelLoaderTest` + `NeuralAmpModelLoadTest` remains the confirmation for
the Windows branch itself (there the pre-fix narrow open would also fail the
load assertion directly, not only the selection assertion).

## Self-check

- **Reviewer's `test-proves-nothing` point.** Fixed as follows. (1) The loader
  test no longer calls the new wide overload (`NamModelLoaderTest.cpp:497`
  calls the pre-existing narrow overload), so the reversed-product build
  succeeds (build-7, EXIT=0) instead of exiting 2. (2) Both regressions now
  assert the loader's wide-vs-narrow selection through the test seam defined
  above - the exact decision that is wrong pre-fix on Windows and invisible
  through the file on POSIX - so the effect test no longer passes against the
  reversed product on Linux: test-7 EXIT=8 with the fix reversed, test-6
  EXIT=0 and test-8 EXIT=0 (6/6 family) with it restored. (3) The original
  assertions (model under a non-ASCII path loads; missing non-ASCII path is
  refused with a correctly-named error / `load failed` status) are retained
  verbatim in both tests and pass in the green runs.
- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** `git apply -R fix.patch` EXIT=0; rebuild EXIT=0;
  `ctest -R '^(NamModelLoaderTest|NeuralAmpModelLoadTest)$'` EXIT=8
  (build-7/test-7). Restored: `git apply` EXIT=0; rebuild EXIT=0; same ctest
  EXIT=0 (test-6), family EXIT=0 (test-8). Additionally verified against the
  pristine pre-round-1 product: build EXIT=0, ctest EXIT=8 (build-4/test-4).
- **The test is deterministic.** Fixed escaped-string names and fixed model
  JSON; real files in a temp dir the test cleans up; the seam reports the
  representation chosen for an open that the test already synchronises on
  (loader: synchronous call; effect: the pre-existing `waitFor` on the load
  status, published after the report on the same worker thread, atomic
  counters). No wall-clock timing, sleeps or races were added.
- **The fix is at the cause and complete.** The cause is the narrow
  conversion before the open. The effect now passes the wide path; the
  narrow overload decodes valid UTF-8 to the wide path on every platform
  (covering the remaining `toStdString()`/argv callers) and falls back to
  the old narrow open for invalid UTF-8; both funnel into the one shared
  core, so size limits and error strings cannot diverge. All callers were
  listed under Fix.
- **No collateral damage.** ASCII is identical on every path (UTF-8 decode
  of ASCII is the identity, and the POSIX round-trip is byte-identical for
  all valid UTF-8; invalid UTF-8 keeps the raw narrow open). No file format,
  saved-data, setting or limit changed: project files still store the
  `QString` path, and the 16 MiB limit still applies in the shared core for
  every overload. The family run (prewarm, mono output, WAV input, rate
  cases, portability) passes (test-8, EXIT=0).
- **Undo / commands / reversibility.** No control command, setter semantics
  or undo behaviour changed; no command was added (ControlCommandsSnapshot
  canary untouched). The loader overloads are plain functions on the worker
  thread; the seam report is compiled out of production builds.
- **Realtime safety.** Nothing added runs on the audio thread:
  `reportPathSelection` is a null-check/function call reachable only from
  the load paths that already ran on the worker/GUI thread, and is a no-op
  inline in production builds. `processImpl()` is untouched.
- **Old projects / save-load round-trip.** Unchanged data formats (above);
  the family run includes the saved-settings cases
  (`loadingASettingWithoutAModelClearsTheLoadedModel`, rate cases) passing.
- **Completeness through the real user path.** Dialog browse/load and project
  load both feed `QString` into `setModelPath` -> `loadOne` -> wide overload;
  the effect test drives that exact entry. Edge cases tried: astral-plane
  name (U+1F3B5), CJK (U+97F3), Latin-1-range (U+00E9, U+00F3), missing file
  under a unicode directory, oversized/at-limit files through the shared
  core, and (by construction of the decoder) stray-continuation, overlong,
  surrogate and truncated UTF-8 in the narrow overload (fallback open).
- **GUI test drives the visible control.** Not a GUI-entry-point change: no
  widget, menu or field was modified, so no screenshot applies; the effect
  test through `setModelPath` is the driving entry point.
- **Qt 5.15 / MSVC / macOS < 10.15 portability.** No Qt-6-only API
  (`toStdWString()` exists in Qt 5.15). No `std::filesystem` outside
  `_WIN32` (header and test TUs have none; `NamModelLoaderPortabilityCheck`
  PASS in test-8). The seam variable is a plain namespace-scope function
  pointer defined by the test TU and declared `extern` in the loader TU -
  no weak symbols or ELF-isms - and `ZENE_NAM_TEST_SEAM` is defined only
  for the two test targets, so production and other test targets never
  reference it. The portable decoder uses only <string>/<cstdint>.
  Not compiled for Windows/macOS here - see Limits.
- **ALREADY-FIXED / FALSE-POSITIVE citation.** Not applicable: verdict is
  FIXED on a REAL defect (see Decision).
- **Submit-check ASK items** are answered by the bullets above; the gate
  table is in `gates-2.log` (EXIT=0, `RESULT: PASS`).

## Other findings

- `plugins/NeuralAmp/tests/nam_harness.cpp:417`: `std::ofstream file(path)`
  for the harness's own WAV outputs has the same narrow-path exposure on
  Windows for non-ASCII output paths. It is a dev harness, not the product
  model load named in the finding, so it was not changed here.
