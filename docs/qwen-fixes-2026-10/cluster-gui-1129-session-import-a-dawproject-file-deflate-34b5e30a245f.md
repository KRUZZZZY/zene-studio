FIXED

# cluster gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f — "structurally damaged DAWproject XML can be accepted without a refusal"

## Verdict

FIXED (round 2). Round 1 closed this as FALSE-POSITIVE on the strength of the sweep's own fixture;
the send-back was right: the sweep's fixture is *truncated* XML (refused by the XML parser), but a
WELL-FORMED document whose structure element is renamed or misspelt was read as an empty model with
`deviation_count` 0, and the import then replaced the session with what was left and said nothing.
That case is now reported as one `damaged_structure` deviation naming the element and the
`<Track>`/`<Channel>` elements it held, so `dawproject.read`, `dawproject.import` and the dialog the
File menu item shows afterwards all name the loss. What round 1 established still holds and is
re-measured below: the sweep's truncated fixture is refused, and the missing modal in an agent
instance is the documented unattended-run contract.

## The defect, as demonstrated

`parseDocument()` walked `<Project>` and `<Structure>` by NAME and skipped anything else with
`skipElement()` - silently. A document that still parses but whose `<Structure>` is `<Structur>`
therefore imported with no tracks, `deviation_count: 0`, and no word about the tracks it dropped.
Round 1's probe (`logs/probe-damage-1.log` in the r1 folder) showed `ok=True track_count=0
deviation_count=0` for exactly that document; the r2 test written first (below) fails the same way.

## The fix (smallest change at the cause)

1. `src/core/DawProjectRead.cpp:201` — `structureElementName()`: the names whose content this reader
   CARRIES (`Track`, `Channel`).
2. `src/core/DawProjectRead.cpp:210` — `countStructureChildren()`: walks the subtree of an element the
   walk does not know WITHOUT keeping it, counting the carried elements inside it. Iterative, not
   recursive, so a hostile document cannot choose the stack depth.
3. `src/core/DawProjectRead.cpp:239` — `skipUnrecognisedStructure()`: consumes such an element and
   records one `damaged_structure` deviation when it held carried content; an element holding none
   (`<Resources>`, `<Markers>`, `<Video>`, `<Devices>`, ...) stays silent exactly as before.
4. The two structural skip sites now call it: `src/core/DawProjectRead.cpp:333` (a child of
   `<Structure>` that is neither `Track` nor `Channel`) and `:367` (a child of `<Project>` outside the
   set the walk knows).
5. `src/core/DawProjectRead.cpp:595` — `readDawProject()` APPENDS the container's deviations to the
   document's instead of substituting them (`parsed.deviations = local.deviations` dropped the
   reader's own list), so the deviation reaches `dawproject.read`, `dawproject.import` and the GUI
   notice `src/gui/TrackRenderMenu.cpp:199-211`.
6. `include/DawProjectInterchange.h:415` — the new kind `damaged_structure`; `:419` — the bound
   `DawProjectMaxStructureDeviations = 16`, so a mangled or hostile document cannot choose how large
   the reply grows.
7. `docs/DAWPROJECT-INTERCHANGE.md:160` and `:170` — the kind table row and a paragraph stating the
   rule: a recognised-but-unknown structure is reported, an element this module never carries is not.

No control command, no schema field, no undo step and no audio-path code changed; the deviation array
already existed in both replies (`arrayProperty()`), so the ControlCommandsSnapshot canary does not move.

## Evidence

Every path below is
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f.r2/logs/`.

**RED — the test, before the fix** (`test-red-1.log`, `ctest -R '^DawProjectDeflateImportTest$'`, EXIT=8):

```
FAIL!  : DawProjectDeflateImportTest::aStructureUnderAForeignNameIsReportedByTheImport() Compared values are not the same
FAIL!  : DawProjectDeflateImportTest::aStructureUnderAForeignNameIsReportedByTheRead() Compared values are not the same
FAIL!  : DawProjectDeflateImportTest::structureDeviationsAreBounded() 'count > 0' returned FALSE. (no damaged structure was reported at all)
Totals: 15 passed, 3 failed, 0 skipped, 0 blacklisted, 861ms
```

`supportedDocumentsCarryNoStructureDeviation()` passes in that run on purpose: it is the
"no collateral damage" half (the format's own `<Structure>`, the minimal document, `<Resources>`).

**GREEN — the same binary family with the fix** (`build-green-2.log` BUILD_EXIT=0,
`test-green-2.log` EXIT=0):

```
1/2 Test #438: DawProjectInterchangeRoundTripTest ...   Passed    2.04 sec
2/2 Test #439: DawProjectDeflateImportTest ..........   Passed    1.31 sec

100% tests passed out of 2
EXIT=0
```

**Step 4b — the reversal proof** (`reversal-proof-2.log`, the script is `reversal-proof.sh`):

```
== 1. save the product diff        git diff -- include/DawProjectInterchange.h src/core/DawProjectRead.cpp > fix.patch   EXIT=0
== 2. revert it in the working tree  git apply -R fix.patch                                                              EXIT=0
== 3. rebuild the test without the fix                                                                                    EXIT=0
== 4. run the regression test without the fix  ctest -R '^DawProjectDeflateImportTest$'                                  EXIT=8
== 5. restore the fix                git apply fix.patch                                                                  EXIT=0
== 6. rebuild with the fix                                                                                                EXIT=0
== 7. run the regression test with the fix                                                                                EXIT=0
SCRIPT_EXIT=0
```

The three failures in step 4 are the same three named above (`test-revert-1.log`), and step 7 reports
`1/1 Test #439 ... Passed` (`test-restore-1.log`).

**End to end, through the real binary** (`probe-damaged-structure-2.log`, EXIT=0, driven over
`--control-socket` against `build/zene` built from this tree):

```
== import damaged <Structur>
   ok=True track_count=0 deviation_count=1
   deviation kind='damaged_structure' entry='project.xml' detail="the element <Structur> inside the document's <Project> element is not one this reader knows, and it holds 2 element(s) this reader carries (<Track>, <Channel>); what they hold was not imported"
   read ok=True track_count=0 deviation_count=1
== import good <Structure>
   ok=True track_count=1 deviation_count=0
   read ok=True track_count=1 deviation_count=0
== import sweep's truncated fixture
   ok=False track_count=None deviation_count=None
   error={"kind": "invalid_args", "message": "the document could not be parsed: Premature end of document."}
   read ok=False track_count=None deviation_count=None
```

So: the demonstrated well-formed document is now reported (and its reply is what
`dawProjectImportNotice()` turns into the dialog's list); the format's own name imports its track with
nothing reported; and the sweep's truncated fixture is still refused, as round 1 measured.

## Test matrix

| path | case | result |
|---|---|---|
| normal | `oneTrackDocument("Structure")` imported: 1 track, `deviation_count` 0 | `supportedDocumentsCarryNoStructureDeviation` |
| normal (minimal) | `<Project version="1.0"><Application .../></Project>` - what Project.xsd allows | same test: reads, 0 deviations |
| normal (not carried) | `<Resources><Audio><File path="audio/present.wav"/></Audio></Resources>` with the file in the container | same test: 0 deviations, `referenced_file_count` 1, track still read |
| failure | `<Structur>` holding `<Track><Channel/></Track>` through `dawproject.import` | `aStructureUnderAForeignNameIsReportedByTheImport`: 1 deviation `damaged_structure\|project.xml`, detail names `<Structur>` and `Track` |
| failure (read path) | the same document through `dawproject.read` | `aStructureUnderAForeignNameIsReportedByTheRead`: 1 deviation, session untouched |
| exhaustion | 40 unknown elements each holding a `<Channel>` | `structureDeviationsAreBounded`: reported, and `0 < count < 40` (16 kept) |
| audio thread | none: the change is in the XML reader, which never runs on the audio thread, allocates nothing per period and touches no lock | n/a by construction |
| platforms | only `QXmlStreamReader` names and `QLatin1String`/`QString` comparisons the file already uses (Qt 5 `QStringRef` and Qt 6 `QStringView` both compare to `QLatin1String`); no Qt 6-only API, no `windows.h` names, no `std::filesystem` | builds here with Qt 6.12; nothing platform-specific added |

## Self-check

**ASK 1 — "the regression test FAILS with your product change reverted and PASSES with it (exit
codes)".** Above: revert → `ctest` EXIT=8 with the three named failures; restore → EXIT=0.
(`reversal-proof-2.log`, `test-revert-1.log`, `test-restore-1.log`.)

**ASK 2 — "the test is deterministic: no wall-clock timing, sleeps or races".** The tests build
`project.xml` as fixed bytes, hand them to `dawproject.import` / `dawproject.read` through
`ControlRegistry::invoke` and compare reply fields. No sleeps, no timers, no threads, no ordering
dependence: the container builder and CRC are deterministic PRNG-free code in the same file.

**ASK 3 — "the fix is at the cause and complete: every caller and sibling checked".** The cause is
`skipElement()` at the two structural positions; both now report. The other path into the same
function (`readDawProject` → `dawProjectModelFromXml`) was checked and fixed too: it substituted the
container's deviations for the document's (`:595`), which would have erased the new one. The sibling
command `dawproject.read` is covered by its own test, and both replies were driven end to end. Every
other skip site was reviewed and deliberately left silent, because those subtrees legitimately hold
elements this module does not carry (`<Sends>`, `<Devices>`, a nested `<Clips>` for audio) - see
"Other findings".

**ASK 4 — "no collateral damage".** A format-conforming document, the minimal document and a document
carrying `<Resources>` all report 0 deviations and keep their tracks
(`supportedDocumentsCarryNoStructureDeviation`, and `DawProjectInterchangeRoundTripTest` still
passes, including `theSessionRoundTripCarriesWhatItClaims` and
`everyDeviationIsListedAndTheReadableContentStillImports`, which asserts exactly 9 deviations for a
container with its own damage). Nothing else changed: the writer, the session coupling, undo and the
command surface are untouched.

**ASK 5 — "if your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line)".** The verdict is
FIXED, so this ASK does not apply; round 1's FALSE-POSITIVE evidence is superseded by the defect the
send-back demonstrated and this change repairs.

**ASK 6 — "nothing on the audio thread; one honest undo step; no new command".** The diff adds one
pure XML-walk function used by the reader (no allocation on any audio path, no locks, no logging), no
command, no result-schema field and no undo step; the import's undo step is the same captured-action
checkpoint as before.

**Sibling commands.** No command file changed. `dawproject.read` and `dawproject.import` were both
exercised (tests and the end-to-end probe).

**Gates.** `feature_check.py` (`gates-1.log`): every gate PASS, `RESULT: PASS`, EXIT=0.

## Commands and exit codes (all run this session)

| what | command | exit |
|---|---|---|
| build the tests, before the fix | `cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-red-1.log 2>&1` | 0 |
| RED: the test without the fix | `cd build/tests && ctest -R '^DawProjectDeflateImportTest$' --output-on-failure > logs/test-red-1.log 2>&1` | 8 (3 failures) |
| build with the fix | `cmake --build build --target zene DawProjectDeflateImportTest DawProjectInterchangeRoundTripTest -j4 > logs/build-green-2.log 2>&1` | 0 |
| GREEN: the family with the fix | `cd build/tests && ctest -R '^DawProject' --output-on-failure > logs/test-green-2.log 2>&1` | 0 (2/2) |
| 4b revert | `git diff -- include/DawProjectInterchange.h src/core/DawProjectRead.cpp > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b revert | `cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-revert-1.log 2>&1` | 0 |
| 4b revert | `ctest -R '^DawProjectDeflateImportTest$' > logs/test-revert-1.log 2>&1` | 8 |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b restore | `cmake --build build --target DawProjectDeflateImportTest -j4 > logs/build-restore-1.log 2>&1` | 0 |
| 4b restore | `ctest -R '^DawProjectDeflateImportTest$' > logs/test-restore-1.log 2>&1` | 0 |
| end to end | `cd logs && QT_QPA_PLATFORM=offscreen python3 probe-damaged-structure.py > probe-damaged-structure-2.log 2>&1` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 |
| completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f > logs/submit-check-1.log 2>&1` | 0 |

`submit_check.py` (`logs/submit-check-1.log`, sha256
`470a037068b7e4209930890bacda888003599c5e4664d909d671ec0daea40350`):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-gui-1129-session-import-a-dawproject-file-deflate-34b5e30a245f.md
  PASS  tests added or changed - tests/src/core/DawProjectDeflateImportTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

No FAIL item; each ASK item is answered in the Self-check above.

## Other findings (not fixed here)

1. **The same reporting rule is not applied inside `<Track>`, `<Channel>`, `<Lanes>` or `<Clip>`.**
   Those subtrees legitimately hold elements this module does not carry (`<Sends>`, `<Devices>`, a
   nested `<Clips>` for an audio clip), so telling "not carried" from "renamed" there needs its own
   design decision. The `<Project>` and `<Structure>` levels - where a lost `<Track>` cannot have any
   other explanation - are covered.
2. **UX (round 1, unchanged).** In an agent-driven instance (`--control-socket`,
   `src/core/main.cpp:1311-1315`) a refusal and the deviation notice are `qWarning`-logged instead of
   shown (`src/gui/TrackRenderMenu.cpp:63`, `:224`), by the `include/UnattendedRun.h:40-51` contract.
   A sweep that only looks at screenshots cannot see either; a human instance gets both dialogs.
