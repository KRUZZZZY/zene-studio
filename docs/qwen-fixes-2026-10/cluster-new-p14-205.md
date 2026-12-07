FIXED

# Cluster new-p14-205: non-ASCII model paths may fail on Windows

## Finding

`plugins/NeuralAmp/NeuralAmpEffect.cpp` (historical line 186, now 206-213) converted the
`QString` model path with `toStdString()` and passed the resulting narrow string to
`nam::NamModel::loadFromFile`, which opened it with `std::ifstream(path, ...)`. On Windows a
narrow open reads the bytes through the active ANSI code page, while `QString::toStdString()`
produces UTF-8 (Qt docs, `qstring.html#toStdString`: "The Unicode data is converted into 8-bit
characters using the toUtf8() function"). A model stored under a path containing characters
that code page cannot represent (or that it maps differently) is therefore missed even though
the file exists.

## Decision: REAL

Evidence seen this session, before the fix:

- `plugins/NeuralAmp/NeuralAmpEffect.cpp:206-208` (pre-fix): `const std::string nativePath =
  path.toStdString();` then `nam::NamModel::loadFromFile(nativePath, &error)`.
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:116` (pre-fix): `std::ifstream in(path,
  std::ios::binary);` inside the only `loadFromFile(const std::string&)` overload
  (`plugins/NeuralAmp/nam/NamModel.h:89` pre-fix). There was no Unicode-capable entry point.
- Qt documentation read this session: `QString::toStdString()` is UTF-8, and
  `QString::toStdWString()` is UTF-16 where `wchar_t` is 2 bytes (Windows) and UTF-32 where it
  is 4 bytes (POSIX) (`qstring.html#toStdWString`). The repo's own wide-path idiom is the same
  conversion: `std::filesystem::path(x.toStdWString())` at `src/core/DataFile.cpp:160-161`,
  `src/core/BounceInPlace.cpp:306` and `src/core/ProjectRevisions.cpp:72`.

## Fix

The loader now has a Unicode-capable wide entry point, and the effect uses it; the narrow
entry point keeps working for its existing callers with its Windows bytes read as UTF-8.

- `plugins/NeuralAmp/nam/NamModel.h:103`: new overload
  `loadFromFile(const std::wstring& path, std::string* error)` (native wide encoding:
  QString::toStdWString()). `NamModel.h:130`: private
  `loadFromOpenedFile(std::istream&, const std::string& displayPath, std::string*)` - a member,
  because the parse builds the engine's private state.
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:221`: the former `loadFromFile(const std::string&)`
  body is now that shared core, unchanged apart from taking the opened stream and reporting
  errors against `displayPath` (the size-refusal message at line 235).
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:639-663` (wide overload): on Windows it opens
  `std::ifstream(std::filesystem::path(path), ...)` at line 643 - the native wide name, never a
  narrow conversion; on POSIX `encodeWidePath` (line 176) encodes the UTF-32 wide path to the
  UTF-8 bytes POSIX filenames use, rejecting code points above U+10FFFF and surrogates.
- `plugins/NeuralAmp/nam/NamModelLoader.cpp:610-634` (narrow overload): on Windows
  `decodeUtf8Path` (line 123, `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ...)` at
  lines 130/137) turns valid UTF-8 bytes into a wide path opened at line 620. Bytes that are
  not valid UTF-8 at all keep the old narrow open, so an ANSI-encoded argv (the
  `nam_harness` CLI) behaves exactly as before; ASCII is identical on every path.
- `plugins/NeuralAmp/NeuralAmpEffect.cpp:206,213`: `loadOne()` keeps the UTF-8 rendering only
  for the status text (`displayPath`, also used by `describeLoadedModel` at line 228) and
  calls `nam::NamModel::loadFromFile(path.toStdWString(), &error)`. Nothing on the audio
  thread changed: `processImpl()` is untouched, and loading still happens only on the
  existing worker thread.

Every caller and sibling was checked:

- Production: `NeuralAmpEffect::loadOne` is the only product caller of `loadFromFile`; it now
  uses the wide overload. The path reaches it unchanged from `NeuralAmpControls::
  loadSettings/setModelPath` (`plugins/NeuralAmp/NeuralAmpControls.cpp:48,61`) and the file
  dialog (`plugins/NeuralAmp/NeuralAmpControlDialog.cpp:88,108`), both `QString` end to end.
- Tests calling the narrow overload with `toStdString()` (`NamModelPrewarmTest.cpp:58-62`,
  `NeuralAmpModelLoadTest.cpp` dilation cases): on Windows those UTF-8 bytes now decode to
  the wide name instead of being read as ANSI - the same fix, no call-site change needed.
- `plugins/NeuralAmp/tests/nam_harness.cpp` passes its `argv` narrow string: unchanged
  behaviour for ASCII and for ANSI argv (fallback above), UTF-8 argv now also works on
  Windows. The `nam_harness` and `nam_profile` targets still build (build-13, EXIT=0).
- `<filesystem>` appears only inside `#ifdef _WIN32` in the loader `.cpp` (lines 51-60),
  never in `NamModel.h` or the loader test TU: the macOS deployment target below 10.15, where
  libc++ marks `std::filesystem` unavailable, never compiles that branch, and
  `NamModelLoaderPortabilityCheck` passes (test-7, below). `windows.h` is included with
  `WIN32_LEAN_AND_MEAN` and `NOMINMAX` after all standard/Eigen/json headers, so no
  `min`/`max` macro reaches `std::numeric_limits<...>::max()` in the parse core.

## Regression tests

Test matrix: normal path = a valid model under a non-ASCII directory and file name loads;
failure = a missing file under the same non-ASCII directory is refused with
`cannot open file:` naming the non-ASCII path; exhaustion = the existing 16 MiB parse-limit
cases in `NamModelLoaderTest` run unchanged through the shared core (the wide overload reaches
the same core after the open, so no second size code path exists); reconfiguration = not
applicable to a path fix (the sample-rate reconfiguration cases already in
`NeuralAmpModelLoadTest` pass in the family run); audio thread = no process-path change (see
Self-check); platforms = POSIX branch exercised here, Windows branch syntax-checked against
mocked Windows declarations (below) and not executed on this host.

- `tests/src/core/NamModelLoaderTest.cpp:494` `loadsModelFromNonAsciiPaths` (run from the
  existing `validatesSampleRatesAndFileLimits` chain at line 396, so `main` keeps its
  complexity): creates `caf<U+00E9>-<U+97F3>-<U+1F3B5>/m<U+00F3>del.nam` under the fixture
  temp dir, loads it through `loadFromFile(const std::wstring&)` (line 462 helper), and
  requires a missing sibling to be refused with the UTF-8 bytes of U+00E9 in the error. The
  fixture itself is created wide on Windows (`_wmkdir`/`_wfopen_s`) and by UTF-8 bytes on
  POSIX, and is removed again before returning. This test cannot pass without the fix on any
  platform: pre-fix there is no wide overload, so the target does not compile (build-1 and
  build-10, EXIT=2).
- `tests/src/plugins/NeuralAmpModelLoadTest.cpp:377` `aModelUnderANonAsciiPathLoads`: writes
  the same-shaped non-ASCII layout with `QFile`, drives the real effect through
  `setModelPath(QString)`, requires the `loaded unicode ...` status, then a missing
  non-ASCII sibling requires a `load failed` status. On this Linux host it also passed
  pre-fix (test-1, EXIT=0) because POSIX narrow bytes are already UTF-8; on Windows pre-fix
  the narrow open reads those bytes as ANSI and the load fails. It is the end-to-end proof
  that the effect path (dialog/control -> effect -> loader) carries the Unicode name.

Determinism: fixed literal names (explicit `\x`/`\u` escapes, no raw non-ASCII source bytes),
real files in a temp dir, no clocks, sleeps or randomness beyond the load test's existing
`waitFor` status poll. No skip is used anywhere: the Windows branch of the loader test runs
only where `_WIN32` is defined, and on this host the POSIX branch of the same test runs.

## Commands and EXIT codes

All output in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-205.r1/logs/`.
Builds `-j4`; ctest run from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (tests only, no fix) | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest -j4 > build-1-red.log 2>&1` | 2 (`cannot convert const std::wstring to const std::string&` at the two wide call sites) |
| RED effect build (pre-fix) | `cmake --build build --target NeuralAmpModelLoadTest -j4 > build-2-red-effect.log 2>&1` | 0 |
| RED effect test (pre-fix, Linux) | `ctest -R '^NeuralAmpModelLoadTest$' --output-on-failure > test-1-red-effect.log 2>&1` | 0 (expected on POSIX; see above) |
| GREEN build attempt 1 | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest zene neuralamp -j4 > build-3-green.log 2>&1` | 2 (shared core as a free function cannot touch `NamModel` privates; made it the private member at `NamModel.h:130`) |
| GREEN build | same targets `> build-4-green.log 2>&1` | 0 |
| Family test, 3 targets not yet built | `ctest -R '^(NamModelLoaderTest\|NeuralAmpModelLoadTest\|NamModelPrewarmTest\|NamModelMonoOutputTest\|NeuralAmpWavInputTest\|NamModelLoaderPortabilityCheck)$' --output-on-failure > test-2-green.log 2>&1` | 8 (the 3 unbuilt tests "Not Run"; loader, effect and portability passed) |
| Build the rest of the family | `cmake --build build --target NamModelPrewarmTest NamModelMonoOutputTest NeuralAmpWavInputTest -j4 > build-5-family.log 2>&1` | 0 |
| GREEN family test | same ctest regex `> test-3-green-family.log 2>&1` | 0 (6/6 passed) |
| Windows-branch syntax check | `g++ -std=c++20 -Wall -Wextra -fsyntax-only win-branch-check.cpp > win-branch-check.log 2>&1` (helpers copied verbatim, Windows declarations mocked) | 0 |
| Gates, first run | `python3 feature_check.py <worktree> > gates-1.log 2>&1` | 1 (`FAIL complexity NEW: main@515-588@NamModelLoaderTest.cpp (CCN 11)`) |
| Rebuild + retest after CCN fix | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest -j4 > build-9-ccn.log 2>&1`; `ctest -R '^(NamModelLoaderTest\|NeuralAmpModelLoadTest)$' > test-6-ccn.log 2>&1` | 0; 0 |
| Gates, second run | `python3 feature_check.py <worktree> > gates-2.log 2>&1` | 0 (8 PASS lines, `RESULT: PASS`) |
| 4b reverse-apply product patch | `git diff -- <3 product files> > fix.patch && git apply -R fix.patch; echo APPLY_REVERSE_EXIT=$?` | 0 |
| 4b RED rebuild | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest -j4 > build-10-reverted.log 2>&1` | 2 (wide overload gone; a failed build is the contract's RED - see Self-check) |
| 4b restore | `git apply fix.patch; echo APPLY_EXIT=$?` | 0 |
| 4b GREEN rebuild | `cmake --build build --target NamModelLoaderTest NeuralAmpModelLoadTest NamModelPrewarmTest NamModelMonoOutputTest NeuralAmpWavInputTest zene neuralamp -j4 > build-11-restored.log 2>&1` | 0 |
| 4b GREEN family test | same 6-test ctest regex `> test-7-restored-family.log 2>&1` | 0 (6/6 passed) |
| Harness targets (narrow caller) | `cmake --build build --target nam_harness nam_profile -j4 > build-13-harness.log 2>&1` | 0 |

Registration: `tests/upstream-modifications.txt` gains the `plugins/NeuralAmp/nam/NamModel.h`
entry (after the `NamModel.cpp` entry) and the `new-p14-205` reason appended to the existing
`NamModelLoader.cpp` entry, both in the commit. No new source file was added, so no
fork-sources/all-sources entry changes; the file ends with a newline. The gates above ran
with these registrations in the working tree and passed (`no-upstream-regression` PASS).

## Limits of the evidence

The `_WIN32` branches (`MultiByteToWideChar` decode, `WideCharToMultiByte` display rendering,
`std::filesystem::path(wide)` open, and the test fixture's `_wmkdir`/`_wfopen_s`) cannot be
compiled or run on this Linux host - there is no MinGW/MSVC toolchain here (`which
x86_64-w64-mingw32-g++` empty; only `winegcc` is installed, with no Windows Qt). They use only
long-stable Windows APIs with the signatures checked in `win-branch-check.cpp` (EXIT=0), and
the wide-to-`std::filesystem::path` idiom is the one already shipped at
`src/core/DataFile.cpp:160`. The executed proof is: the POSIX wide conversion and both
overloads' shared parse core (every loader case incl. the size limit), the effect's
`QString -> toStdWString() -> loader` wiring, and the full NAM test family. A Windows CI run
of `NamModelLoaderTest` + `NeuralAmpModelLoadTest` is the remaining confirmation for the
Windows branch itself.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverting only the three product files (`git apply -R fix.patch`, EXIT=0) and
  rebuilding `NamModelLoaderTest NeuralAmpModelLoadTest` fails with EXIT=2 (build-10):
  the test's wide-path calls have no overload to bind to. The negative-control contract
  counts a build failure with the product reverted as the test failing (it cannot pass
  without the change); the same failure was seen before the fix existed (build-1, EXIT=2).
  Restoring (`git apply`, EXIT=0), rebuilding (build-11, EXIT=0) and running the 6-test NAM
  family passes (test-7, EXIT=0). Honest caveat: on this Linux host there is no runtime RED
  for the effect slot alone - POSIX narrow bytes are UTF-8, so `aModelUnderANonAsciiPathLoads`
  passed before the fix here (test-1, EXIT=0); its RED is the Windows narrow open. The loader
  test's RED is a compile failure, not a runtime assertion, because the Unicode entry point
  it exercises did not exist.
- **Every acceptance criterion is proven by a test you ran.** (1) Model under a non-ASCII
  path loads on Windows: `NamModelLoaderTest` wide-load case + `NeuralAmpModelLoadTest::
  aModelUnderANonAsciiPathLoads`, both in the passing family run (test-7, EXIT=0); the
  Windows execution itself is unverified on this host (see Limits). (2) Missing non-ASCII
  path is refused with a correct error: loader `rejectsMissingWidePath` and the effect's
  `load failed` status in the same run. (3) No regression for existing paths: the pre-existing
  loader cases (malformed dimensions, sample rates, 16 MiB limit both sides), prewarm, mono
  output, WAV input and rate-mismatch cases all pass in test-7 (EXIT=0), and `zene` +
  `neuralamp` + `nam_harness` build (build-11/build-13, EXIT=0).
- **The test is deterministic.** Fixed escaped-string names and fixed model JSON; real files
  in a temp directory that the test cleans up; no wall-clock, sleep, random or thread race
  (the effect slot polls the already-existing async load status with the file's established
  `waitFor` helper, and the loader slot is synchronous).
- **The fix is at the cause and complete.** The cause is the narrow conversion before the
  open. The wide overload is the loader's single parse entry for Unicode callers and the
  narrow overload's Windows decoding covers the remaining `toStdString()` callers (see
  callers list under Fix); both funnel into the one shared core, so size limits and error
  strings cannot diverge between them. The harness's own WAV output path
  (`plugins/NeuralAmp/tests/nam_harness.cpp:417`, narrow `std::ofstream`) is the same pattern
  for a non-model file and is listed under Other findings, not silently included.
- **No collateral damage.** ASCII paths decode/open identically (UTF-8 is a superset of
  ASCII; the fallback keeps even invalid-UTF-8 narrow strings on the old open). No file
  format, saved-data, setting or limit changed: project files still store the `QString` path
  (`NeuralAmpControls::saveSettings` untouched), and old projects with ASCII or
  previously-working paths load as before. The size limit still applies to every overload
  because it sits in the shared core after the open.
- **Undo / commands / reversibility.** No control command, model setter semantics, or undo
  behaviour changed, and no command was added (the snapshot canary is untouched). The loader
  overloads are plain functions on the worker thread; there is no new undo step to classify.
- **Realtime safety.** Nothing added runs on the audio thread: `loadFromOpenedFile` and both
  overloads run only where `loadFromFile` already ran (effect worker thread, GUI/test callers),
  and `NeuralAmpEffect::processImpl` is byte-for-byte untouched. The new code allocates (wide
  strings, the opened stream) only on that worker path, exactly as the old narrow open did.
- **Old projects / save-load round-trip.** Unchanged data formats (see above); the family run
  includes `NeuralAmpModelLoadTest`'s saved-settings cases
  (`loadingASettingWithoutAModelClearsTheLoadedModel`, rate cases) passing (test-7, EXIT=0).
- **Completeness through the real user path.** Dialog browse/load and project load both feed
  `QString` into `setModelPath` -> `loadOne` -> wide overload; the effect test drives that
  exact entry (`setModelPath`) rather than calling the loader directly, and the loader test
  drives the wide overload directly. Edge cases tried: astral-plane name (U+1F3B5, exercises
  surrogate pairs on Windows / 4-byte UTF-8 on POSIX), CJK (U+97F3), Latin-1-range (U+00E9,
  U+00F3), missing file under a unicode directory, and the pre-existing oversized/at-limit
  files through the shared core.
- **GUI test drives the visible control.** Not a GUI-entry-point change: no widget, menu or
  field was modified (`NeuralAmpControlDialog` untouched), the change is the effect's worker
  path behind it, so the effect-level test through `setModelPath` is the driving entry point
  and no screenshot applies.
- **Qt 5.15 / MSVC / macOS < 10.15 portability.** No Qt-6-only API: `toStdWString()` exists in
  Qt 5.15. No `std::filesystem` outside `_WIN32` (loader includes it only under that guard;
  header and test TU have none - `NamModelLoaderPortabilityCheck` PASS in test-7). No
  windows.h macro name is used (`MultiByteToWideChar`, `WideCharToMultiByte`, `CP_UTF8`,
  `MB_ERR_INVALID_CHARS` are functions/constants, and `NOMINMAX` is defined before the
  include). The Windows-only test-fixture calls (`_wmkdir`, `_wfopen_s`, `_wunlink`,
  `_wrmdir`) are the MSVC/MinGW CRT wide forms. Not compiled here - see Limits.
- **ALREADY-FIXED / FALSE-POSITIVE citation.** Not applicable: verdict is FIXED on a REAL
  defect (see Decision).

## Other findings

- `plugins/NeuralAmp/tests/nam_harness.cpp:417`: `std::ofstream file(path)` for the harness's
  own WAV outputs has the same narrow-path exposure on Windows for non-ASCII output paths.
  It is a dev harness, not the product model load named in the finding, so it was not changed
  here.
