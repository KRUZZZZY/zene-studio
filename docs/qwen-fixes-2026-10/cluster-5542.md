FIXED

# Cluster 5542 — CLAP init receives a non-UTF-8 path on some Windows locales

## Verdict: REAL, fixed at the cause (the fix is the round-1 one, unchanged)

`plugins/ClapEffect/ClapLoader.cpp` `load()` built the string it hands to
`clap_entry.init()` with `QFile::encodeName(modulePath)` (historically line 233,
now line 269). `QFile::encodeName()` is the platform's **local** 8-bit encoding:
UTF-8 on POSIX, the ANSI code page on Windows. A module path outside that code
page therefore reached the plug-in mangled, while the module itself opened
correctly by wide path (`LoadLibraryW(path.utf16())`, `ClapLoader.cpp:77`), so the
load succeeded and only the plug-in-visible string was wrong.

The contract is in the same header: `ClapLoader.h:57-60` ("the UTF-8 path is still
what clap_entry.init() receives, as the CLAP spec requires") and
`ClapLoader.h:171` ("The UTF-8 path handed to clap_entry.init()"). The member is
named `pathUtf8` and was not UTF-8. The tree's other CLAP host does it right:
`plugins/CarlaBase/carla/source/backend/plugin/CarlaPluginCLAP.cpp:3081` calls
`entry->init(pluginPath.toRawUTF8())`.

The fix (`plugins/ClapEffect/ClapLoader.cpp:264-269`) is one line plus the comment
that records why it must not go back:

```cpp
	// UTF-8, NOT QFile::encodeName(): the latter is the platform's local 8-bit
	// encoding, which on a Windows code page is not UTF-8, so a module path outside
	// the code page reached the plug-in mangled while LoadLibraryW() opened the file
	// correctly. clap_entry.init() takes a UTF-8 path on every platform.
	library.pathUtf8 = modulePath.toUtf8();
```

The native encoding stays where it belongs and is untouched: `ClapLoader.cpp:77`
(`LoadLibraryW`) and `ClapLoader.cpp:109` (`dlopen(QFile::encodeName(path)...)`).
Every other `QFile::encodeName()` in the tree feeds an OS file API (`sf_open`,
`::stat`, `::rename`, ...), not a plug-in.

## Round 2: the regression test was redesigned, as the review asked

The send-back was right. Round 1's discriminator was an unpaired surrogate
(U+D800) in the module path: on this box (Qt 6.12) the local encoder substitutes
U+FFFD while `toUtf8()` drops the surrogate, so the plug-in byte comparison did
fail with the fix reversed. But the test also asserted, first, that the two
encoders *disagree* on that input; with Qt 5 and a UTF-8 locale both produce the
same bytes, so that assertion failed even with the product fix present. The test
was not portable, and a malformed-UTF-16 path is not a portable oracle: Qt 5 and
Qt 6 encode it differently.

The test no longer uses a malformed path at all. It is now two halves:

* `tests/src/plugins/ClapLoaderErrorTest.cpp:597`
  `testEntryInitReceivesTheUtf8Path` — **the plug-in-visible behaviour**, on
  realistic paths only: `plain-gain.clap`, `café-日本.clap` and
  `groove-🎹.clap` (a character outside the BMP, which no legacy code page can
  represent). Each is a real copy of the CLAP fixture, loaded through
  `loader::load()`, and the assertions are on the bytes the plug-in's `init()`
  actually received (the fixture now records them, see below):
  `received == modulePath.toUtf8()`, `library.pathUtf8 == modulePath.toUtf8()`,
  and `QString::fromUtf8(received) == modulePath` — the CLAP contract in one line,
  and exactly what a local code page breaks. On a Windows ANSI code page this half
  fails with the old code, and it passes on every Qt and every locale.
* `tests/src/plugins/ClapLoaderErrorTest.cpp:630` `testEntryPathIsEncodedAsUtf8`
  — **the portable discriminator**. It reads the loader's own source (from the
  compile definition `CLAP_LOADER_SOURCE_PATH`, `tests/CMakeLists.txt:6364`),
  slices `load()`, and asserts that the `pathUtf8` assignment contains
  `toUtf8()`, that no *code* line in `load()` calls `QFile::encodeName`, and that
  every `QFile::encodeName` code line in the file is the `dlopen` one. On a UTF-8
  host the two encoders coincide for every path that can name a file (measured on
  this box with Qt 6.12 under `LC_ALL=C` and `C.UTF-8`, probe log in the round-1
  log folder), so the *choice* of encoder is the only portable observable — and it
  is asserted where the choice is made. Reading product source in a test is an
  existing pattern here: `tests/CMakeLists.txt:10290` hands `CollabTransportTest`
  `COLLAB_HOST_SOURCE_PATH`, and e.g.
  `tests/src/core/CollabTransportTestParts2.h:170` asserts on that source. The
  guard reads code lines only (`codeLines`, line 172), because a comment that
  NAMES the encoder is documentation, not a call.

`tests/data/clap-test-plugin/clap-test-gain.c:949,967` gives the fixture its part:
it keeps the bytes `clap_entry.init()` was handed and exports
`clap_test_entry_path()`, so the behavioural half asserts what the *plug-in*
received, not the host's intent.

Nothing is skipped: no `QSKIP`, no `QEXPECT_FAIL`, no conditional compilation; the
runs below report `0 skipped`.

## Commands and exit codes

Log folders: this round `/home/kruzzzzy/.config/kads/zene/state/runs/5542.r2/logs`
(round 1: `.../5542.r1/logs`). Worktree: `kads-5542`, branch `bugs/qwen-5542`.

### Round 2 (current proof)

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target ClapLoaderErrorTest -j4` (new test, fix still in tree) | 0 | `build-1-newtest.log` |
| 2 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` | 8 | `test-1-newtest.log` |
| 3 | `cmake --build build --target ClapLoaderErrorTest -j4` (guard fixed to read code lines) | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` | 0 | `test-2-green.log` |
| 5 | `git diff 8e48d6bd35c7c62202d5d0f880e43926500f4e15 -- plugins/ClapEffect/ClapLoader.cpp > .../logs/fix.patch` | 0 | `fix.patch` (17 lines) |
| 6 | `git apply -R .../logs/fix.patch` (product change reversed, test kept) | 0 | — |
| 7 | `cmake --build build --target ClapLoaderErrorTest -j4` | 0 | `build-3-red.log` |
| 8 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` (RED) | 8 | `test-3-red.log` |
| 9 | `git apply .../logs/fix.patch` (fix restored) | 0 | — |
| 10 | `cmake --build build --target zene ClapLoaderErrorTest ClapHostTest ClapBusMapTest ClapNoteQueueTest ClapEffectIntegrationTest -j4` | 0 | `build-4-green-family.log` |
| 11 | `cd build/tests && ctest -R '^(ClapBusMapTest\|ClapNoteQueueTest\|ClapHostTest\|ClapLoaderErrorTest\|ClapEffectIntegrationTest)$' --output-on-failure` | 0 | `test-4-green-family.log` |
| 12 | `./ClapLoaderErrorTest testEntryInitReceivesTheUtf8Path testEntryPathIsEncodedAsUtf8` | 0 | `test-5-green-direct.log` |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

Run 2 is reported, not hidden: the first version of the guard searched the whole
`load()` slice for the word `encodeName` and tripped over the product's own
round-1 comment, which names the encoder:
`FAIL! : ... '!loader.contains(QStringLiteral("encodeName"))' returned FALSE.
(load() feeds clap_entry.init() the platform's local 8-bit encoding again)`. The
guard was fixed to read code lines only (run 3-4), which is the version the rest of
this report covers.

Run 8 is the RED proof for this design, with the product change reversed (run 6)
and the target rebuilt (run 7):

```
FAIL!  : lmms::clap::ClapLoaderErrorTest::testEntryPathIsEncodedAsUtf8()
         'assignment.contains(QStringLiteral("toUtf8()"))' returned FALSE.
         (pathUtf8 = QFile::encodeName(modulePath))
Totals: 18 passed, 1 failed, 0 skipped, 0 blacklisted, 9ms
```

`testEntryInitReceivesTheUtf8Path` passes in run 8 as well — on a UTF-8 host the
old and new encoders agree, which is precisely why the guard half exists; on a
Windows ANSI code page that half is the one that fails with the old code.

Restored (run 9) and rebuilt (run 10): the family is green (run 11:
`100% tests passed out of 5`) and the two cases pass on their own, nothing skipped
(run 12):

```
PASS   : lmms::clap::ClapLoaderErrorTest::testEntryInitReceivesTheUtf8Path()
PASS   : lmms::clap::ClapLoaderErrorTest::testEntryPathIsEncodedAsUtf8()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 5ms
```

### Round 1 (history: the product fix and its first red/green)

| # | command | EXIT | log (5542.r1/logs) |
|---|---------|------|--------------------|
| 1 | `cmake --build build --target ClapLoaderErrorTest -j4` (test added, product unfixed) | 0 | `build-2-red.log` |
| 2 | `ctest -R '^ClapLoaderErrorTest$' --output-on-failure` | 8 | `test-2-red.log` (byte comparison: `.../A\xEF\xBF\xBD"B.clap"` vs `.../AB.clap`) |
| 3 | `git apply -R .../fix.patch`; rebuild; `ctest -R '^ClapLoaderErrorTest$'` | 0 / 0 / 8 | `build-4b-red.log`, `test-4b-red.log` |
| 4 | `git apply .../fix.patch`; rebuild; family `ctest -R '^(ClapBusMapTest\|...)$'` | 0 / 0 / 0 | `build-6-green.log`, `test-5-green-family.log` |
| 5 | `python3 .../feature_check.py <worktree>` | 0 | `gates-1.log` |

## Gates (`gates-1.log`, unpiped EXIT=0)

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it
   (exit codes).** Reverted: run 5 EXIT 0 (patch), run 6 EXIT 0 (reverse-apply),
   run 7 EXIT 0 (rebuild), run 8 **EXIT 8** (`test-3-red.log`, the guard's
   assignment assertion). Restored: run 9 EXIT 0, run 10 EXIT 0, run 11 **EXIT 0**
   (family 5/5), run 12 **EXIT 0** (both cases, 0 skipped). Round 1's byte-level
   RED for the same product change is in `5542.r1/logs/test-2-red.log` (EXIT 8).
2. **The test is deterministic: no wall-clock timing, sleeps or races.** No
   timers, threads or waits. Inputs: a `QTemporaryDir`, three literal file names, a
   copy of the fixture module, and the loader's source text via
   `CLAP_LOADER_SOURCE_PATH`. Nothing depends on the locale, the platform's code
   page or Qt's encoding of malformed UTF-16: the behavioural half uses only
   `toUtf8()`/`fromUtf8()` (identical on Qt 5 and Qt 6 for valid text), and the
   guard reads text. The source is opened with `QIODevice::Text`, so CRLF
   checkouts on Windows read back as LF.
3. **The fix is at the cause and complete: every caller and sibling checked.**
   `clap_entry.init()` has one product call site (`ClapLoader.cpp:302`), fed by the
   one assignment that was wrong; `Library::pathUtf8` has no other writer. The
   module's other two path consumers are the OS loader and both keep the native
   encoding (`ClapLoader.cpp:77`, `:109`). Both platforms pass the same UTF-8
   bytes; the Windows branch is only in the loader, not around the string. The
   same pattern elsewhere is correct: the vendored Carla host passes
   `toRawUTF8()`. The `CollabTransportTest` source-reading pattern was reused for
   the guard rather than inventing a new mechanism.
4. **No collateral damage.** The product change is one string's encoding on
   `load()`'s success path: a path that loaded before still loads (the OS loader
   is unchanged), saved projects are untouched (a stored module path is read the
   same way), and nothing new runs on the audio thread. The fixture's new export
   is additive. `ClapBusMapTest`, `ClapNoteQueueTest`, `ClapHostTest`,
   `ClapEffectIntegrationTest` and the other 15 cases of `ClapLoaderErrorTest`
   still pass (run 11, run 12's `Totals`). Adding `tests/CMakeLists.txt` to the
   change set is one compile definition, recorded in
   `tests/upstream-modifications.txt`.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is
   FIXED, with the pre-fix code cited above (`QFile::encodeName(modulePath)` at
   the assignment) and the reversed-product RED in run 8.

## Other findings (not fixed here)

* Five ctests in this build tree have no executable registered
  (`ClapTestInstrumentStateTest`, `ClapTestInstrumentEventCountTest`,
  `ClapTestInstrumentActivationCountersTest`, `ClapInstrumentViewTest` show an
  empty or argument-only command in `ctest -N -R Clap -V`), so a bare
  `ctest -R 'Clap'` reports them `Not Run`. Configuration gap, unrelated to this
  fix; the family run above lists the five ctests that have executables.
* Round 1's design flaw is recorded above rather than silently dropped: a test
  whose oracle is Qt's handling of malformed UTF-16 is not portable. The
  replacement keeps the behavioural assertions and adds the portable one.
