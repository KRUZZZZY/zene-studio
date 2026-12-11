FIXED

# cluster new-p12-110 - A UTF-8 BOM makes Hydrogen XML get misclassified

## Verdict

FIXED. `plugins/HydrogenImport/LocalFileMng.cpp` now skips a leading UTF-8
byte-order mark (BOM) before it decides which XML dialect a Hydrogen file uses
and before it prepends its own declaration, so a BOM document imports instead of
reaching `QDomDocument::setContent` as declaration-then-BOM.

One half of the finding's stated mechanism does not reproduce on this Qt: a BOM
in front of an XML *declaration* was already classified correctly, because
`QString line = file.readLine()` silently dropped the BOM while decoding the
line (measured below). The other half - "the inserted declaration puts the BOM
after the document start, so parsing can fail" - does reproduce, and that is
what the regression test pins. The fix covers both halves explicitly at byte
level, so classification no longer depends on that implicit conversion.

## Code evidence

Before the fix, in `plugins/HydrogenImport/LocalFileMng.cpp`:

- `:199-207` (historical `:172` in the finding) - `checkTinyXMLCompatMode()`
  read one line and returned "QtXml" only when the bytes began with `<?xml`,
  i.e. at byte zero. A UTF-8 BOM occupies bytes 0-2, so a BOM file was never
  recognised from its declaration.
- `:231-238` - `openXmlDocument()` prepends
  `<?xml version='1.0' encoding='UTF-8' ?>\n` to the file's lines in TinyXML
  mode and parses the result, so a BOM that stayed at byte zero of the input
  ended up after the document start, which is invalid XML.
- `plugins/HydrogenImport/HydrogenImport.cpp:152` is the only caller of
  `openXmlDocument()`. A null document makes `elementsByTagName("song")` empty,
  so `HydrogenImport::readSong()` prints "Error reading song: song node not
  found" and fails the import. No other file in the tree defines or uses
  `LocalFileMng` (checked with `find_files LocalFileMng`: only the plugin's
  `.cpp`/`.h` and the test).

After the fix:

- `:13-34` - file-local helpers `hasUtf8Bom()` and `skipUtf8Bom()`; both are
  CCN 1-2 and live in an anonymous namespace, so no public API changed.
- `:204-207` - `checkTinyXMLCompatMode()` skips the BOM, then classifies on the
  raw `QByteArray` (`const QByteArray line`) instead of a `QString` decode.
- `:231-233` - `openXmlDocument()` skips the BOM before it builds the TinyXML
  buffer that starts with a declaration.

`LocalFileMng.h` is untouched.

## Reproduction: measured, not assumed

Qt's implicit `QString(QByteArray)` conversion drops a leading UTF-8 BOM, so the
declared case was already fine. A scratch probe compiled against Qt 6.12.0
(`g++ probe.cpp $(pkg-config --cflags --libs Qt6Core)`, scratch deleted), reading
first lines through `QFile::readLine()`:

```
bom-decl:    raw_size=42 raw_bom=1 str_size=39 str_first=U+003C str_starts_xml=1
plain-decl:  raw_size=39 raw_bom=0 str_size=39 str_first=U+003C str_starts_xml=1
bom-nodecl:  raw_size=11 raw_bom=1 str_size=8  str_first=U+003C str_starts_xml=0
```

A declared BOM document therefore already classified as QtXml. A BOM document
*without* a declaration is correctly TinyXML by the historical rule, but then
its BOM survived into the prepended buffer and the parse failed - the failure
the RED run shows below (`parsedRootTag` returned empty).

## Test matrix

| Path | Input | Expected | Covered by |
| --- | --- | --- | --- |
| Normal, QtXml | declaration at byte 0 | compat=false, parses | `declarationWithoutBomIsReadAsQtXml` |
| Failure (bug) | BOM + declaration | compat=false, parses | `bomPrefixedDeclarationIsReadAsQtXml` |
| Failure (bug, reproduced) | BOM + no declaration | compat=true, parses after the BOM is skipped | `bomPrefixedTinyXmlDocumentIsConvertedAndParsed` |
| Normal, TinyXML | no declaration, no BOM | compat=true, parses unchanged | `undeclaredTinyXmlDocumentUsesCompatMode` |
| Exhaustion / reconfiguration | n/a | the reader holds no pool, cache, timer or thread state; each call opens the file anew | - |
| Audio thread | n/a | importer code runs on the control thread; no per-period function, allocation, lock, log or signal added | - |
| Platforms | n/a | `QByteArrayLiteral`, `QIODevice::peek/seek` exist in Qt 5.15 and Qt 6; no Qt-6-only API, no `QString::midRef` | - |

## Regression test

`tests/src/plugins/HydrogenImportLocalFileMngTest.cpp` (existing file for this
area, already registered in `tests/fork-sources.txt` and `tests/CMakeLists.txt`);
four new slots plus the helpers `utf8Bom()`, `qtXmlSong()`, `tinyXmlSong()`,
`writeSong()` and `parsedRootTag()`. The failing slot is
`bomPrefixedTinyXmlDocumentIsConvertedAndParsed`; the declaration slots are
guards for the behaviour that must not change. The test writes deterministic
bytes into a `QTemporaryDir`, injects no time and waits on nothing.

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-110.r1/logs`.

| # | Command | Exit |
| --- | --- | --- |
| 1 | `cmake --build build --target HydrogenImportLocalFileMngTest -j4` (new test, unfixed product) | 0 (`build-1.log`) |
| 2 | `ctest -R HydrogenImportLocalFileMngTest --output-on-failure` (from `build/tests`) | 8 (`test-1.log`, RED) |
| 3 | `cmake --build build --target HydrogenImportLocalFileMngTest -j4` (fix applied) | 0 (`build-2.log`) |
| 4 | `ctest -R HydrogenImportLocalFileMngTest --output-on-failure` | 0 (`test-2.log`, GREEN) |
| 5 | `cmake --build build --target zene hydrogenimport HydrogenImportTest -j4` | 0 (`build-3.log`) |
| 6 | `ctest -R HydrogenImport --output-on-failure` (2 tests) | 0 (`test-3.log`) |
| 7 | `git diff -- plugins/HydrogenImport/LocalFileMng.cpp > .../fix.patch` | 0 |
| 8 | `git apply -R .../fix.patch` | 0 |
| 9 | `cmake --build build --target HydrogenImportLocalFileMngTest -j4` | 0 (`build-4.log`) |
| 10 | `ctest -R HydrogenImportLocalFileMngTest --output-on-failure` (fix reverted) | 8 (`test-4-red-without-fix.log`) |
| 11 | `git apply .../fix.patch` | 0 |
| 12 | `cmake --build build --target HydrogenImportLocalFileMngTest -j4` | 0 (`build-5.log`) |
| 13 | `ctest -R HydrogenImport --output-on-failure` (fix restored, 2 tests) | 0 (`test-5-green-with-fix.log`) |
| 14 | `python3 .../qwen/feature_check.py <worktree>` | 0 (`gate-1.log`, `RESULT: PASS`) |

RED output, step 10:

```
FAIL!  : HydrogenImportLocalFileMngTest::bomPrefixedTinyXmlDocumentIsConvertedAndParsed() Compared values are not the same
   Actual   (parsedRootTag(path))   : ""
   Expected (QStringLiteral("song")): "song"
   Loc: [../../tests/src/plugins/HydrogenImportLocalFileMngTest.cpp(95)]
Totals: 7 passed, 1 failed, 0 skipped, 0 blacklisted, 217ms
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it.** Yes: step 10 (fix reverted with `git apply -R`, rebuild, ctest) exited
  8 with the failure above; step 13 (fix re-applied with `git apply`, rebuild,
  both Hydrogen tests) exited 0.
- **The test is deterministic.** It writes fixed byte strings to a
  `QTemporaryDir` and reads them back synchronously; no clock, sleep, thread or
  process ordering. The only child process in the file is the pre-existing
  `--probe-truncated-escape` hang probe, which the new slots do not use.
- **The fix is at the cause and complete; callers and siblings are
  consistent.** The cause is the BOM staying at byte zero in two places, and
  both are fixed (`:204`, `:233`). The only caller is
  `HydrogenImport.cpp:152`; there is no second copy of `LocalFileMng` and no
  other `<?xml` check in the plugin. The declaration-at-byte-zero rule is
  unchanged for BOM-less files, and the byte-level check gives the same answers
  as the old `QString` decode for every BOM-less input.
- **No collateral damage.** BOM-less files take exactly the old path: `peek(3)`
  finds no BOM, `seek` is not called, classification and buffer are unchanged.
  Files shorter than three bytes are unaffected. Nothing outside the BOM case
  changed, no limit was added, and save/load of `.h2song` documents is untouched
  (this is import-only code).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable; the verdict is
  FIXED and the RED run is the evidence that the defect existed.
- **Undo, commands, realtime.** No command file, control registry, undo record
  or audio-path function is touched; the diff is one importer `.cpp`.
- **Portability.** `QByteArrayLiteral` and `QIODevice::peek/seek` are Qt 5.15
  and Qt 6 APIs; no Qt-6-only call, no `std::filesystem`, no Windows names.

## Other findings

- `checkTinyXMLCompatMode` still cannot recognise a UTF-16 BOM; such a file was
  misclassified before this change and still is. Out of scope here (the finding
  is about UTF-8) and unchanged.
- The `_WARNINGLOG` comments in `checkTinyXMLCompatMode` remain dead code, as
  before; not touched.
