FIXED

Verdict: REAL — `scanSectionRanges` treated the first element anywhere named
like the content element as the project body. In `src/core/DocumentIndex.cpp`
the old `isContentElement(contentDepth, name, contentElementName)` matched any
`name == contentElementName` while outside a content element (`contentDepth < 0`),
with no depth/parent restriction, so a wrapper `<wrapper><song><bigclip/></song></wrapper>`
before the real root-child `<song>` was entered and its direct `<bigclip>`
removed. The header contract (`include/DocumentIndex.h:183-195`, `272-280`) says
sections are direct children of the content element, and the sibling
`openDocument()` in `src/core/ProjectContainerEntries.cpp:108`
(`root->firstChildElement(contentElementName)`) already used the root-child rule.

Fix:
- `src/core/DocumentIndex.cpp`: `isContentElement` now also requires `depth == 1`
  (root is depth 0, its children start at depth 1), so only a direct child of
  the document root is the content element. The scan then only removes direct
  children of that element (`DocumentIndex.cpp:isSkippableSection`).
- `src/core/ProjectContainerEntries.cpp`: the sibling scanner `walkToContentStart`
  used the same "first element of that name at any depth" rule; it now tracks
  depth and only stops at a root child (`depth == 1`), keeping the deriver and
  `scanSectionRanges` in agreement. Its stale comment claiming the any-depth
  rule was updated.

Regression test: `DocumentSectionsTest::aWrapperSongBeforeTheProjectContentIsNotTheContentElement`
(`tests/src/core/DocumentSectionsTest.cpp:320`) builds a `<wrapper><song><bigclip><outer-only/></bigclip></song></wrapper>`
before the real `<song><bigclip><clip id="1"/></bigclip><keep/></song>`,
skips `bigclip`, and asserts exactly one range is found, `<outer-only/>`
survives, the wrapper's song keeps its `bigclip`, and the real song loses its
`bigclip` but keeps `<keep/>`.

Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-101.r1/logs/`):
- RED, test first: `cmake --build build --target DocumentSectionsTest -j4` EXIT=0 (`build-1.log`); `ctest -R DocumentSections --output-on-failure` EXIT=8 (`test-1.log`) — FAIL in `aWrapperSongBeforeTheProjectContentIsNotTheContentElement`.
- GREEN: `cmake --build build --target DocumentSectionsTest ProjectContainerEntriesTest -j4` EXIT=0 (`build-2.log`); `ctest -R "DocumentSections|ProjectContainerEntries" --output-on-failure` EXIT=0 (`test-2.log`).
- Proof (4b): `git diff -- src/core/DocumentIndex.cpp src/core/ProjectContainerEntries.cpp > …/fix.patch && git apply -R …/fix.patch` APPLY_R=0; rebuild EXIT=0 (`build-3.log`); `ctest -R DocumentSections` EXIT=8 (`test-3-red.log`) — test fails without the product fix. Then `git apply …/fix.patch` APPLY=0; rebuild `DocumentSectionsTest ProjectContainerEntriesTest DocumentIndexTest` EXIT=0 (`build-4.log`); `ctest -R "DocumentSections|ProjectContainerEntries|DocumentIndex"` EXIT=0 (`test-4.log`).
- `cmake --build build --target zene -j4` EXIT=0 (`build-5-zene.log`); same three suites rerun EXIT=0 (`test-5.log`).
- `cmake --build build --target PartialLoadTest -j4` EXIT=0 (`build-6.log`); `ctest -R PartialLoad` EXIT=0 (`test-6.log`).
- Gates: `python3 …/feature_check.py <worktree>` EXIT=0 (`feature-check.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and file-length all PASS ("no new item in your files").

Notes: no header signature changed (only a file-local helper); `zene` rebuilt.
No audio-thread, undo or control-command surface touched — this is load-path
byte scanning only. `DataFile::loadData` (`src/core/DataFile.cpp:3016`) still
selects content with `elementsByTagName(...).item(0)`; that is a separate
selection rule noted at `src/core/DataFile.cpp:562-568` and left unchanged here.

## Self-check

- Q: Did the new test fail without the fix and pass with it?
  A: Yes. RED `test-1.log` EXIT=8 and proof-without-fix `test-3-red.log` EXIT=8;
  GREEN `test-2.log`/`test-4.log`/`test-5.log` EXIT=0.
- Q: Are every caller and sibling of the changed scanner consistent?
  A: `reduceDocumentSections` and `deriveContainerEntries` both go through
  `scanSectionRanges`; the deriver's own `walkToContentStart` in
  `ProjectContainerEntries.cpp` was given the same root-child rule. `documentIndex()`
  already walks the DOM content element's children.
- Q: Any collateral damage to old projects or other callers?
  A: Only documents whose content-named element is nested inside a wrapper change
  behaviour (they previously lost the wrong sections). Normal root-child
  documents are unchanged: `DocumentIndexTest`, `DocumentSectionsTest`,
  `ProjectContainerEntriesTest` and `PartialLoadTest` all pass on the rebuilt tree.
- Q: Realtime / undo / commands impact?
  A: None. Load-path XML scanning only; no audio-thread code, no undo, no new
  control commands.
- Q: Registration and gates?
  A: `feature_check.py` EXIT=0, all gates PASS (see `feature-check.log`). No new
  product files; changed files were already registered (`src/core/DocumentIndex.cpp`,
  `src/core/ProjectContainerEntries.cpp` in `tests/fork-sources.txt`, test in
  `tests/CMakeLists.txt`).

## Other findings

- `DataFile::loadData` selects the content element with
  `root.elementsByTagName(typeName(m_type)).item(0)` (`src/core/DataFile.cpp:3016`),
  so a wrapped same-named element before the real root child is still what the
  loader would pick after parsing. Noted in-tree at `src/core/DataFile.cpp:562-568`;
  left unchanged in this unit.
