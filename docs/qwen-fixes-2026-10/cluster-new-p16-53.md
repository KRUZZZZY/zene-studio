FIXED

# cluster new-p16-53: external file references with whitespace were reported as missing

new-p16-53: FIXED

## The defect (REAL)

`internalFileReferences` decides which `<File path="...">` entries `project.xml` says live inside
the container. On the base revision it compared the RAW attribute:

```
src/core/DawProjectRead.cpp:389   const QString external = readdetail::attribute(reader.attributes(), QStringLiteral("external"));
src/core/DawProjectRead.cpp:391   const bool isExternal = external == QLatin1String("true") || external == QLatin1String("1");
```

(`git show HEAD:src/core/DawProjectRead.cpp`, lines 389 and 391.)

`Project.xsd` types `File/@external` as `xs:boolean`, whose `whiteSpace` facet is `collapse`, so
`external=" true "` is the same boolean as `external="true"`. The reader's own boolean rule already
does that: `flagAttribute` (`src/core/DawProjectReadShared.h:155-171`) runs
`collapseXmlWhitespace` (`src/core/DawProjectReadShared.h:99-122`) before comparing. This one path
did not, so a padded `external` read as *not* external: the outside path was taken for a
container-relative one, `reportMissingReferences` (`src/core/DawProjectRead.cpp:459-470`) found no
such entry, and the reply carried `missing_referenced_file|<the external path>` plus a
`referenced_file_count` that counted it. That is exactly the patrol's symptom, and the RED run
below shows it (4 deviations, one of them `missing_referenced_file|https://example.invalid/spaced.wav`).

## The fix

`src/core/DawProjectRead.cpp:391-392` — collapse the attribute with the same helper the reader's
other booleans use, before it is compared:

```cpp
const QString external = collapseXmlWhitespace(
	readdetail::attribute(reader.attributes(), QStringLiteral("external")));
```

Nothing else changes: an absent `external`, `"true"`, `"1"`, `"false"` and `"0"` behave as before,
and a value that is not an XML boolean still reads as internal (that behaviour is untouched, and
changing it would refuse documents the base accepted).

## Step 3: the regression target and its test matrix

| Path | Covered by | Expectation |
| --- | --- | --- |
| normal | `DawProjectDeflateImportTest::everyDeviationIsListedAndTheReadableContentStillImports` (existing), and the new slot's `audio/kept.wav` | unpadded `external="true"` is not internal; internal paths present in the container raise no deviation |
| bug case | new slot `whitespacePaddedExternalFileReferencesAreNotMissing` | `external=" true "`, `external=" 1 "`, `external="\ttrue\n"` are external: not counted, no deviation |
| failure | same slot, `audio/gone.wav` | an internal path the container really lacks is STILL `missing_referenced_file` (so the fix cannot be "report nothing") |
| exhaustion / reconfiguration | not reachable from this change: no limit, buffer, cache or parameter is added or moved; the container bounds are `DawProjectZipLimits` (`src/core/DawProjectZipRead.cpp`) and are untouched | existing bounded-decompression tests still pass (see the family run) |
| audio thread | `internalFileReferences` runs only from `readDawProject` (`src/core/DawProjectRead.cpp:523`), the import/read control path; it is never reached from `AudioEngine::process`, a play handle or a mixer channel | no realtime constraint applies; the collapse allocates one `QString` off the audio thread |
| supported platforms | the change uses `QString`/`QXmlStreamReader` only, both Qt 5 and Qt 6; no Qt-6-only API, no new header, no build-option change | the same source compiles on the Qt 5 / MSVC CI |

Prerequisites confirmed present before editing: the reader (`src/core/DawProjectRead.cpp`), the
whitespace helper (`src/core/DawProjectReadShared.h:99`), the report type with
`referencedFileCount` (`include/DawProjectInterchange.h:474`), the deviation kind
(`include/DawProjectInterchange.h:410`), the reply fields
(`src/core/ControlCommandsDawProject.cpp:111-118`), the test file with its own ZIP builder
(`tests/src/core/DawProjectDeflateImportTest.cpp`) and the target in `tests/CMakeLists.txt:1223`.

## RED (test first, product code unchanged)

```
cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-4-red.log 2>&1; echo EXIT=$?
EXIT=0

cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure > logs/test-4-red.log 2>&1; echo EXIT=$?
EXIT=8
```

`test-4-red.log`: `FAIL! : DawProjectDeflateImportTest::whitespacePaddedExternalFileReferencesAreNotMissing
Compared lists have different sizes. Actual (kinds) size: 4; Expected ... size: 1`, 14 passed,
1 failed.

## GREEN

```
cmake --build build --target zene -j4 > logs/build-5-green-zene.log 2>&1   -> ZENE_EXIT=0   (logs/build-5-green.log)
cmake --build build --target DawProjectDeflateImportTest -j4 >> logs/build-5-green-zene.log 2>&1 -> TEST_EXIT=0

cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure > logs/test-5-green.log 2>&1; echo EXIT=$?
EXIT=0   (1/1 passed)
```

Family (`ctest -R DawProject`). The round-trip binary was absent from this build tree, so it was
built first:

```
cmake --build build --target DawProjectInterchangeRoundTripTest -j4 > logs/build-6-family-roundtrip.log 2>&1; echo EXIT=$?
EXIT=0

cd build/tests && ctest -R DawProject --output-on-failure > logs/test-6-family.log 2>&1; echo EXIT=$?
EXIT=0   (2/2: DawProjectInterchangeRoundTripTest, DawProjectDeflateImportTest)
```

## 4b: the test catches the bug

```
git diff -- src/core/DawProjectRead.cpp > logs/fix.patch                                  DIFF_EXIT=0
git apply -R logs/fix.patch                                                                APPLY_R_EXIT=0
cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-7-reverted.log 2>&1   EXIT=0
cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure > logs/test-7-red-proven.log 2>&1; echo EXIT=$?
EXIT=8   (the new slot fails: 4 deviations, expected 1)
git apply logs/fix.patch                                                                   APPLY_FORWARD_EXIT=0
cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-8-reapplied.log 2>&1  EXIT=0
cd build/tests && ctest -R DawProjectDeflateImportTest --output-on-failure > logs/test-8-green-reapplied.log 2>&1; echo EXIT=$?
EXIT=0   (1/1 passed)
```

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?
EXIT=0
```

| gate | result |
| --- | --- |
| fork-sources | PASS |
| all-sources-reproduce | PASS |
| no-upstream-regression | PASS |
| check-namespace | PASS |
| no-tautology | PASS |
| doc-figures | PASS |
| complexity | PASS (no new item in your files) |
| file-length | PASS (no new item in your files) |
| RESULT | PASS |

Registration needed no new line: `src/core/DawProjectRead.cpp` is already in
`tests/fork-sources.txt:2068`, and `tests/src/core/DawProjectDeflateImportTest.cpp` is already in
`tests/upstream-modifications.txt:5545` (an inherited test file, changed with a reason).

## Files

- `src/core/DawProjectRead.cpp` (the fix, 7 lines around :378-392)
- `tests/src/core/DawProjectDeflateImportTest.cpp` (new slot at :441-473)
- `docs/qwen-fixes-2026-10/cluster-new-p16-53.md`

## Self-check (the ASK items)

- **The regression test fails with the product change reverted and passes with it.**
  `logs/test-7-red-proven.log` EXIT=8 (reverted, only
  `whitespacePaddedExternalFileReferencesAreNotMissing` fails: `Actual (kinds) size: 4`, expected 1);
  `logs/test-8-green-reapplied.log` EXIT=0 (re-applied, 1/1 passed). `logs/test-4-red.log` EXIT=8
  and `logs/test-5-green.log` EXIT=0 repeat it before 4b.
- **The test is deterministic.** No sleeps, no wall clock, no threads. The fixture is a ZIP written
  byte by byte in the test file (`buildZip`/`stored`, CRC computed in the test), all paths come from
  a `QTemporaryDir`, and the assertions read the JSON reply of `dawproject.read` /
  `dawproject.import` (`ControlRegistry::setReady(true)` in `initTestCase`). The seam the bug lives
  behind is the document text itself: the four padded `external` values are literal in
  `tests/src/core/DawProjectDeflateImportTest.cpp:451-454`.
- **The fix is at the cause and complete.** `internalFileReferences` has exactly one caller,
  `readDawProject` at `src/core/DawProjectRead.cpp:523`, and `external` is read nowhere else in the
  reader (`src/core/DawProjectRead.cpp:391-394` is the only site; the writer never emits the
  attribute). The sibling rule is `flagAttribute` (`src/core/DawProjectReadShared.h:155-171`), which
  already collapses through the same helper (`src/core/DawProjectReadShared.h:99`), so the two now
  agree. No header changed, so no other target needed a rebuild beyond the two above (plus the family
  binary, built and run).
- **No collateral damage.** A document with no `external`, or with `"true"`, `"1"`, `"false"`,
  `"0"`, is read exactly as before (`collapseXmlWhitespace` is the identity on a string with no
  leading, trailing or repeated whitespace). No limit or check was added, moved or tightened, so no
  other caller can exceed anything new. Old projects are `.mmp`/`.mmpz`; they never pass through this
  reader, and the existing 2/2 DAWproject family and the unchanged `everyDeviationIsListed...`
  expectations still pass. An `external` value that is not an XML boolean still reads as internal,
  which is the base behaviour, kept on purpose rather than turned into a refusal.
- **Verdict is FIXED, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.** The defect is
  shown in `git show HEAD:src/core/DawProjectRead.cpp` at line 389 (raw attribute) and line 391 (raw
  comparison).

## Completion check (submit_check.py)

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-53 > logs/submit-2.log 2>&1; echo EXIT=$?
EXIT=0
```

| item | result |
| --- | --- |
| commits on the branch | PASS |
| working tree clean | PASS |
| report `docs/qwen-fixes-2026-10/cluster-new-p16-53.md` | PASS |
| tests added or changed | PASS (`tests/src/core/DawProjectDeflateImportTest.cpp`) |
| gates (feature_check.py) | PASS |
| RESULT | PASS - submit |

The first run (`logs/submit-1.log`, EXIT=1) failed on the then-uncommitted work and the missing
report; the run above is after the commit.

## Other findings

- `ctest -R DawProject` reported `DawProjectInterchangeRoundTripTest` as `Not Run` (exit 8) in
  `logs/test-5-family.log` because its binary was not built in this build tree. Building it fixed
  that; it is a build-tree gap, not a code defect. Worth knowing that a bare `ctest -R DawProject`
  on a tree where only `zene` was built fails for that reason.
