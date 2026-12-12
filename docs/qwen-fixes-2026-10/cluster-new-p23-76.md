FIXED

# cluster new-p23-76 — a v2 container save no longer leaves the document index enabled

Round 2. The round-1 fix was sent back: its cleanup removed every `<z:index>` from the
in-memory document except the first, so a document that already carried two lost the
second. This round reviews the QA correction now on the branch, closes the hole in its
regression, and re-proves the whole change from the base commit.

## The defect (evidence)

At the base commit (`3f0657056d`) the branch had:

- `src/core/DataFile.cpp:883-887` — the v2 container branch set the member and never
  restored it: `m_documentIndexEnabled = true;` with no reset.
- `src/core/DataFile.cpp:831` — `write()` renders a `<z:index>` whenever that member is set,
  so every later write from the same `DataFile` rendered one.
- `include/DataFile.h:143-158` — the intended contract: "Off by default, so a DataFile that
  was not asked writes the bytes it wrote before this existed." The caller owns the request.
- `src/core/DocumentIndex.cpp:273-300` — `writeDocumentIndex()` INSERTS the element into the
  document's root, and `src/core/DataFile.cpp:832-835` states that a `QDomElement` is a
  handle onto the node ("writing through it changes this document"). So the index also
  outlived the write inside the document.

Scope note: `Song::saveProjectFile()` (`src/core/Song.cpp:2531-2539`) builds a fresh
`DataFile` per save, so two consecutive app saves never shared the flag; the leak is a
state leak against a documented contract, observable on a `DataFile` that writes again.

## Round 2: the reviewer's point and the QA correction

The round-1 fix (commit `2a4c498095`, `src/core/DataFile.cpp:865-875` there) recorded only
the FIRST pre-existing index (`root.firstChildElement( documentIndexNodeName() )`) and
removed every index element that was not it. A document carrying two pre-existing
`<z:index>` elements therefore lost the second — a crash-or-data-loss defect in the fix
itself, which the reviewer measured as
`ProjectContainerSaveTest::indexedWritePreservesExistingIndexElements` exit 1.

The branch now carries the QA correction `39b72c2874` ("qa-fix(new-p23-76): preserve
existing document indexes"). It records the element the write actually inserted, from
`writeDocumentIndex()`'s documented insertion point, and removes only that one
(`src/core/DataFile.cpp:843-853, 866-871`):

```cpp
if( writeDocumentIndex( documentIndex( content(), documentVersion ), *this, root ) )
{
        const QDomElement head = root.firstChildElement( QStringLiteral( "head" ) );
        insertedIndex = head.isNull() ? root.firstChildElement() : head.nextSiblingElement();
}
...
if( !insertedIndex.isNull() ) { root.removeChild( insertedIndex ); }
```

That identity is exact: `DocumentIndex.cpp:288-300` inserts the new element directly after
`<head>`, or before `firstChild()` when there is no `<head>`, so
`head.nextSiblingElement()` (or `root.firstChildElement()`) IS the inserted element, and
pre-existing index elements survive wherever they sit. I reviewed that path and kept it.

The regression slot `indexedWritePreservesExistingIndexElements`
(`tests/src/core/ProjectContainerSaveTestParts1.h:175-195`) creates TWO pre-existing
`<z:index>` elements and asserts, after a write with the index enabled, that both are still
children of the root and that the document still holds exactly two. I added one assertion
(`Parts1.h:191-194`) because the slot as it stood would also pass for a writer that renders
no index at all: the written bytes must carry three `<z:index` (the two empty pre-existing
ones render self-closing, plus the one the write inserted), against two left in the
document. Strengthening only; no assertion was removed.

## Test matrix

| path | case | covered by |
| --- | --- | --- |
| normal | container write then a plain `.mmp` write from the same document: the second file carries no `<z:index>`; the container's own reassembled document does | `aContainerWriteLeavesTheIndexRequestAsItFoundIt` |
| reconfiguration | caller had set `setDocumentIndexEnabled(true)`: the request is RESTORED, so the plain write carries exactly one index | same slot, second half |
| pre-existing state | a document already holding two `<z:index>` elements keeps both after an indexed write; the bytes still carry the index the write rendered | `indexedWritePreservesExistingIndexElements` |
| failure | the flag is only touched inside the honoured branch; the restore precedes the container-writer error return | `aContainerIsRefusedForAPathThatIsNotMmpz`, `theSaveAsChoiceDecidesTheFormat`, `anUppercaseSuffixIsRefusedForV2AndNeverMislabelled` (PASS in test-6-whole.log) |
| exhaustion | none in this path — no size or count limit is involved | n/a |
| audio thread | `DataFile::write`/`writeFile` are save-path functions, never reachable from the render thread; the change adds no allocation, lock, wait, I/O or log to any RT function | no RT file touched (`git diff`) |
| platforms | `QDomElement` handles, `QDomNode::operator==` are Qt 5 and Qt 6 API; nothing Qt-6-only added | `git diff` |

## Commands and EXIT codes (all run in this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-76.r2/logs`. Every code
below is the trailing `EXIT=` line of that log, read back after the run.

```
# QA tree with the strengthened slot
cmake --build build --target ProjectContainerSaveTest -j4           -> EXIT 0  build-1-green.log
ctest -R '^ProjectContainerSaveTest$' --output-on-failure           -> EXIT 0  test-1-green.log

# 4b RED: the whole product change reverted (git diff 3f0657056d -- src/core/DataFile.cpp)
git diff 3f0657056d -- src/core/DataFile.cpp > logs/fix.patch       -> DIFF_EXIT 0
git apply -R logs/fix.patch                                         -> APPLY_REVERSE_EXIT 0
cmake --build build --target ProjectContainerSaveTest -j4           -> EXIT 0  build-2-red.log
./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt \
    indexedWritePreservesExistingIndexElements                       -> EXIT 2  test-2-red-slots.log
   FAIL aContainerWriteLeavesTheIndexRequestAsItFoundIt  Parts1.h(160): '!plain.contains( "<z:index" )'
   FAIL indexedWritePreservesExistingIndexElements       Parts1.h(190): count 3, expected 2
git apply logs/fix.patch                                            -> APPLY_EXIT 0
# (the restored file re-hashes to the saved copy: sha256 6c395f1128…)

# 4b GREEN
cmake --build build --target ProjectContainerSaveTest -j4           -> EXIT 0  build-3-green.log
./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt \
    indexedWritePreservesExistingIndexElements                       -> EXIT 0  test-3-green-slots.log

# the reviewer's exact case: the ROUND-1 product code (commit 2a4c498095) only
git show 2a4c498095:src/core/DataFile.cpp > logs/DataFile.round1.cpp   (scratch copy)
cp logs/DataFile.round1.cpp src/core/DataFile.cpp                    (sha256 1a1cb75a1b…)
cmake --build build --target ProjectContainerSaveTest -j4           -> EXIT 0  build-4-round1.log
./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt \
    indexedWritePreservesExistingIndexElements                       -> EXIT 1  test-4-round1-slots.log
   FAIL indexedWritePreservesExistingIndexElements  Parts1.h(189): 'second.parentNode() == root'
   (aContainerWriteLeavesTheIndexRequestAsItFoundIt PASSED - the two slots cover different defects)
cp logs/DataFile.final.cpp src/core/DataFile.cpp                     (sha256 6c395f1128…; the
   scratch copy of this tree's file, deleted with the other one after the run)

# final restore, whole suite, family
cmake --build build --target zene ProjectContainerSaveTest -j4      -> EXIT 0  build-5-restore.log
./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt \
    indexedWritePreservesExistingIndexElements                       -> EXIT 0  test-5-restore-slots.log
ctest -R '^ProjectContainerSaveTest$' --output-on-failure           -> EXIT 0  test-6-whole.log
cmake --build build --target DataFileContainerRecoveryTest DataFileFormatTest \
   DataFileSaveIntegrityTest ProjectContainerTest ProjectContainerEntriesTest \
   ProjectOpenIntegrityTest DocumentIndexTest -j4                   -> EXIT 0  build-6-siblings.log
ctest -R '^(DataFileContainerRecoveryTest|DataFileFormatTest|DataFileSaveIntegrityTest|DocumentIndexTest|ProjectContainerSaveTest|ProjectContainerTest|ProjectContainerEntriesTest|ProjectOpenIntegrityTest)$' --output-on-failure
                                                                    -> EXIT 0  test-7-family.log (8/8 passed)
```

`git diff -- src/core/DataFile.cpp` is empty on a committed branch, so 4b's patch is the
product file against the fix base (`3f0657056d`); that is the change under test.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                                    -> EXIT 0  gate-1.log
feature-check kads-new-p23-76 (base 3f0657056, 5 changed files)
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

`src/core/DataFile.cpp` is upstream-inherited and already listed in
`tests/upstream-modifications.txt` (`no-upstream-regression` reads that list and passed).
`include/DataFile.h` was not changed. Both test files are existing fork sources
(`tests/fork-sources.txt:825-826, 2986`), so no registration line changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** With
  `git diff 3f0657056d -- src/core/DataFile.cpp` reversed (`APPLY_REVERSE_EXIT 0`) and
  rebuilt: both slots fail, exit 2 (`test-2-red-slots.log`; Parts1.h(160) and Parts1.h(190),
  the latter reporting 3 index elements against 2). Restored (`APPLY_EXIT 0`), rebuilt:
  both pass, exit 0 (`test-3-green-slots.log`, `test-5-restore-slots.log`). For the
  reviewer's specific case, the round-1 product code alone gives exit 1 at Parts1.h(189)
  (`test-4-round1-slots.log`), the second pre-existing element removed.
- **Deterministic.** No timing, sleeps or races: the slot builds one document in-process,
  appends two elements with `createElement`/`appendChild`, performs one synchronous
  `writeFile()` and inspects the DOM and the bytes. No clock or thread is involved.
- **Cause and complete.** The cause is the member set in `writePayload()` plus the element
  `write()` leaves behind. `setDocumentIndexEnabled()` has one production caller
  (`src/core/Song.cpp:2682`, from the preserved set) and is unaffected; the container branch
  is the only place that forces the flag on; `write()`'s index path is the only place that
  inserts one. The QA correction's identity (`head.nextSiblingElement()` /
  `firstChildElement()` fallback) matches `DocumentIndex.cpp:288-300`'s insertion point, so
  only the element this write inserted is removed. Siblings that also render or read the
  index (`ProjectContainerEntries`, `DocumentIndexTest`,
  `DataFileContainerRecoveryTest`) pass.
- **No collateral damage.** A caller that asked for an index gets the same bytes as before
  (the index is built, rendered, then removed from the DOM, not from the output); a caller
  that asked for none writes what it always wrote; a document that already carried index
  elements keeps every one of them — which is the correction this round adds. Old projects:
  `DataFileFormatTest`, `DataFileSaveIntegrityTest`, `DataFileContainerRecoveryTest`,
  `DocumentIndexTest`, `ProjectContainerTest`, `ProjectContainerEntriesTest`,
  `ProjectOpenIntegrityTest`, `ProjectContainerSaveTest` — 8/8 PASS (`test-7-family.log`).
  No limit or check was added, so no other caller is newly rejected.
- **ALREADY-FIXED / FALSE-POSITIVE**: not claimed. The base commit had the defect
  (`src/core/DataFile.cpp:883-887`, quoted above) and the RED run shows it reaching a file.

## Other findings (not fixed here)

- A document that already carries a `<z:index>` still gets an additional one in the BYTES
  when a write asks for an index (`writeDocumentIndex()` inserts unconditionally; the QA
  slot's 3-versus-2 assertion makes this visible). Pre-existing, unreachable from the save
  path (`Song::buildProjectDocument` builds a fresh document), and outside this finding.
- The two untracked `Testing/Temporary` files the reviewer saw are not reported by this
  branch: `git status --short` was empty at the start of this round, and no untracked file
  was touched or added by it.
