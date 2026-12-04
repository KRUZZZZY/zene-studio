FIXED

Cluster `new-p21-124`: "model equality ignores split events" (`src/core/DawProjectModel.cpp:247`).

## The bug

`DawProjectModel::operator==` compared every field of `DawProjectModel` except `splitEvents`, so two
models that agree on everything else but record a different number of split tempo/metre events
compared **equal**.

Evidence, all read this session:

- `include/DawProjectInterchange.h:326-330` — the struct tail and the field:
  `//! Points at which a LMMS tempo-map event carried BOTH halves (LOSSY #2). int splitEvents = 0;`
  with `bool operator==(const DawProjectModel&) const;` declared directly below it.
- `src/core/DawProjectModel.cpp:247` at base — the comparison ends
  `&& tempoPoints == other.tempoPoints && meterPoints == other.meterPoints;`. `splitEvents` is
  absent. Every other member is compared (the track comparison at `:223` covers all of
  `DawProjectTrack` except the documented join key; see Other findings).
- Every other surface already reads the field, which is what makes the omission a bug rather than a
  decision: `src/core/DawProjectSession.cpp:481` increments it when a session tempo event carries
  both halves, `src/core/DawProjectWrite.cpp:292` copies it into `loss.splitMapEvents` for the loss
  report, `src/core/DawProjectModel.cpp:410` (base) publishes it as `split_events` in the JSON model
  view, and `src/core/ControlCommandsDawProject.cpp:152` returns it from
  `dawproject.export`/`dawproject.read`.

REAL, not ALREADY-FIXED: the omission is in the tree at the revision this branch is cut from
(`8e48d6bd3`) and no other comparison in the module covered the field. The reverted run below is the
measurement.

## The fix

One product file, `src/core/DawProjectModel.cpp`:

1. `:248-267` — `operator==` now ends `&& splitEvents == other.splitEvents;` (`:266`).
2. `:320-329` — `dawProjectModelDigest` prints `split map events=<n>` for a model that records one.
   The digest is the module's *other* comparison surface: `include/DawProjectInterchange.h:333-337`
   ("what a round trip compares") and the existing test
   `DawProjectInterchangeRoundTripTest::theDigestSeparatesEveryEqualityRelevantField`
   (`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:902`) state the invariant "the digest
   must separate two models that operator== separates". Making the field equality-relevant without
   the digest line would break that invariant and put the failure back into the shape the file
   header warns about ("a failed round trip prints the two lines that differ"). The line is printed
   only when the count is non-zero, so **every model that records no split event keeps the digest it
   had**; no literal digest exists anywhere in `tests/`, `tools/` or `docs/`, and existing digest
   comparisons are model-for-model (`tests/src/core/DawProjectDeflateImportTest.cpp:390`).
3. `:250-259` — the two ints that are ONE value (the time signature, `numerator`/`denominator`) are
   compared as a pair, `std::tie(numerator, denominator) == std::tie(other.numerator,
   other.denominator)`, with `#include <tuple>` at `:52`. This is not cosmetic: adding the twelfth
   term to the `&&` chain put `DawProjectModel::operator==` at **CCN 11**, one over the per-function
   target, and the complexity gate failed it as a new item
   (`logs/submit-check-2.log`: `NEW: new function over target: lmms::interchange::DawProjectModel::
   operator ==@247-260@src/core/DawProjectModel.cpp (CCN 11)`). The pair compares the same two ints
   with the same exact equality and drops one branch, putting the function at 10; the alternative -
   leaving it over the target - would have meant weakening the gate, which this job does not do.

No header change (`include/DawProjectInterchange.h` already declared both functions and the field),
no new command, no signature, no wire schema, no undo step, nothing on the audio thread.

## The regression test

`tests/src/core/DawProjectInterchangeRoundTripTest.cpp:922-964`,
`DawProjectInterchangeRoundTripTest::theModelComparisonSeparatesSplitMapEvents` (registered test
#449; the file is already registered at `tests/all-sources.txt:3045` and
`tests/CMakeLists.txt:1296`, so no registration line moved).

It authors the file's own fixture (`authoredModel()`, same file `:89`), then:

- `split.splitEvents = 3` vs the fixture: must be unequal, and `operator!=` must agree (this is the
  assertion that fails without the fix, at `:938`);
- `INT_MAX` vs `3`: must be unequal — the comparison reads the number, it is not a zero test;
- a copy of a model equals itself, and the untouched fixture equals a copy of itself — the new term
  did not make equality stricter anywhere else;
- `dawProjectModelDigest(split) != dawProjectModelDigest(authored)` and
  `digest(INT_MAX model) != digest(3 model)` — the digest separates along the same axis.

### Test matrix (written before the edit)

| path | what it means here | how it is covered |
| --- | --- | --- |
| normal | identical models compare equal | `equal != split` false, `DawProjectModel(authored) == authored` |
| failure | models differing only in `splitEvents` | `split != authored` (the bug), `split == authored` false |
| exhaustion | the count at the type's edge | `INT_MAX` vs `3`, in both surfaces |
| reconfiguration | a model with no split event keeps its digest | the line is gated on `splitEvents != 0`; the store/deflate digest comparison (`DawProjectDeflateImportTest.cpp:390`) is untouched |
| audio thread | no caller runs per period | the only product caller is `tools/dawproject-roundtrip-proof.cpp:263`; the digest is called from the control handlers and the writer. Added on that path: one `int` compare, one tuple compare over two ints, one `QString` line. No lock, wait, log or render-path allocation |
| platform | Qt 5.15 + MSVC | plain `int` compares, `std::tie`/tuple `operator==` (`<tuple>`, C++11), and `QStringLiteral(...).arg(int)`; no Qt6-only API |

Prerequisites confirmed before editing: the field is declared (`include/DawProjectInterchange.h:327`),
the test target exists (`ctest -N -R '^DawProjectInterchangeRoundTripTest$'` → `Test #449`, one test),
the build tree is configured and `zene` is built.

## Commands and results (copied from the logs in the run's log folder)

RED — product at the base revision, test added:

```
cmake --build build --target DawProjectInterchangeRoundTripTest -j4
  > logs/build-1-red.log                      EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure
  > logs/test-1-red.log                       EXIT=8
```

`logs/test-1-red.log:25`:

```
FAIL!  : DawProjectInterchangeRoundTripTest::theModelComparisonSeparatesSplitMapEvents()
         'split != authored' returned FALSE. (the model comparison ignored splitEvents: a model
         with three split tempo-map events compared equal to one with none)
```

GREEN — with the fix:

```
cmake --build build --target DawProjectInterchangeRoundTripTest -j4
  > logs/build-2-green.log                    EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure
  > logs/test-2-green.log                     EXIT=0   (100% tests passed out of 1)
cd build/tests && ./DawProjectInterchangeRoundTripTest theModelComparisonSeparatesSplitMapEvents
  > logs/test-3-green-single.log              EXIT=0
```

`logs/test-3-green-single.log`:
`PASS   : DawProjectInterchangeRoundTripTest::theModelComparisonSeparatesSplitMapEvents()` /
`Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 566ms`.

Family (`ctest -R DawProject`, the three registered DAWproject tests):

```
cd build/tests && ctest -R DawProject --output-on-failure
  > logs/test-4-family.log                    EXIT=8   (DawProjectDeflateImportTest "Not Run":
      "Unable to find executable .../build/tests/DawProjectDeflateImportTest" - that binary had
      never been built in this tree; not a regression from this change)
cmake --build build --target DawProjectDeflateImportTest zene -j4
  > logs/build-3-zene-deflate.log             EXIT=0
cd build/tests && ctest -R DawProject --output-on-failure
  > logs/test-5-family.log                    EXIT=0   (3/3 passed: 449, 450, 985)
```

### Step 4b — the test catches the bug, run against the base revision

The first cycle below was taken before the commit. After the complexity repair (fix item 3) the
product file changed, so the cycle was **re-run against the base revision** with the final code; that
second, authoritative pair is the one the manifest cites.

First cycle (superseded):

```
git diff -- src/core/DawProjectModel.cpp > logs/fix.patch   EXIT=0
git apply -R logs/fix.patch                                EXIT=0
cmake --build build --target DawProjectInterchangeRoundTripTest -j4
  > logs/build-4-red-proof.log              EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure
  > logs/test-6-red-proof.log               EXIT=8   (FAIL, line 25)
git apply logs/fix.patch                                   EXIT=0
cmake --build build --target DawProjectInterchangeRoundTripTest -j4
  > logs/build-5-green-proof.log            EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure -V
  > logs/test-7-green-proof.log             EXIT=0   (PASS, line 42)
```

Final cycle — the full product diff against the base commit `8e48d6bd3`, so the revert removes the
whole fix rather than the uncommitted part of it:

```
git diff 8e48d6bd3 -- src/core/DawProjectModel.cpp > logs/fix.patch    EXIT=0   (55 lines)
git apply -R logs/fix.patch                                            EXIT=0
cmake --build build --target DawProjectInterchangeRoundTripTest -j4
  > logs/build-7-red-final.log              EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure
  > logs/test-9-red-final.log               EXIT=8
git apply logs/fix.patch                                               EXIT=0
cmake --build build --target DawProjectInterchangeRoundTripTest zene -j4
  > logs/build-8-green-final.log            EXIT=0
cd build/tests && ctest -R '^DawProjectInterchangeRoundTripTest$' --output-on-failure -V
  > logs/test-10-green-final.log            EXIT=0
cd build/tests && ctest -R DawProject --output-on-failure
  > logs/test-11-family-final.log           EXIT=0   (3/3 passed: 449, 450, 985)
```

`logs/test-9-red-final.log:27`:
`FAIL!  : ...theModelComparisonSeparatesSplitMapEvents() 'split != authored' returned FALSE. (...)`
`logs/test-10-green-final.log:42`:
`449: PASS   : DawProjectInterchangeRoundTripTest::theModelComparisonSeparatesSplitMapEvents()`
`logs/test-10-green-final.log:96`: `449: Totals: 71 passed, 0 failed, 0 skipped, 0 blacklisted, 1130ms`

`zene` was rebuilt with the final fix (`logs/build-8-green-final.log`, EXIT=0), so the binary is
newer than the sources.

Gates:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
  > logs/feature-check-1.log                EXIT=0   (taken before the commit; with nothing
      committed the "new item in your files" comparison had no changed file to look at, so this
      run proves the six simple gates only)
  > logs/feature-check-2.log                EXIT=0   (after the commit and the complexity repair -
      this is the run that counts)
```

`logs/feature-check-2.log`:

```
feature-check kads-new-p21-124 (base 8e48d6bd3, 4 changed files)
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

`tools/dawproject-proof.sh` (the standalone proof tool, the only product caller of `operator==`) was
**not** run: this build tree has no `compile_commands.json`, and the script refuses with EXIT=2,
`dawproject-proof: could not read the project's flags from .../build/compile_commands.json`
(`logs/proof-tool-1.log`). The registered ctest above covers the same comparison.

## Files changed

- `src/core/DawProjectModel.cpp` — the fix (product).
- `tests/src/core/DawProjectInterchangeRoundTripTest.cpp` — the regression test (already registered).
- `docs/qwen-fixes-2026-10/cluster-new-p21-124.md` — this report.

Both product and test files are fork-authored and already registered (`tests/all-sources.txt:2075`
for the product file, `:3045` for the test); `tests/upstream-modifications.txt` does not apply
(neither file exists at the fork point `4e677cb6c6ab`).

## Other findings

- `DawProjectTrack::operator==` (`src/core/DawProjectModel.cpp:223`) omits `mixerChannelIndex`.
  Checked and deliberately not changed: `docs/DAWPROJECT-INTERCHANGE.md:219-221` documents it as the
  join key the session fills and `include/DawProjectInterchange.h:272-275` as "-1 when ... the model
  came from a file", so a session model and a file-read model of the same document always differ on
  it. Comparing it would make every session-to-file comparison fail; the exclusion is the contract.
- `tools/dawproject-proof.sh` cannot run in this worktree because `build/compile_commands.json` is
  absent (`CMAKE_EXPORT_COMPILE_COMMANDS` is off here). Environment, not a defect of this cluster.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Product diff against the base reverted (`git apply -R logs/fix.patch`, EXIT=0), rebuilt
  (`logs/build-7-red-final.log`, EXIT=0), `ctest` **EXIT=8** with
  `FAIL! ... 'split != authored' returned FALSE` (`logs/test-9-red-final.log:27`). Restored
  (`git apply logs/fix.patch`, EXIT=0), rebuilt test and `zene` (`logs/build-8-green-final.log`,
  EXIT=0), `ctest` **EXIT=0** with
  `449: PASS : ...theModelComparisonSeparatesSplitMapEvents()` (`logs/test-10-green-final.log:42`).
  The earlier cycle (`logs/test-6-red-proof.log` EXIT=8 / `logs/test-7-green-proof.log` EXIT=0) is
  the same measurement before the complexity repair.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It builds models from the
  file's own fixture and injects the counts it compares (`3`, `INT_MAX`, `0`); it reads no clock,
  opens no file, starts no thread and starts no engine. Repeated runs agree: RED at
  `logs/test-1-red.log` and `logs/test-9-red-final.log`, GREEN at `logs/test-3-green-single.log`,
  `logs/test-7-green-proof.log` and `logs/test-10-green-final.log`.
- **The fix is at the cause and complete: every caller and sibling was checked.**
  Caller: `DawProjectModel::operator==` has exactly one product caller,
  `tools/dawproject-roundtrip-proof.cpp:263` (`if (read == authored)`); its authored and read models
  both carry `splitEvents = 0`, so it still reports `MODEL EQUAL` (code reading - the tool could not
  be run here, see above; its failure mode is a non-zero exit that names the digest line, and no
  digest line moves for a zero count). Sibling: `dawProjectModelDigest`, the module's other
  comparison surface, now separates the field too (`src/core/DawProjectModel.cpp:320-329`), the
  invariant `tests/src/core/DawProjectInterchangeRoundTripTest.cpp:902` states, asserted again by the
  new test. Sibling: `DawProjectTrack::operator==`/`mixerChannelIndex` checked and left alone with
  the documented reason (Other findings). Sibling: the tuple fold in item 3 changes no result - the
  same two ints, the same exact equality, proven by the unchanged 71-test suite. No command family,
  no wire schema, no header declaration changed.
- **No collateral damage.** The reader and writer are untouched, so `.dawproject` and `.mmp` files
  load exactly as before; no limit or check was added, so no other caller can be newly rejected. The
  one behaviour that becomes stricter is `operator==` for models whose split count differs, which is
  the bug. Digests are byte-identical for every model with `splitEvents == 0`, which is every model
  any existing test or command produces (`DawProjectDeflateImportTest.cpp:390` still compares its
  two digests; `DawProjectInterchangeRoundTripTest` passes, `Totals: 71 passed, 0 failed`,
  `logs/test-10-green-final.log:96`; the DAWproject family is 3/3,
  `logs/test-11-family-final.log`).
- **Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The reverted run
  above is the evidence that the defect was present at the base revision.

## Self-check addendum: the pre-submit check

`submit_check.py` was run three times, in order:

- `logs/submit-check-1.log` — before the commit and the report: 5 FAILs, all of them the then-missing
  commit, clean tree, report file and Self-check section.
- `logs/submit-check-2.log` — after the first commit, EXIT=1: the complexity item quoted in fix item
  3 (`NEW: new function over target: ... operator == ... (CCN 11)`), which is what item 3 repairs.
- `logs/submit-check-3.log` — after the complexity repair and this report, **EXIT=0**:

```
PRE-SUBMIT CHECK for new-p21-124
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p21-124.md
  PASS  tests added or changed - tests/src/core/DawProjectInterchangeRoundTripTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

- `logs/submit-check-4.log` — the same check at commit `20277526bf`, the tree clean and the
  product code, test and gates unchanged from the run above: **EXIT=0**,
  `RESULT: PASS - submit` (the SHA and the empty `git status --porcelain` are in
  `logs/git-status-final.log`).

The five ASK items are answered above, in `## Self-check`.
