FALSE-POSITIVE

3354: FALSE-POSITIVE. The brief describes a deriver that removes each section and its following whitespace, leaving the
leading whitespace in the skeleton - but that is not what this code does. `cutEntries()` extends every cut to the
next `<`, so each section's entry carries the element AND the whitespace that followed it, while the skeleton keeps
only each section's LEADING whitespace. The reassembler then appends the entries in index order before the close
tag, so `leading-ws + section + following-ws + ...` reconstructs the original byte order exactly. The finding's
example, `<song>\n  <a/>\n  <b/>\n</song>`, round-trips byte-identically (proven below), and the pre-existing
`theDerivedEntriesReassembleIntoTheOriginalBytesRaw` test already compared the indented document raw and passed on
this branch before any change here. No product code changed.

## Evidence (file:line)

- `src/core/ProjectContainerEntries.cpp:383-393` - the `cutEntries()` contract comment states the mechanism: the
  range is grown from the section's end to the next `<`, so the entry carries the element plus its trailing
  whitespace and the skeleton keeps only the leading whitespace; the reassembler concatenating the entries is then
  "exactly the interior the document had".
- `src/core/ProjectContainerEntries.cpp:399-434` (`cutEntries`) - computes `nextTag` and cuts
  `qMakePair( range.first, nextTag - range.first )` (:433), i.e. section element + following whitespace. The
  whitespace-only check (:421-432, cluster 638) refuses any non-whitespace byte in that gap.
- `src/core/ProjectContainerEntries.cpp:637-642` (`reassembleContainerDocument`) - splices
  `skeleton.left( innerEnd )` + entries in index order + `skeleton.mid( innerEnd )`.
- `include/ProjectContainer.h:223-236` - the documented contract: "each section's entry carries the section
  element AND every byte from its end up to the next `<`... The skeleton keeps each section's LEADING
  whitespace. The reassembler inserts the entries, in index order, immediately before the content element's close
  tag; the concatenation ... is then exactly the original interior."
- `tests/src/core/ProjectContainerEntriesTest.cpp:141-145` (pre-existing) pins the mechanism: the first entry is
  `"<trackcontainer ...>...</trackcontainer>\n    "` (element + trailing whitespace) and the second
  `"<tempo-map v=\"1\"/>\n  "`.
- `tests/src/core/ProjectContainerEntriesTest.cpp:204-233` (pre-existing) `theDerivedEntriesReassembleIntoTheOriginalBytesRaw`:
  the indented two-section document round-trips RAW byte-identical. This passed on the unmodified tree (see run-1).
- History: the extension to the next `<` has been in `cutEntries()` since the deriver's first commit
  `60644e8c7a`; commit `5f1dda45f0` (cluster 638) only added the whitespace-only refusal over that gap. The
  finding's premise ("removes each section and its following whitespace") describes the plain `scanSectionRanges`
  ranges used by `reduceDocumentSections`, not the extended cuts `cutEntries` builds from them.

## Guard test added (no product change)

`tests/src/core/ProjectContainerEntriesTest.cpp` gains
`indentedSectionsReassembleWithWhitespaceInItsOriginalPlace`: distinct whitespace runs before (one space), between
(a tab) and after (three spaces, plus the fixture's own two before `</song>`) two self-closing sections. It pins
both entry bodies (`<a/>\t`, `<b/>     `) and the raw round trip, so the byte order the finding claims is lost is
asserted position by position. It passes on the unmodified product code, so it is a guard, not RED proof.

**Mutation proof that it catches the finding's mechanism.** I temporarily changed
`src/core/ProjectContainerEntries.cpp:433` to cut only `range.second` (the plain section range - exactly the
behaviour the brief describes). The new test failed (`derived.at(1).second` was `"<a/>"` instead of `"<a/>\t"`,
test line 256), along with six pre-existing round-trip/entry tests. I then reverted that line by hand;
`git diff --stat` shows only the test file changed.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/3354.r1/logs`.

| # | Step | Command | EXIT |
|---|---|---|---|
| 1 | Build existing test on unmodified code | `cmake --build build --target ProjectContainerEntriesTest -j4 > .../build-1.log 2>&1` | 0 |
| 2 | Run family, unmodified | `ctest -R '^ProjectContainerEntriesTest$' --output-on-failure > .../test-1.log 2>&1` (from `build/tests`) | 0 (1/1 passed) |
| 3 | Run binary directly, unmodified | `QT_QPA_PLATFORM=offscreen ./ProjectContainerEntriesTest > .../run-1-direct.log 2>&1` | 0 (Totals: 22 passed, 0 failed) |
| 4 | Build with new guard test | `cmake --build build --target ProjectContainerEntriesTest -j4 > .../build-2.log 2>&1` | 0 |
| 5 | Run binary (first fixture expectation off by the fixture's own two trailing spaces - my error, fixed in the test) | `... ./ProjectContainerEntriesTest > .../run-2-guard.log 2>&1` | 1 (1 failed: actual `"<b/>     "`, expected `"<b/>   "`) |
| 6 | Rebuild with corrected expectation | `cmake --build build --target ProjectContainerEntriesTest -j4 > .../build-3.log 2>&1` | 0 |
| 7 | Run family, guard green | `ctest -R '^ProjectContainerEntriesTest$' --output-on-failure > .../test-2.log 2>&1` | 0 (1/1 passed) |
| 8 | Run guard alone | `QT_QPA_PLATFORM=offscreen ./ProjectContainerEntriesTest indentedSectionsReassembleWithWhitespaceInItsOriginalPlace > .../run-3-guard.log 2>&1` | 0 (3 passed incl. init/cleanup) |
| 9 | Mutant build (cut only `range.second`) | `cmake --build build --target ProjectContainerEntriesTest -j4 > .../build-4-mutant.log 2>&1` | 0 |
| 10 | Mutant run | `QT_QPA_PLATFORM=offscreen ./ProjectContainerEntriesTest > .../run-4-mutant.log 2>&1` | 7 (16 passed, 7 failed - incl. the new guard at test line 256) |
| 11 | Revert mutant by hand, rebuild | `cmake --build build --target ProjectContainerEntriesTest -j4 > .../build-5-reverted.log 2>&1`; `git diff --stat` shows only the test file | 0 |
| 12 | Run family, reverted tree | `ctest -R '^ProjectContainerEntriesTest$' --output-on-failure > .../test-3-green.log 2>&1` | 0 (1/1 passed) |
| 13 | Run binary, reverted tree | `QT_QPA_PLATFORM=offscreen ./ProjectContainerEntriesTest > .../run-5-green.log 2>&1` | 0 (Totals: 23 passed, 0 failed) |
| 14 | Gates | `python3 .../qwen/feature_check.py <worktree> > .../gates-1.log 2>&1` | 0 (all 8 gates PASS) |

Test-family count: 1 ctest test (`ProjectContainerEntriesTest`, #139); 23 QTest functions executed on the final
tree (22 pre-existing + 1 new guard), 0 failed.

## Self-check

- **Regression test fails without the fix / passes with it.** There is no product fix: the verdict is
  FALSE-POSITIVE. The new guard passes on the unmodified code (steps 7-8, exit 0) and fails when the finding's
  described mechanism is simulated by cutting only the plain section range (step 10, exit 7; the guard's entry
  comparison at test line 256), which is the evidence that the mechanism the brief describes is absent here. The
  mutant was reverted by hand and the product file is byte-identical to HEAD (step 11).
- **Deterministic.** Yes. No timing, sleeps, threads or seams. Inputs are fixed byte strings through the public
  `deriveContainerEntries` and `reassembleContainerDocument`, with distinct whitespace bytes
  (space/tab/three-spaces) making the ordering check position-sensitive rather than count-only.
- **Fix at the cause and complete.** Not applicable: no product change. Both halves of the pair were read end to
  end (`cutEntries` :399-444, `reassembleContainerDocument` :592-646) plus their shared helpers
  (`locateContentInterior` :367-381) and the sibling `reduceDocumentSections`/`scanSectionRanges` path in
  `src/core/DocumentIndex.cpp:418-535`, whose plain ranges the brief's description matches - that path's contract
  is subtraction only, with no reassembly, so the described loss cannot occur there either.
- **No collateral damage.** None: the product tree is unchanged, so saved projects, container bytes and existing
  behaviour are exactly as before. The only changed file is a test.
- **FALSE-POSITIVE evidence.** `src/core/ProjectContainerEntries.cpp:383-393, 433, 637-642` and
  `include/ProjectContainer.h:223-236`, above; plus the unmodified-tree runs (steps 2-3) in which the indented
  document already round-tripped raw byte-identical.
- **Registration and gates.** `tests/src/core/ProjectContainerEntriesTest.cpp` is already registered
  (`tests/CMakeLists.txt:527`, `tests/fork-sources.txt`); no new product file, no header change. All eight
  `feature_check.py` gates pass (step 14, exit 0).

Files committed for this verdict: `tests/src/core/ProjectContainerEntriesTest.cpp` and
`docs/qwen-fixes-2026-10/cluster-3354.md`. No product file changed.
