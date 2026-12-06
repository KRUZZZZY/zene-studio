FIXED

# Cluster 5542 — CLAP init receives a non-UTF-8 path on some Windows locales

## Verdict: REAL, fixed at the cause

`plugins/ClapEffect/ClapLoader.cpp` `load()` built the string it hands to
`clap_entry.init()` with `QFile::encodeName(modulePath)` (historically line 233,
now line 269 before the fix). `QFile::encodeName()` is the platform's **local**
8-bit encoding. On POSIX that is UTF-8, so nothing shows here; on a Windows
ANSI code page it is *not* UTF-8, so a module path with characters outside the
code page reached the plug-in mangled. The module itself opened correctly, by
wide path (`LoadLibraryW(path.utf16())`, `ClapLoader.cpp:77`), so the load
succeeded and only the plug-in-visible string was corrupt — exactly the finding.

The contract is written in the same header: `ClapLoader.h:57-60` says "the
Windows half opens the module through the wide path (LoadLibraryW), so an
install directory with non-ASCII characters works, while the UTF-8 path is still
what clap_entry.init() receives, as the CLAP spec requires", and the member is
documented at `ClapLoader.h:171` as "The UTF-8 path handed to clap_entry.init()".
The member was named `pathUtf8` and was not UTF-8. The tree's other CLAP host
does the same thing the right way: the vendored Carla calls
`entry->init(pluginPath.toRawUTF8())`
(`plugins/CarlaBase/carla/source/backend/plugin/CarlaPluginCLAP.cpp:3081`), a
UTF-8 conversion.

## The fix

`plugins/ClapEffect/ClapLoader.cpp:264-269` — one line plus the comment that
records why it must not go back:

```cpp
	// UTF-8, NOT QFile::encodeName(): the latter is the platform's local 8-bit
	// encoding, which on a Windows code page is not UTF-8, so a module path outside
	// the code page reached the plug-in mangled while LoadLibraryW() opened the file
	// correctly. clap_entry.init() takes a UTF-8 path on every platform.
	library.pathUtf8 = modulePath.toUtf8();
```

The native encoding stays where it belongs and was not touched: the OS loader is
the only consumer of it (`ClapLoader.cpp:77` `LoadLibraryW(path.utf16())` on
Windows, `ClapLoader.cpp:109` `dlopen(QFile::encodeName(path)...)` on POSIX).
Every other `QFile::encodeName()` in the tree feeds an OS file API (`sf_open`,
`::stat`, `::rename`, ...), not a plug-in.

## The regression test

* `tests/src/plugins/ClapLoaderErrorTest.cpp:560` `testEntryInitReceivesTheUtf8Path`
  — a plain path and a `café-日本.clap` path, each a real copy of the fixture
  module, loaded through `loader::load()`; the plug-in's own record of the bytes
  `init()` received must equal `modulePath.toUtf8()`, and so must
  `library.pathUtf8`.
* `tests/src/plugins/ClapLoaderErrorTest.cpp:587`
  `testEntryInitEncodingIsNotTheLocalEncoding` — the case that fails on a Linux
  host. It first asserts that this host's local encoding and UTF-8 **disagree**
  about the chosen name (so the test cannot go vacuous), then asserts the bytes
  the plug-in received are the UTF-8 ones. An unpaired surrogate is the one input
  on which Qt 6's local encoder and `toUtf8()` differ on a UTF-8 host: the local
  encoder substitutes U+FFFD, `toUtf8()` drops it — the same split a Windows ANSI
  code page produces with `?` for any character it cannot represent.
* `tests/data/clap-test-plugin/clap-test-gain.c:949,967` — the fixture now keeps
  the bytes `clap_entry.init()` was handed and exports
  `clap_test_entry_path()`, so the assertion is on what the *plug-in* received,
  not on what the host meant to send.

Measured on this box (Qt 6.12.0): `QFile::encodeName()` equals `QString::toUtf8()`
for `é` and for an astral character under `LC_ALL=C`, `C.UTF-8` and the inherited
locale; they differ only for an unpaired surrogate (`toUtf8()` → `41 42`,
`encodeName()` → `41 EF BF BD 42`). That is why the second test uses that input:
a purely byte-equal "café" case alone would pass with the defect in place on a
UTF-8 host and would prove nothing in the RED step.

## Commands and exit codes (all from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/5542.r1/logs`.

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target zene ClapLoaderErrorTest -j4` (baseline, before any edit) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` (baseline, before the new test) | 0 | `test-1-baseline.log` |
| 3 | `cmake --build build --target ClapLoaderErrorTest -j4` (test added, product unfixed) | 0 | `build-2-red.log` |
| 4 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` (RED) | 8 | `test-2-red.log` |
| 5 | `cmake --build build --target zene ClapLoaderErrorTest ClapHostTest ClapBusMapTest ClapEffectIntegrationTest -j4` (fix applied) | 0 | `build-3-green.log` |
| 6 | `cd build/tests && ctest -R 'Clap' --output-on-failure` | 8 | `test-3-green.log` |
| 7 | `git diff -- plugins/ClapEffect/ClapLoader.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 8 | `git apply -R .../logs/fix.patch` (product change reverted, test kept) | 0 | — |
| 9 | `cmake --build build --target ClapLoaderErrorTest -j4` | 0 | `build-4b-red.log` |
| 10 | `cd build/tests && ctest -R '^ClapLoaderErrorTest$' --output-on-failure` (RED again, 4b) | 8 | `test-4b-red.log` |
| 11 | `git apply .../logs/fix.patch` (fix restored) | 0 | — |
| 12 | `cmake --build build --target zene ClapLoaderErrorTest ClapNoteQueueTest -j4` | 0 | `build-6-green.log` |
| 13 | `cd build/tests && ctest -R '^(ClapBusMapTest\|ClapNoteQueueTest\|ClapHostTest\|ClapLoaderErrorTest\|ClapEffectIntegrationTest)$' --output-on-failure` | 0 | `test-5-green-family.log` |
| 14 | `./ClapLoaderErrorTest testEntryInitReceivesTheUtf8Path testEntryInitEncodingIsNotTheLocalEncoding` | 0 | `test-6-green-direct.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

Two runs need their result stated precisely rather than only by exit code:

* **Run 4 and run 10 are the RED proof.** The failure is the new test, and only
  the new test:
  `FAIL! : ...::testEntryInitEncodingIsNotTheLocalEncoding() Compared values are
  not the same` / `Actual (QByteArray{recorder()})` ends
  `.../A\xEF\xBF\xBD"B.clap"` / `Expected (modulePath.toUtf8())` ends
  `.../AB.clap`; `Totals: 18 passed, 1 failed, 0 skipped`. Run 10 is the same
  assertion after the product hunks were reversed with `git apply -R` (EXIT 0)
  and the target rebuilt (EXIT 0).
* **Run 6 is not the family proof.** Its exit 8 comes from five ctests whose
  registered command is empty in this build tree (`ctest -N -R Clap -V` shows
  `Test command:  "state"`, `"events"`, `"activation"`, and an empty command for
  `ClapInstrumentViewTest`), so ctest reports them `***Not Run`; the four Clap
  binaries that exist passed, including `ClapLoaderErrorTest`. Run 13 is the
  family proof over the five ctests that have executables: `100% tests passed out
  of 5`.
* `build-5-green.log` records a mistake of mine, not a product failure: EXIT 2,
  `make: *** No rule to make target 'ClapTestInstrumentStateTest'` (those ctest
  names have no target in this tree). Run 12 supersedes it.

Green detail (`test-6-green-direct.log`):

```
PASS   : lmms::clap::ClapLoaderErrorTest::testEntryInitReceivesTheUtf8Path()
PASS   : lmms::clap::ClapLoaderErrorTest::testEntryInitEncodingIsNotTheLocalEncoding()
Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 10ms
```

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

1. **The regression test FAILS with the product change reverted and PASSES with
   it (exit codes).** Reverted: `git diff -- plugins/ClapEffect/ClapLoader.cpp >
   fix.patch` EXIT 0, `git apply -R fix.patch` EXIT 0, rebuild EXIT 0, ctest
   **EXIT 8** (`test-4b-red.log`). Restored: `git apply fix.patch` EXIT 0,
   rebuild EXIT 0, ctest **EXIT 0** (`test-5-green-family.log`, and the direct run
   `test-6-green-direct.log` EXIT 0). The first RED (run 4, `test-2-red.log`,
   EXIT 8) was taken before the fix existed at all, so the test was never written
   against the fixed behaviour.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** It has
   no timers and no threads. Its inputs are fixed: a `QTemporaryDir` (Qt's own
   unique directory), three literal file names, a copy of the fixture module, and
   the fixture's recorded `init()` bytes. The only environmental value it reads is
   `QFile::encodeName()`, and it asserts the property it needs (`encodeName(name)
   != name.toUtf8()`), so a host where the two encoders coincide fails loudly
   instead of passing vacuously. No `QSKIP`, no `QEXPECT_FAIL`, no conditional
   compilation — 0 skipped in every run above.
3. **The fix is at the cause and complete: every caller and sibling checked.**
   `clap_entry.init()` has exactly one product call site
   (`ClapLoader.cpp:302`), fed by the one assignment that was wrong; the module's
   other two path consumers are the OS loader, and both keep the native encoding
   (`ClapLoader.cpp:77`, `:109`). `Library::pathUtf8` has no other writer
   (`reset()` clears it). There is no Windows-specific branch around the string:
   both platforms now pass the same UTF-8 bytes. The same pattern elsewhere in
   the tree was checked and is correct: the vendored Carla CLAP host passes
   `toRawUTF8()`. No header change, so no dependent target needed rebuilding
   beyond the four Clap targets and `zene`.
4. **No collateral damage.** The change is the encoding of one string, on the
   success path of `load()`. It adds no limit and rejects no caller: a path that
   loaded before still loads (the OS loader is unchanged), and every saved project
   is untouched — a saved CLAP module path is a project value read the same way.
   The fixtures' new export is additive; `ClapHostTest`,
   `ClapBusMapTest`, `ClapNoteQueueTest`, `ClapEffectIntegrationTest` and the
   other 15 cases of `ClapLoaderErrorTest` all still pass (run 13 and the
   `Totals` line in run 14).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is
   FIXED, and the pre-fix code is cited above (`ClapLoader.cpp:269` before the
   change, `QFile::encodeName(modulePath)`), with the RED run showing the wrong
   bytes arriving in the plug-in.

## Other findings (not fixed here)

* `docs/bunny-fixes-2026-10-05/plugins/batch-04.md` recorded this finding as
  SKIPPED-SCOPE with "no deterministic headless RED is possible on this Linux
  build". That is not accurate: the plug-in-side witness plus the surrogate case
  gives a runtime RED on Linux (runs 4 and 10 above). The historical report was
  left as it is.
* Five ctests in this build tree have no executable registered
  (`ClapNoteQueueTest` was unbuilt at first, and
  `ClapTestInstrumentStateTest`, `ClapTestInstrumentEventCountTest`,
  `ClapTestInstrumentActivationCountersTest`, `ClapInstrumentViewTest` have an
  empty command). That is a configuration gap in the tree, unrelated to this
  fix; `ctest -R 'Clap'` therefore reports `Not Run` for them.
