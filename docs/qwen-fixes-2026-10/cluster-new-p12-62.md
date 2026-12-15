FIXED

# cluster new-p12-62: relink deleted CDATA that looks like a DOCTYPE

## Verdict: REAL

`serialiseDocument` (`src/core/ControlProjectAssetsDocument.cpp`, the finding's `ControlProjectAssets.cpp:393` moved here)
saved the document to text and, whenever the text held `<!DOCTYPE` anywhere, split it into lines and dropped every line
whose trimmed start was `<!DOCTYPE`. A CDATA section (or any text node) with a line beginning `<!DOCTYPE` lost that line on
every `project.relink`. The red test below shows it: the relinked file no longer contains the CDATA text.

## Fix

`src/core/ControlProjectAssetsDocument.cpp` (`serialiseDocument`, new helper `copyWithoutDoctype`): if
`document->doctype().name().isEmpty()` the document is saved as before, with no line filter, so a document without a
doctype is written byte for byte as `QDomDocument::save(stream, 2)` writes it. Otherwise a fresh `QDomDocument` receives
`importNode(n, true)` of every top-level child of the original and that is saved. The doctype is not copied
(it is not among the importable children), the xml declaration, comments, processing instructions and the element tree
(CDATA included) are. The identical line filter in `src/core/DataFile.cpp:842-860` is a sibling defect and is left alone,
as instructed (own unit). Inflate, `local:` handling and DataFile.cpp are untouched.
`include/ControlProjectAssets.h:231-236`: the comment now says the doctype is dropped by node, not by line.

Behaviour difference for a file that has a real doctype: the old loop appended `\n` after every split piece, so the
output ended in a blank line after the root; the new output ends after the root's newline as `save` writes it. Whitespace
after the root element only.

## Regression tests (`tests/src/core/ControlProjectArchiveTest.cpp`)

Both drive `project.relink` through `ControlRegistry` on a project file whose `<notes>` holds
`<![CDATA[first\n<!DOCTYPE fake>\nlast]]>`:

- `relinkKeepsCdataThatLooksLikeADoctype` (document without a doctype): the CDATA is intact after relink, the reference moved.
- `relinkDropsTheRealDoctypeButKeepsLookalikeCdata` (document with `<!DOCTYPE zene-project [<!ELEMENT notes ANY>]>`):
  the real doctype and its internal subset are gone, the CDATA is intact, the reference moved.

Neither test uses a helper the fix adds, so with the product change reversed they build and fail on the assertion.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-62.r4/logs/`)

| Step | Command | EXIT |
|---|---|---|
| Build RED | `cmake --build build --target ControlProjectArchiveTest -j4 > build-1-red.log 2>&1` | 0 |
| Test RED | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure > test-1-red.log 2>&1` (from `build/tests`) | 8 (27 passed, 2 failed: both new tests, on the CDATA `QVERIFY`) |
| Build GREEN | `cmake --build build --target zene ControlProjectArchiveTest -j4 > build-2-green.log 2>&1` | 0 |
| Test GREEN | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure > test-2-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target ControlProjectTemplateTest ControlProjectMediaTest LibraryProjectsTest -j4 > build-3-family.log 2>&1` | 0 |
| Family test | `ctest -R 'ControlProjectArchiveTest\|ControlProjectMediaTest\|ControlProjectTemplateTest\|LibraryProjectsTest\|ControlCommandsSnapshot' --output-on-failure > test-4-family.log 2>&1` | 0 (5 of 5 passed) |
| 4b revert | `git diff -- src/core/ControlProjectAssetsDocument.cpp include/ControlProjectAssets.h > fix.patch` then `git apply -R fix.patch` | 0 |
| 4b build reverted | `cmake --build build --target ControlProjectArchiveTest -j4 > build-4-revert.log 2>&1` | 0 |
| 4b test reverted | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure > test-5-revert.log 2>&1` | 8 (same two `FAIL!` lines, 27 passed 2 failed) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build restored | `cmake --build build --target zene ControlProjectArchiveTest -j4 > build-5-restored.log 2>&1` | 0 |
| 4b test restored | `ctest -R '^ControlProjectArchiveTest$' --output-on-failure > test-6-restored.log 2>&1` | 0 |
| Gates | `python3 .../feature_check.py <worktree> > gates-1.log 2>&1` | 0 (all 8 rows PASS) |

Caveat, stated plainly: in the 4b run the reverted build and the reverted ctest were issued in one tool block and so ran
concurrently. The test failed with the same two assertions as the sequential RED run (test-1-red.log), which a binary with
the fix could not do, so the reverted code is what ran; I did not separately prove the link finished first.
The sequentially run RED (test-1-red.log, before any product edit) is the clean red evidence.

Not verified: no Qt 5 build was run here (the code uses `QDomDocument::importNode`, `doctype()`, `appendChild`, which exist
in Qt 5 and 6). TSan is not available locally; the change is in a control-thread file writer, not the audio thread.

## Realtime / commands

Nothing on the audio thread. No control command added (`ControlCommandsSnapshot` passes in the family run).
No `src/gui`, `Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or `AudioEngine*` file touched.

## Self-check

- Verdict with evidence: REAL; the red run (test-1-red.log) fails on the CDATA assertion before any product change.
- Regression test fails without the fix and passes with it: test-1-red.log (EXIT 8) / test-5-revert.log (EXIT 8) versus test-2-green.log / test-6-restored.log (EXIT 0).
- Siblings checked: `DataFile.cpp:842-860` has the same line filter; out of scope by instruction. The only other `<!DOCTYPE` string filter in `src/` is that one.
- Deterministic: the tests write their own project into a `QTemporaryDir`, call `project.relink` once and compare the resulting text; no clock, sleep, thread or random value.
- Collateral: a document without a doctype is saved exactly as `QDomDocument::save` writes it (the line filter is gone, which only matters for the buggy CDATA case); a document with a doctype loses only the doctype node (xml declaration, comments, PIs and elements are copied) and one trailing blank line. `ControlProjectMediaTest`, `ControlProjectTemplateTest`, `LibraryProjectsTest`, `ControlCommandsSnapshot` pass (test-4-family.log). No limit or check was added.
- Not an ALREADY-FIXED / FALSE-POSITIVE verdict: the verdict is REAL (see above).
- No skips added (`QSKIP`, `QEXPECT_FAIL`): none in the two new tests.
- New functions: `copyWithoutDoctype` and `serialiseDocument` (both a handful of branches; the complexity gate lists no new item), two small test helpers and two test cases; the gate reports no new complexity or file-length item.
- No new file, so no `fork-sources.txt` entry was needed; `feature_check.py` passes registration gates.

## Other findings

- `src/core/DataFile.cpp:842-860` drops `<!DOCTYPE` lines by text the same way and would delete CDATA lines of a legacy file on load/save. Needs its own unit.

Delegation: Haiku ran the red build and test, the green build and test, the family build and test, and the 4b revert/restore sequence (four starts); I read the logs and checked the exit codes and FAIL lines myself, and wrote the fix, tests, report and manifest.
