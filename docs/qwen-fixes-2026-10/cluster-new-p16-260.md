FIXED

Cluster `new-p16-260` — "Unterminated VST3 `String128` can be read past its buffer"
(`plugins/Vst3Effect/Vst3Host.cpp`, historical line 90).

## Verdict: REAL

The finding names two places; both existed on this branch and both read a plug-in-filled
`String128` with `QString::fromUtf16(ptr)` and no length:

* `plugins/Vst3Effect/Vst3Host.cpp:117-120` (at base `8e48d6bd3`):

  ```cpp
  auto fromString128(const String128 text) -> QString
  {
  	return QString::fromUtf16(reinterpret_cast<const char16_t*>(text)).trimmed();
  }
  ```

  six callers: the bus name (`:227`), the three parameter strings (`:340-342`) and
  `paramDisplayValue()`'s value-to-text string (`:817-821`).
* `plugins/Vst3Effect/Vst3HostReports.cpp:136`: the note-expression title,
  `entry.title = QString::fromUtf16(reinterpret_cast<const char16_t*>(info.title));`.

The buffer is fixed and may be full: `build/vst3sdk/pluginterfaces/vst/vsttypes.h:78-79`
(pinned SDK v3.8.1_build_84) declares `typedef char16 TChar; typedef TChar String128[128];`.
A plug-in that writes 128 units and no terminator is therefore legal, and Qt's documented
contract for the call made is that the pointer *must* be `'\0'`-terminated:

* Qt 6 `QString::fromUtf16(const char16_t *unicode, qsizetype size = -1)`: "If size is -1
  (default), unicode must be `'\0'`-terminated" — https://doc.qt.io/qt-6/qstring.html#fromUtf16
* Qt 5 `QString::fromUtf16(const char16_t *str, int size = -1)`, since 5.3 — same wording —
  https://doc.qt.io/qt-5/qstring.html#fromUtf16-1

So a full, unterminated name makes both call sites scan past the 128 units. The reproduction
is the regression test's `aFullBufferIsBoundedByItsUnits`: with the old body the returned
string is 136 units (the 128 written units plus the 8 non-zero guard units behind them).

## The fix (cause, both call sites)

The two copies of the conversion became one, in `plugins/Vst3Effect/Vst3HostInternals.h`
(commit `396a9e9695` moved it unchanged; the bound is the second commit):

```cpp
inline auto string128ToQString(const String128 text) -> QString
{
	constexpr int String128Units = 128;  // `typedef TChar String128[128]` (pluginterfaces/vst/vsttypes.h)
	int length = 0;
	while (length < String128Units && text[length] != 0) { ++length; }
	return QString::fromUtf16(reinterpret_cast<const char16_t*>(text), length);
}
```

* the scan stops at the 128 units, so nothing past the buffer is read;
* Qt is handed the length found *inside* the buffer, never asked to search for a terminator;
* the helper does not trim: `Vst3Host.cpp`'s `fromString128()` is one line
  (`return string128ToQString(text).trimmed();`) so every parameter/bus title keeps trimming,
  and the note-expression title is still stored exactly as the plug-in wrote it
  (`Vst3HostReports.cpp:136`), which is the behaviour that file had before;
* `Vst3Host.cpp` stays at its grandfathered 661 code lines (`tests/file-length-baseline.tsv`):
  the call was replaced in place, one line each. `Vst3HostInternals.h` is not in that baseline;
* nothing was added to an audio path. The conversion runs at load/enumeration, in
  `paramDisplayValue()` and in `refreshNoteExpressions()` — the latter is documented as the
  GUI thread at `Vst3HostInternals.h:150`. `process()`, `runChunk()` and the MIDI queue never
  touch it (checked by search: the only `String128` readers in the host are the six
  `fromString128()` calls and `Vst3HostReports.cpp:136`).

Siblings checked: the fork's host calls no other plug-in string API (`getUnitInfo`,
`getProgramName`, `IUnitInfo`, program lists: no hits in `plugins/Vst3Effect` or
`plugins/Vst3Instrument`), so these seven sites are the whole family.

## Regression test

`tests/src/plugins/Vst3String128Test.cpp`, target `Vst3String128Test` (`tests/CMakeLists.txt`,
guarded by the existing `if(TARGET lmms_vst3_sdk)` block; it compiles only the test source
because the conversion is inline in the header, so it needs no plug-in bundle and no fixture).
Registered in `tests/all-sources.txt`; both registrations are in
`tests/upstream-modifications.txt`.

Test matrix:

| Path | Input | Assertion |
| --- | --- | --- |
| normal | `"Gain"` + terminator | `terminatedText`: `"Gain"` |
| failure/empty | all 128 units zero | `emptyText`: empty |
| embedded terminator | `"AB\0CD"` | `stopsAtTheFirstTerminator`: `"AB"` |
| exhaustion at the edge | 127 units + terminator in unit 127 | `terminatorInTheLastUnit`: 127 units kept, not truncated |
| exhaustion (the bug) | 128 non-zero units, 8 non-zero guard units behind the buffer | `aFullBufferIsBoundedByItsUnits`: exactly 128 units, nothing from the guard |
| no trim by the helper | `" Gain "` | `textIsNotTrimmed`: `" Gain "` (trim stays the caller's job) |

`reconfiguration` does not apply: the conversion is stateless and re-runs on every load,
parameter enumeration or title refresh. The test is deterministic — fixed compile-time inputs,
no clock, no sleep, no thread, no plug-in.

### RED / GREEN / 4b (every command and its EXIT code, from this session's logs)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-260.r1/logs`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `python3 …/feature_check.py <worktree>` (baseline, no changes) | 0 (`RESULT: PASS`) | `1-feature-baseline.log` |
| 2 | `cmake --build build --target vst3effect vst3instrument -j4` (refactor) | 0 | `2-build-refactor.log` |
| 3 | `cmake --build build --target Vst3HostTest -j4` (host target builds) | 0 | `5-build-hosttest-baseline.log` |
| 4 | `cmake --build build --target zene -j4` | 0 | `6-regen-zene.log` |
| 5 | `cmake --build build --target Vst3BusMapTest -j4` (regenerated the build system so the new target exists) | 0 | `8-regen2-busmap.log` |
| 6 | `cmake --build build --target Vst3String128Test -j4` | 0 | `9-build-red.log` |
| 7 | **RED** `ctest -R Vst3String128Test --output-on-failure` (unbounded body) | **8** | `10-test-red.log` |
| 8 | `cmake --build build --target Vst3String128Test vst3effect vst3instrument Vst3HostTest Vst3BusMapTest -j4` (bounded body) | 0 | `11-build-green.log` |
| 9 | **GREEN** `ctest -R "Vst3String128Test\|Vst3BusMapTest\|Vst3HostTest" --output-on-failure` | **0** | `12-test-green.log` |
| 10 | `./Vst3HostTest` | 0 (`25 passed, 0 skipped`) | `13-test-hosttest-direct.log` |
| 11 | `git diff -- plugins/Vst3Effect/Vst3HostInternals.h > …/fix.patch` | 0 | `14-fixpatch-revert.log` |
| 12 | `git apply -R …/fix.patch` | 0 | `14-fixpatch-revert.log` |
| 13 | `cmake --build build --target Vst3String128Test -j4` (reverted) | 0 | `15-build-red-proof.log` |
| 14 | **4b RED** `ctest -R Vst3String128Test --output-on-failure` | **8** | `16-test-red-proof.log` |
| 15 | `git apply …/fix.patch` | 0 | `17-fixpatch-reapply.log` |
| 16 | `cmake --build build --target Vst3String128Test -j4` (restored) | 0 | `17-fixpatch-reapply.log` (build), `18-build-green-proof.log` |
| 17 | **4b GREEN** `ctest -R Vst3String128Test --output-on-failure` | **0** | `19-test-green-proof.log` |
| 18 | `cmake --build build --target zene vst3effect vst3instrument Vst3ChunkProbeTest Vst3EffectIntegrationTest Vst3EditorTest Vst3InstrumentFixtureProbe Vst3InstrumentTest Vst3InstrumentIntegrationTest -j4` | 0 | `20-build-family.log` |
| 19 | `ctest -R Vst3 --output-on-failure` (the whole family) | 0 (9/9 passed) | `21-test-family.log` |
| 20 | `python3 …/feature_check.py <worktree>` (final) | 0 (`RESULT: PASS`) | `22-feature-check.log` |

The red run's own words (`10-test-red.log`, identical in `16-test-red-proof.log`):

```
FAIL!  : lmms::vst3::Vst3String128Test::aFullBufferIsBoundedByItsUnits() 'text.size() == String128Units' returned FALSE. ()
   Loc: [../../tests/src/plugins/Vst3String128Test.cpp(126)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 0ms
```

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`,
unpiped EXIT=0 (`22-feature-check.log`):

```
feature-check kads-new-p16-260 (base 8e48d6bd3, 8 changed files; logs in …/build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

Re-run after the commit, same eight PASS rows: `23-feature-check-after-commit.log`, EXIT=0.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
new-p16-260`, unpiped EXIT=0 (`24-submit-check.log`):

```
PRE-SUBMIT CHECK for new-p16-260
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-260.md
  PASS  tests added or changed - tests/src/plugins/Vst3String128Test.cpp
  PASS  new test files registered in tests/CMakeLists.txt
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

Its five ASK items are the five bullets in `## Self-check` above.

## Notes on this lane's build tree

`cmake -S . -B build` is refused here ("bunny-guard: configuring is the parent's job",
`4-configure.log`, EXIT=97), and a new target is only visible after the build system
regenerates itself, which `cmake --build` does when a `CMakeLists.txt` is newer than the
generated makefiles. Two invocations before that regeneration therefore failed with
`make: *** No rule to make target 'Vst3String128Test'` (`3-build-red.log`, `7-build-red.log`,
EXIT=2); step 8 above is the run that regenerated (`tests/Makefile` rewritten, `Configuring
done`, then `Built target Vst3BusMapTest`), and every build after it is logged above.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R
  Vst3String128Test` EXIT=8 with the assertion above (`15-build-red-proof.log`,
  `16-test-red-proof.log`). Restored: `git apply fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R
  Vst3String128Test` EXIT=0 (`17-fixpatch-reapply.log`, `19-test-green-proof.log`).
* **The test is deterministic: no wall-clock timing, sleeps or races.** Every input is a
  compile-time constant written into a stack `String128`; the only "seam" is the header's
  inline conversion, which the test calls directly; the guard units behind the buffer are part
  of one struct, so the over-read cannot depend on layout, allocator or scheduling. No plug-in,
  no fixture, no threads, no clock (`tests/src/plugins/Vst3String128Test.cpp`).
* **The fix is at the cause and complete.** One conversion, seven call sites: the six
  `fromString128()` uses in `Vst3Host.cpp` (bus name `:227`, title/short title/units
  `:340-342`, value-to-text `:821`) and the note-expression title in `Vst3HostReports.cpp:136`.
  Search shows no other `String128`, `getUnitInfo`, `getProgramName` or program-list reader in
  `plugins/Vst3Effect` or `plugins/Vst3Instrument`. Trimming behaviour is unchanged per caller
  (parameter titles trimmed, note-expression title verbatim), so nothing outside the bug moves.
* **No collateral damage.** For a terminated string the bounded conversion returns exactly what
  the old one did — proved by the normal, embedded-terminator, empty and 127-unit cases, which
  passed before the fix as well (`10-test-red.log`: 7 passed). No saved data, project format or
  limit is touched: the 128 is the SDK's own buffer width, so no caller can legitimately exceed
  it, and no other caller is reached. The whole `ctest -R Vst3` family (9 tests, including the
  plug-in-bundle integration tests that read real parameter and bus titles) passes
  (`21-test-family.log`), and `Vst3HostTest` reports `25 passed, 0 skipped, 0 failed`.
* **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is FIXED.

## Other findings

* `refreshNoteExpressions()` keeps the note-expression title untrimmed (it did before this
  fix too). Not changed here; it is a product decision, not this bug.
* `QString::fromUtf16` strips a leading BOM; a plug-in title that begins with U+FEFF would lose
  it. Pre-existing, out of scope.
* `Vst3HostTest::initTestCase()` calls `QSKIP` when the fixture bundle is missing
  (`tests/src/plugins/Vst3HostTest.cpp:253-257`), so on hosts without
  `tests/data/vst3-test-effect` that whole host suite reports as skipped. Pre-existing; the new
  `Vst3String128Test` needs no bundle, so the conversion is covered even there.
