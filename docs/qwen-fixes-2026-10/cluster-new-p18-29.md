FIXED

# Cluster new-p18-29 — the index parser accepted `z:index` bound to another namespace

Verdict: **FIXED** (one bug: REAL). `parseDocumentIndex()` matched the literal element name
`z:index` and never checked the `xmlns:z` binding, so a document that uses the `z` prefix for a
foreign namespace handed this build an index it never wrote. Both readers of the index now ask one
function, `documentIndexElement()`, which resolves the prefix in scope the way XML does.

## The finding is real

Base commit `34b5e30a2`, `src/core/DocumentIndex.cpp` (line numbers as the finding gives them):

- `:313` `const QDomElement element = root.firstChildElement( documentIndexNodeName() );` — the
  index was found by literal name only. `documentIndexNodeName()` is `z:index` (`:200`), and the
  reader parses with QDomDocument namespace processing **OFF** (`include/DocumentIndex.h`,
  property 3 on `reduceDocumentSections()`), so the literal name matches an element in any
  namespace, or in none.
- `:279` `root.setAttribute( documentIndexNamespaceAttribute(), documentIndexNamespaceUri() );` —
  `writeDocumentIndex()` binds `xmlns:z="urn:zene:core:1"` before it writes a row. Every document
  this build writes therefore carries the binding the reader never looked at.
- The deriver shared the same literal lookup:
  `src/core/ProjectContainerEntries.cpp:139` (base) `root.firstChildElement( documentIndexNodeName() )`.

Observed, not inferred (`logs/test-red-1.log`, initial RED with tests only):

- `FAIL! : DocumentIndexTest::anIndexBoundToAnotherNamespaceIsNotTheProjectsIndex` at
  `DocumentIndexTest.cpp(425)` — "an index bound to a foreign namespace was read as this
  project's".
- `FAIL! : DocumentIndexTest::theIndexBindingIsResolvedInScopeAtTheIndexElement` at
  `DocumentIndexTest.cpp(469)`.
- `FAIL! : ProjectContainerEntriesTest::derivingRefusesAnIndexBoundToAForeignNamespace` at
  `ProjectContainerEntriesTest.cpp(296)`: a project whose root binds `z` to `urn:example:foreign`
  and carries a `<z:index>` with one row was **split into container entries** instead of being
  refused as a document carrying no index.

## The fix

- `include/DocumentIndex.h:75` declares `documentIndexElement( root )` (docs `:58-74`): the
  `<z:index>` the root carries, or a null element when it carries none — including when the only
  element with that name is bound to another namespace. Its doc states the rule and why the check
  has to be manual (namespace processing is off by design).
- `src/core/DocumentIndex.cpp:229` `zPrefixUriInScope()` walks from the index element to the
  document element and returns the **nearest** `xmlns:z` declaration, which is XML's own rule.
  `:244` `documentIndexElement()` returns the element only when that URI is
  `documentIndexNamespaceUri()`, otherwise a null element.
- `src/core/DocumentIndex.cpp:351` — `parseDocumentIndex()` now asks `documentIndexElement()`.
- `src/core/ProjectContainerEntries.cpp:142` — the deriver's presence check asks the same
  function, so the row reader and the deriver cannot disagree about whether a document carries an
  index; a foreign `z:index` now falls into the existing "the document carries no `<z:index>`"
  refusal and the destination stays untouched.
- `tests/src/core/DocumentIndexTest.cpp:376` — the `anEntryThatCannotBeNamedIsSkipped` fixture had
  an **undeclared** `z` prefix (not namespace-well-formed). It now declares
  `xmlns:z="urn:zene:core:1"` on its root, which is what the writer has always emitted. The
  slot's assertions are unchanged.

Not changed, deliberately: `documentIndex()` (`:257` at base) and
`UndoHistory::outsideFingerprint` skip a child named `z:index` when building a section list or a
fingerprint. Both **exclude** a node; neither accepts one as the index, and narrowing them would
change which documents are indexed or fingerprinted — behaviour outside this bug.

## Test matrix (written before the fix)

| Path | Test | Expected |
|---|---|---|
| Normal — root binding | `DocumentIndexTest::writeThenParseRoundTripsEveryField` (existing), `theIndexBindingIsResolvedInScopeAtTheIndexElement` | accepted |
| Normal — binding on the index element | `theIndexBindingIsResolvedInScopeAtTheIndexElement`; the `ProjectContainerEntriesTest` fixtures (`:73`) | accepted |
| Failure — foreign binding at the root | `anIndexBoundToAnotherNamespaceIsNotTheProjectsIndex`; `derivingRefusesAnIndexBoundToAForeignNamespace` | empty index / refusal, destination untouched |
| Failure — prefix not bound at all | `anIndexBoundToAnotherNamespaceIsNotTheProjectsIndex` | empty index |
| Reconfiguration — nearer redeclaration, both directions | `theIndexBindingIsResolvedInScopeAtTheIndexElement` | nearest wins |
| Exhaustion | none: the change reads one attribute per ancestor, adds no limit or size check | n/a |
| Audio thread | no code in `process`/render/mixer paths touched; parsing runs on the load and container paths | no allocation, lock, wait or log added |
| Supported platforms | Qt DOM only (`hasAttribute`, `attribute`, `parentNode`), identical on Qt 5 and Qt 6; no Qt-6-only call added | builds on both |

## RED / GREEN, with exit codes

All commands ran in the worktree; `ctest` ran from `build/tests`. Logs are numbered files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-29.r1/logs`.

| Step | Exact command | Exit | Evidence |
|---|---|---:|---|
| Initial RED build (tests only, product unchanged) | `cmake --build build --target DocumentIndexTest ProjectContainerEntriesTest -j4` | 0 | `build-red-1.log` |
| Initial RED run | `ctest -R '^(DocumentIndexTest\|ProjectContainerEntriesTest)$' --output-on-failure` | 8 | `test-red-1.log`: DocumentIndexTest 14 passed / 2 failed, ProjectContainerEntriesTest 22 passed / 1 failed |
| GREEN build | `cmake --build build --target zene DocumentIndexTest ProjectContainerEntriesTest -j4` | 0 | `build-green-1.log` — rebuilt all nine includers of the header (UndoHistory, DataFile, Song, SessionCheckpoint, DocumentIndex, ProjectContainerEntries, SessionSubScenes, ProvenanceSection, SessionModel) |
| GREEN run | `ctest -R '^(DocumentIndexTest\|ProjectContainerEntriesTest)$' --output-on-failure` | 0 | `test-green-1.log`: 2/2 passed |
| 4b — write the product patch | `git diff -- include/DocumentIndex.h src/core/DocumentIndex.cpp src/core/ProjectContainerEntries.cpp > .../logs/fix.patch` | 0 | `fix.patch` (135 lines); `git status --porcelain` then showed only the two test files modified |
| 4b — reverse it | `git apply -R .../logs/fix.patch` | 0 | product files back at base |
| 4b — RED rebuild | `cmake --build build --target DocumentIndexTest ProjectContainerEntriesTest -j4` | 0 | `build-red-2.log` |
| 4b — RED run | `ctest -R '^(DocumentIndexTest\|ProjectContainerEntriesTest)$' --output-on-failure` | 8 | `test-red-2.log`: both tests FAILED — the test catches the bug |
| 4b — restore it | `git apply .../logs/fix.patch` | 0 | |
| 4b — GREEN rebuild | `cmake --build build --target zene DocumentIndexTest ProjectContainerEntriesTest -j4` | 0 | `build-green-2.log` |
| 4b — GREEN run | `ctest -V -R '^(DocumentIndexTest\|ProjectContainerEntriesTest)$'` | 0 | `test-green-2.log`: `PASS : DocumentIndexTest::anIndexBoundToAnotherNamespaceIsNotTheProjectsIndex`, `PASS : DocumentIndexTest::theIndexBindingIsResolvedInScopeAtTheIndexElement`, `PASS : ProjectContainerEntriesTest::derivingRefusesAnIndexBoundToAForeignNamespace`, 2/2 tests passed |

## Collateral

- Five neighbours of the changed reader were built and run with the fix in place:
  `cmake --build build --target DataFileContainerRecoveryTest DocumentSectionsTest ProjectContainerSaveTest ProvenanceSectionTest SessionModelTest -j4` exit 0
  (`build-collateral-1.log`); `ctest -R '^(DataFileContainerRecoveryTest|DocumentSectionsTest|ProjectContainerSaveTest|ProvenanceSectionTest|SessionModelTest|DocumentIndexTest|ProjectContainerEntriesTest)$' --output-on-failure`
  exit 0, 7/7 passed (`test-collateral-2.log`).
- Documents that declare the binding on the `<z:index>` element itself still parse — that is the
  shape every `ProjectContainerEntriesTest` fixture uses, and they all pass.
- No new product file, so no registration change: both changed product files were already listed
  in `tests/fork-sources.txt` (`include/DocumentIndex.h:1193`,
  `src/core/DocumentIndex.cpp:2122`, `src/core/ProjectContainerEntries.cpp:2221`). The
  `fork-sources` gate passes.
- No control command was added, no undo step, and no audio-thread code was touched.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — exit 0,
`RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures PASS; complexity and file-length "no new item in your files"
(`gates-1.log`).

## Files committed

- `include/DocumentIndex.h`
- `src/core/DocumentIndex.cpp`
- `src/core/ProjectContainerEntries.cpp`
- `tests/src/core/DocumentIndexTest.cpp`
- `tests/src/core/ProjectContainerEntriesTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p18-29.md`

## Other findings

- `src/core/UndoHistory.cpp:124` (`outsideFingerprint`) and `src/core/DocumentIndex.cpp:257`
  (`documentIndex()`) both compare the literal name `z:index`. Both exclude; neither accepts an
  index, so neither is this defect — left unchanged on purpose.
- `src/core/ProvenanceSection.cpp:419` binds `xmlns:z` on the provenance block itself. Whether its
  reader makes the same namespace check was not audited here; it is a different element and a
  different finding.

## Self-check

Answers to the ask items are added after the completion check below this section when it reports
any.
