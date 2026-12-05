FALSE-POSITIVE

# cluster new-p14-93 - duplicate section names produce colliding container entries

## The finding

> where: `src/core/DocumentIndex.cpp:261-267`
> what: Every section gets `entry = name + ".xml"`. Two same-named children therefore
> get the same entry, and `DocumentIndex::section()` can retrieve only the first one.
> when: A project contains two direct `<foreign>` children; both index rows point to
> `foreign.xml`, so a sectioned container cannot store and retrieve them independently.

## Decision

The finding is two statements. The first is true of the field. The second - the harm it
names - is not true of this tree, and the module that would be harmed says so in its own
contract, citing the same line.

1. TRUE and inert. `documentIndex()` sets `entry = name + ".xml"` for every section
   (`src/core/DocumentIndex.cpp:263`, inside the loop at `:246-267`). Two same-named
   direct children of the content element do carry the same `entry` value.
2. NOT REAL as claimed: "a sectioned container cannot store and retrieve them
   independently". The one sectioned container in this build does not key on `entry`,
   and its header states that as a rule:

   - `include/ProjectContainer.h:186` - "THE INDEX'S `entry` ATTRIBUTE IS NOT THIS
     CONTAINER'S KEY". The block that follows names the exact case in the finding:
     "`<name>.xml` carries no position, so a document with two `<track>` sections - the
     exact case sectionEntryName() exists for - would make both index rows claim
     `track.xml`, and writeContainer refuses that collision as 'a section silently
     lost'". It ends at `:200-201`: the deriver "derives each entry name from the row's
     POSITION plus its name, through sectionEntryName(), and never reads the recorded
     `entry` attribute".
   - The positional rule is written once and used in both directions:
     `sectionEntryName()` (`src/core/ProjectContainer.cpp:216-227`) emits
     `sections/<4-digit position>-<name>`, with the reason at `:223` - "two sections with
     the SAME name stay two entries". `include/ProjectContainer.h:117-120` explains why
     the name cannot be the key: "Section names are not unique - two `<track>` elements
     are two sections with the same name ... so a name used as the container key would
     merge them into one entry and lose a section".
   - A document with two `<foreign>` siblings therefore derives `sections/0000-foreign`
     and `sections/0001-foreign`. `writeContainer()` accepts both: its duplicate-name
     refusal (`src/core/ProjectContainer.cpp:291-293`) is unreachable for derived names,
     and its shape validation (`:276-283`) passes. The reassembler regenerates the same
     two names from the skeleton's index rows and matches entries by name
     (`src/core/ProjectContainerEntries.cpp:553`, `:622`), and the index/scan agreement
     check compares rows to ranges positionally
     (`src/core/ProjectContainerEntries.cpp:195-215`), which duplicate names satisfy.
     Round trip works; nothing is lost.

## Every reader of the field, and every caller of the lookup

- `entry` is written once and parsed once: `src/core/DocumentIndex.cpp:286` and `:331`.
  Those are its only two readers (a search for the attribute literal `"entry"` returns
  exactly those lines plus the header's prose). No container, file or section is keyed by
  it anywhere in the tree.
- `DocumentIndex::section( name )` (`src/core/DocumentIndex.cpp:220-226`) answers the
  first row carrying that name. Its only callers are two assertions in
  `tests/src/core/DocumentIndexTest.cpp:384-385`; no product code calls it. First-match
  on a name the format documents as non-unique is a by-name convenience with a defined
  answer (document order, `include/DocumentIndex.h:124`), not a broken retrieval: the
  container's addressing is the position, and every consumer uses positions or the whole
  ordered row list.
- Partial load is name-addressed on purpose (`DataFile::reduceAndParse`,
  `src/core/DataFile.cpp:2861`, reached from `loadData`, `:2915`): a skip list naming
  `foreign` removes every direct child of that name, which is the "one aggregate section"
  model the finding offers as its alternative fix - already how the reducer behaves, and
  independent of `entry`.

## Why no product change

Both remedies the finding proposes are design changes this tree has already weighed and
rejected, and neither has a failing behaviour to point at:

- unique addresses for `entry` would add a second naming rule beside
  `sectionEntryName()`, which `include/ProjectContainer.h:200-205` explicitly refuses to
  duplicate, and would break the field's documented shape
  (`include/DocumentIndex.h:63-66`, "`entry` ... (`name` + `.xml`)").
- one aggregate section per name would change what an index row means for every existing
  document, while the container files one entry per row.

So there is nothing to make fail and then pass: RED/GREEN does not apply to this verdict.
What is verified below is that the area's own suites pass and the gates are green.

## Commands run this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-93.r1/logs`

| step | log | EXIT |
|---|---|---|
| build the area's suites | `build-1.log` | 0 |
| first ctest, before those binaries existed | `test-1.log` | 8 |
| ctest after the build | `test-2.log` | 0 (3/3 Passed) |
| gates | `gates-1.log` | 0 (8/8 PASS) |
| completion check, before the report was committed | `submit-0.log` | 1 (only "commits on the branch" and "working tree clean" FAIL) |
| completion check, after the commit | `submit-1.log` | 0 (RESULT: PASS - submit) |

The exact commands, unescaped:

```
cmake --build build --target DocumentIndexTest ProjectContainerEntriesTest DocumentSectionsTest -j4
cd build/tests && ctest -R 'DocumentIndexTest|ProjectContainerEntriesTest|DocumentSectionsTest' --output-on-failure
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-93
```

The first ctest exit 8 is kept rather than hidden: the three test executables were not
built in this tree yet, so ctest reported them "Not Run". The build above is what fixed
that, and `test-2.log` is the run that counts.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Not applicable: the verdict is FALSE-POSITIVE and no product file changed.
  The branch diff against base is this report alone; `test-2.log` (EXIT=0, 3/3 Passed)
  records the area's existing suites, `DocumentIndexTest`, `DocumentSectionsTest` and
  `ProjectContainerEntriesTest`, running green on the unmodified product code.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No test was added
  or changed, so none of my assertions depend on time. The suites I ran are the existing
  ones; the file's pre-existing `manySelectedSectionsDoNotRescanTheDocumentPrefix` slot
  uses `QElapsedTimer` and is untouched by this job.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no
  fix. The equivalent diligence was applied to the evidence: every reader of `entry`
  (`src/core/DocumentIndex.cpp:286`, `:331`), every caller of `DocumentIndex::section()`
  (`tests/src/core/DocumentIndexTest.cpp:384-385`, tests only), both directions of the
  container's positional naming (`src/core/ProjectContainer.cpp:216-227`,
  `src/core/ProjectContainerEntries.cpp:553`, `:622`), the index/scan agreement check
  (`:195-215`), and the name-addressed partial-load path
  (`src/core/DataFile.cpp:2861`) were read. All of them are consistent with duplicate
  section names.
- **No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers.** Nothing was added, so nothing can
  reject a caller. The on-disk shape, the index rows and the container entry names are
  unchanged by this job - the branch carries no product edit.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** `include/ProjectContainer.h:186` (the `entry`
  attribute is not the container's key), `:117-120` (section names are not unique, so the
  name cannot be the key), `:200-201` (entry names come from the position, and the
  recorded `entry` is never read), `src/core/ProjectContainer.cpp:216-227` and `:223`
  (`sections/<position>-<name>`; "two sections with the SAME name stay two entries"), and
  `src/core/DocumentIndex.cpp:263` (the field the finding quotes, written and parsed at
  `:286`/`:331` and read by nothing else).

## Other findings

- Documentation drift, not behaviour: `include/DocumentIndex.h:63-66` still describes
  `entry` as "the name a sectioned container would file the section under ... written now
  so the container adds no second naming rule", while `include/ProjectContainer.h:186-205`
  documents that the container deliberately settled on a positional rule and ignores the
  field. The two headers disagree about the field's role, and that disagreement is what
  makes this finding look plausible at a glance. Correcting it is a doc change in two
  files with no failing behaviour to guard, so it is reported here rather than made.
- The finding's example element `<foreign>` does not occur in this tree; preserved content
  is written as the unclaimed element's own name (`<newsection>` in
  `tests/src/core/DocumentIndexTest.cpp`). The generic case - any two same-named direct
  children of the content element - is what the evidence above covers.
