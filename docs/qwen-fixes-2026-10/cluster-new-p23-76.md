FIXED

# cluster new-p23-76 — a v2 container save no longer leaves the document index enabled

## What was wrong (evidence seen in this session)

The finding named `DataFile::writePayload`. At the start of this session the branch
(`3f0657056d`) had:

- `src/core/DataFile.cpp:883-887` — the v2 container branch set the member and never
  restored it:

  ```cpp
  if (m_containerV2 && extension == "mmpz" && type() == Type::SongProject)
  {
      // The container is cut along the <z:index>'s sections, so the index is
      // switched on for this write whatever the caller's preserved set said.
      m_documentIndexEnabled = true;          // line 887, never reset
  ```

- `src/core/DataFile.cpp:831` — `write()` renders a `<z:index>` whenever that member is
  set, so every later write from the same `DataFile` rendered one.
- `include/DataFile.h:143-158` — the intended contract: "Off by default, so a DataFile
  that was not asked writes the bytes it wrote before this existed." The caller owns
  the request; a write may not grant it permanently.
- `src/core/DocumentIndex.cpp:273-300` — `writeDocumentIndex()` INSERTS the element into
  the document's root, and `src/core/DataFile.cpp:832-835` states that a `QDomElement`
  is a handle onto the node ("writing through it changes this document"). So the index
  also outlived the write inside the document — a second channel by which the next
  write carried an index nobody asked for.

Both channels are needed for the finding's own claim ("then save again ... the second
file carries an index that should be opt-in") to be false: with only the flag restored,
the element left in the DOM still reached the next file. The RED run below failed at
that exact assertion, and the intermediate state was observed (see "Path to green").

Scope note, stated honestly: `Song::saveProjectFile()` (`src/core/Song.cpp:2531-2539`)
builds a fresh `DataFile` per save, so two consecutive app saves never shared the flag;
the leak is observable on a `DataFile` that writes again, which is precisely the object
the per-object flag belongs to. It is a state leak against a documented contract, not a
corruption of an existing file.

## The fix

- `src/core/DataFile.cpp:906-918` — `writePayload()` scopes the request to the write:
  `const bool indexWasEnabled = m_documentIndexEnabled; ... write( ts ); m_documentIndexEnabled = indexWasEnabled;`
  The restore sits immediately after `write()`, so the container writer's own failure
  path (`return false` after `writeDocumentContainer`) also leaves the flag as it was,
  and the refused-path branches never touch it at all.
- `src/core/DataFile.cpp:835-844, 863-875` — `write()` records the index the root carried
  before it renders and removes what the write inserted once the bytes exist, so the
  document is the caller's again (and a second write with the index asked for carries
  exactly one index, not two).

No header change, no new command, no undo/realtime surface touched.

## Test matrix

| path | case | covered by |
| --- | --- | --- |
| normal | container write then a plain `.mmp` write from the same document: the second file carries no `<z:index>`; the container's own reassembled document does carry one | new slot `aContainerWriteLeavesTheIndexRequestAsItFoundIt` |
| reconfiguration | caller had set `setDocumentIndexEnabled(true)`: the request is RESTORED, so the plain write carries exactly one index (a fix that merely cleared the flag fails here) | same slot, second half |
| failure | flag is only touched inside the honoured branch; restore precedes the container-writer error return | existing `aContainerIsRefusedForAPathThatIsNotMmpz`, `theSaveAsChoiceDecidesTheFormat`, `anUppercaseSuffixIsRefusedForV2AndNeverMislabelled` (all PASS) |
| exhaustion | none in this path — no size or count limit is involved | n/a |
| audio thread | `DataFile::write`/`writeFile` are save-path functions, never reachable from the render thread; the change adds no allocation, lock, wait, I/O or log to any RT function | code reading; no RT file touched |
| platforms | `QDomElement` handles and `QDomNode::operator!=` are Qt 5 and Qt 6 API; nothing Qt-6-only or Windows-specific added | `git diff` |

## Commands and EXIT codes (all run in this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-76.r1/logs`.

```
# RED: test built and run with NO product change
cmake --build build --target ProjectContainerSaveTest -j4          -> EXIT 0   (build-1-red.log)
cd build/tests && ctest -R '^ProjectContainerSaveTest$' --output-on-failure
                                                                   -> EXIT 8   (test-1-red.log)
   24 passed, 1 failed: aContainerWriteLeavesTheIndexRequestAsItFoundIt
   FAIL! '!plain.contains( "<z:index" )' returned FALSE.
   Loc: [../../tests/src/core/ProjectContainerSaveTestParts1.h(160)]

# GREEN
cmake --build build --target zene ProjectContainerSaveTest -j4      -> EXIT 0   (build-2-green.log)
cd build/tests && ctest -R '^ProjectContainerSaveTest$' --output-on-failure
                                                                   -> EXIT 0   (test-2-green.log)
cd build/tests && ./ProjectContainerSaveTest <the new slot>         -> EXIT 0   (test-3-slot-green.log, PASS)

# the family
cmake --build build --target DataFileContainerRecoveryTest DataFileFormatTest \
   DataFileSaveIntegrityTest ProjectContainerTest ProjectContainerEntriesTest \
   ProjectOpenIntegrityTest DocumentIndexTest -j4                   -> EXIT 0   (build-3-siblings.log)
cd build/tests && ctest -R '^(DataFileContainerRecoveryTest|DataFileFormatTest|DataFileSaveIntegrityTest|DocumentIndexTest|ProjectContainerSaveTest|ProjectContainerTest|ProjectContainerEntriesTest|ProjectOpenIntegrityTest)$' --output-on-failure
                                                                   -> EXIT 0   (test-4-family.log, 8/8 passed)

# which hunk is required (measured, flag scoped but the DOM insertion left in place)
cmake --build build --target ProjectContainerSaveTest -j4           -> EXIT 0   (build-6-flag-only.log)
cd build/tests && ./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt
                                                                   -> EXIT 1   (test-7-flag-only.log, FAIL at Parts1.h(160))
# fix restored (git diff of the file re-hashes to fix.patch), rebuilt, rerun
cmake --build build --target zene ProjectContainerSaveTest -j4      -> EXIT 0   (build-7-restore.log)
cd build/tests && ./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt
                                                                   -> EXIT 0   (test-8-restore.log, PASS)
```

## 4b — the test catches the bug (product hunks reverted, rebuilt, rerun)

```
git diff -- src/core/DataFile.cpp > .../logs/fix.patch               -> DIFF_EXIT 0
git apply -R .../logs/fix.patch                                      -> APPLY_REVERSE_EXIT 0
cmake --build build --target ProjectContainerSaveTest -j4            -> EXIT 0   (build-4-reverse.log)
cd build/tests && ./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt
                                                                     -> EXIT 1   (test-5-red-reversed.log)
   FAIL! '!plain.contains( "<z:index" )' returned FALSE.
git apply .../logs/fix.patch                                         -> APPLY_EXIT 0
cmake --build build --target zene ProjectContainerSaveTest -j4       -> EXIT 0   (build-5-reapply.log)
cd build/tests && ./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt
                                                                     -> EXIT 0   (test-6-green-reapplied.log, PASS)
```

Path to green, measured: with the flag scoped in `writePayload()` but the DOM insertion
left in place, the same slot still FAILED on the same line — the second write emitted the
`<z:index>` the first write had inserted (`build-6-flag-only.log` EXIT 0,
`test-7-flag-only.log` EXIT 1). Only after both channels were closed did the slot pass
(`build-7-restore.log` EXIT 0, `test-8-restore.log` EXIT 0). Both hunks are therefore
required by the finding's own claim, not padding.

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                                   -> EXIT 0   (gate-1.log)
feature-check kads-new-p23-76 (base 3f0657056, 3 changed files)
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

`src/core/DataFile.cpp` is upstream-inherited and already registered in
`tests/upstream-modifications.txt` (the `no-upstream-regression` gate reads that list and
passed); `include/DataFile.h` was not changed, so no rebuild of headers was needed
beyond the `zene` target rebuilt above. The two test files are existing fork sources
(`tests/fork-sources.txt:825-826, 2986`), so no registration line changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `git apply -R logs/fix.patch` (EXIT 0) → rebuild (EXIT 0) →
  `./ProjectContainerSaveTest aContainerWriteLeavesTheIndexRequestAsItFoundIt` → EXIT 1
  (test-5-red-reversed.log, FAIL! at Parts1.h(160)). Restored: `git apply logs/fix.patch`
  (EXIT 0) → rebuild (EXIT 0) → same slot → EXIT 0 (test-6-green-reapplied.log, PASS).
- **Deterministic.** No timing, sleep or race: the test drives one `DataFile` through two
  `writeFile()` calls in one thread and inspects the bytes it wrote; the document is built
  from the live `Song` (`buildProjectDocument`), so no clock or schedule is involved.
- **Cause and completeness.** The cause was the member set in `writePayload()` and the
  element left by `write()`. Callers checked: `setDocumentIndexEnabled` has one production
  caller (`src/core/Song.cpp:2682`, from the preserved set) and is unaffected; `write()`'s
  only index path is the one changed; the container branch is the only place that forced
  the flag on. Siblings that also render the index (`ProjectContainerEntries`,
  `DocumentIndexTest`, `DataFileContainerRecoveryTest`) still pass.
- **No collateral damage.** The bytes written by a caller that asked for an index are
  unchanged (the index is built, rendered, then removed from the DOM, not from the
  output); a caller that asked for none writes what it always wrote. Old projects:
  `DataFileFormatTest`, `DataFileSaveIntegrityTest`, `DataFileContainerRecoveryTest`,
  `DocumentIndexTest`, `ProjectContainerTest`, `ProjectContainerEntriesTest`,
  `ProjectOpenIntegrityTest`, `ProjectContainerSaveTest` — 8/8 PASS (test-4-family.log).
  No limit or check was added, so no other caller is newly rejected.
- **ALREADY-FIXED / FALSE-POSITIVE**: not claimed; the branch had the defect
  (`src/core/DataFile.cpp:887` before this commit, quoted above), and the RED run shows it
  reaching a file.

## Other findings (not fixed here)

- A `DataFile` whose document ALREADY carries a `<z:index>` (only reachable for a document
  reassembled from a container) still gets a second index element when a write asks for
  one, because `writeDocumentIndex()` does not replace an existing element. Pre-existing,
  unreachable from the save path (`Song::buildProjectDocument` builds a fresh document),
  and outside this finding.
