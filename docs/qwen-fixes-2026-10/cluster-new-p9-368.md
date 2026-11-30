FALSE-POSITIVE

# Cluster new-p9-368 — self-closing content with whitespace

Verdict: **FALSE-POSITIVE**. No product change was made, and none is needed: the
behaviour the finding says is missing is already there. `<song />` is refused
with the empty-element refusal and the caller's destination keeps its bytes, so
the interior walk never runs past a self-closed `<song>`.

## The finding's claim

`src/core/ProjectContainerEntries.cpp:302` (historical line 249) is

```cpp
if( tagEnd <= 0 || bytes.at( tagEnd - 1 ) == '/' )
```

The finding says "the self-closing check only looks for `/` immediately before
`>`. XML permits whitespace there, as in `<song />`", so the check "passes" for
`<song />` and the end-element walk "can choose the root's closing tag as the
splice point and insert sections outside `<song>`".

## Why the premise is false

XML 1.0 §3.1, production 44:
`EmptyElemTag ::= '<' Name (S Attribute)* S? '/>'`
(<https://www.stylusstudio.com/w3c/xml11/sec-starttags.htm>; the w3.org page
itself refused automated access). The optional whitespace `S?` sits **before**
the `'/>'` — `'/'` and `'>'` are adjacent in every well-formed empty-element
tag. In `<song />` the byte at `tagEnd - 1` is therefore already the slash, and
`bytes.at( tagEnd - 1 ) == '/'` is true. The finding's own example does not
exhibit the condition the finding describes.

The only spelling that would put a whitespace byte immediately before the `>`,
`<song / >`, is not well-formed XML at all. It is refused by the DOM parse in
`openDocument()` (`src/core/ProjectContainerEntries.cpp:85`), which both callers
run before `locateContentInterior()` — reassembly at
`src/core/ProjectContainerEntries.cpp:614`→`:627`, derivation at `:545`→`:581`.
The byte check is therefore unreachable for that spelling.

## Measurement, on unmodified product code

At measurement time `git status --short` listed only
`M tests/src/core/ProjectContainerEntriesTest.cpp` — no product file was edited
at any point in this session (`git diff -- src include plugins` is 0 bytes, see
the command table).

A temporary probe slot drove `projectcontainer::reassembleContainerDocument()`
with a skeleton carrying an indexed `<z:section>` and each spelling of the
content element, then `deriveContainerEntries()` on a document carrying
`<song />`. Output, verbatim from
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-368.r1/logs/probe-1.log`:

```
REASSEMBLE [<song/>]    ok=0 error=[the <song> element is empty, so there is no interior to place sections into] document=[untouched]
REASSEMBLE [<song />]   ok=0 error=[the <song> element is empty, so there is no interior to place sections into] document=[untouched]
REASSEMBLE [<song\t/>]  ok=0 error=[the <song> element is empty, so there is no interior to place sections into] document=[untouched]
REASSEMBLE [<song\n/>]  ok=0 error=[the <song> element is empty, so there is no interior to place sections into] document=[untouched]
REASSEMBLE [<song / >]  ok=0 error=[Expected '>', but got ' '.]
DERIVE      [<song />]  ok=0 error=[the index names 1 sections but the document carries 0 children of <song> the index would remove - index and document disagree, so nothing is derived]
```

Every spelling is refused, the destination stays `untouched`, and no section is
spliced outside `<song>`. The probe slot was removed before the commit; the
committed diff contains no probe.

The check is the only self-closing test in the tree: `findStartTagEnd()` has one
caller (`:301`), and searching the worktree for `isSelfClosing` and for a `"/>"` test in
`src/core` finds no sibling implementation. The related
`bytes.at( tagEnd - 1 ) == '/'` question that IS real — a `/` inside a quoted
attribute value — was fixed separately in cluster new-p10-305-port
(`docs/qwen-fixes-2026-10/cluster-new-p10-305-port.md`).

## Tests added (contract pins; they pass on unmodified product code)

- `tests/src/core/ProjectContainerEntriesTest.cpp:525`
  `reassemblingRefusesSelfClosingContentWhicheverWhitespacePrecedesTheSlash()` —
  `<song/>`, `<song />`, `<song\t/>` and `<song\n/>` are each refused as empty
  with the destination untouched, so the interior walk cannot run past a
  self-closed `<song>`.
- `tests/src/core/ProjectContainerEntriesTest.cpp:550`
  `reassemblingRefusesWhitespaceBetweenTheSlashAndTheGreaterThan()` — the
  malformed `<song / >` spelling is refused by the parse, not by the
  empty-element statement (asserted as `!error.contains("element is empty")`, so
  Qt's own wording is not pinned).
- `tests/src/core/ProjectContainerEntriesTest.cpp:568`
  `reassemblingAcceptsWhitespaceBeforeANonEmptyContentStartTagEnd()` — control:
  `<song >` still opens the element and the derived entries still reassemble
  byte-identically. Skipping whitespace back over a real start tag must not turn
  it into an empty one.
- the fixture both reassembly slots share,
  `tests/src/core/ProjectContainerEntriesTest.cpp:109`
  `entriesAroundContentTag()`.

These are the executable form of the verdict: they pass without any product
change, which is exactly what a false positive looks like (see Self-check 1).

The test file was at 439 code lines and the additions first took it to 511, past
Gate 7's 500-line limit; that is why the first committed shape failed
`file-length` (row 16). The three slots now share one fixture helper and the file
measures **494 code lines** (rows 19–20), so Gate 7 has no item in it.

## Commands and exit codes

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-368.r1/logs`;
`WT` = this worktree. Every command was run without a pipe so the recorded code
is the command's own.

| # | Working dir | Command | EXIT |
| --- | --- | --- | ---: |
| 1 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-1-red.log 2>&1` | 0 |
| 2 | `WT/build/tests` | `ctest -R ProjectContainerEntriesTest --output-on-failure > LOGS/test-1-red.log 2>&1` | 0 — the new test PASSES with no product change; the finding does not reproduce |
| 3 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-2-contract.log 2>&1` | 0 |
| 4 | `WT/build/tests` | `ctest -R ProjectContainerEntriesTest --output-on-failure > LOGS/test-2-contract.log 2>&1` | 8 — my own first draft of the `<song / >` slot asserted the wrong message (`error` carries the Qt parser text, not the generic one); corrected in the next step |
| 5 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-3-contract.log 2>&1` | 0 |
| 6 | `WT/build/tests` | `ctest -R ProjectContainerEntriesTest --output-on-failure > LOGS/test-3-contract.log 2>&1` | 0 |
| 7 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-4-probe.log 2>&1 && cd build/tests && ./ProjectContainerEntriesTest zzProbe > LOGS/probe-1.log 2>&1` | 0 (probe output above; probe slot then deleted) |
| 8 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-5-final.log 2>&1` | 0 |
| 9 | `WT/build/tests` | `ctest -R ProjectContainer --output-on-failure > LOGS/test-5-family.log 2>&1` | 8 — three family binaries were not built in this tree (`Could not find executable: ProjectContainerTest`, `ProjectContainerSaveTest`, `ProjectContainerSaveAsGuiTest`), not test failures |
| 10 | `WT` | `cmake --build build --target ProjectContainerTest ProjectContainerSaveTest ProjectContainerSaveAsGuiTest -j4 > LOGS/build-6-family.log 2>&1` | 0 |
| 11 | `WT/build/tests` | `ctest -R ProjectContainer --output-on-failure > LOGS/test-6-family.log 2>&1` | 0 — 4/4: ProjectContainerTest, ProjectContainerEntriesTest, ProjectContainerSaveTest, ProjectContainerSaveAsGuiTest |
| 12 | `WT/build/tests` | `ctest -R '^ProjectContainerEntriesTest$' --output-on-failure --verbose > LOGS/test-7-final-verbose.log 2>&1` | 0 — `Totals: 25 passed, 0 failed, 0 skipped, 0 blacklisted` |
| 13 | `WT` | `FEATURE_CHECK_LOG_DIR=LOGS/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gates-1.log 2>&1` | 0 — but see the caveat below: the tree was uncommitted, so its changed-file set was truncated and the `file-length` PASS there is not trustworthy |
| 14 | `WT` | `git diff -- src include plugins > LOGS/fix.patch` | 0 (the file is 0 bytes: no product change exists to revert) |
| 15 | `WT` | `git apply -R LOGS/fix.patch` | 128 — `error: No valid patches in input (allow with "--allow-empty")` |
| 16 | — | `submit_check.py WT new-p9-368 > LOGS/submit-1.log 2>&1` | 1 — `FAIL gates (feature_check.py) - FAIL file-length NEW: new file over 500 lines: tests/src/core/ProjectContainerEntriesTest.cpp (511)`; fixed by sharing one fixture helper |
| 17 | `WT` | `cmake --build build --target ProjectContainerEntriesTest -j4 > LOGS/build-8-compact.log 2>&1` | 0 |
| 18 | `WT/build/tests` | `ctest -R '^ProjectContainerEntriesTest$' --output-on-failure --verbose > LOGS/test-8-compact.log 2>&1` | 0 — 25 passed, 0 failed, 0 skipped |
| 19 | `WT/build/tests` | `ctest -R ProjectContainer --output-on-failure > LOGS/test-9-family.log 2>&1` | 0 — 4/4 family tests |
| 20 | `WT` | `FEATURE_CHECK_LOG_DIR=LOGS/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT > LOGS/gates-2.log 2>&1` | 0 — every row PASS on the working tree that became this commit |
| 21 | `WT` | same command after the commit, clean tree, `> LOGS/gates-3.log 2>&1` | 0 — same eight rows PASS, `2 changed files` |
| 22 | `WT` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py WT new-p9-368 > LOGS/submit-2.log 2>&1` | 0 — `RESULT: PASS - submit` |

Gate table (row 21, `LOGS/gates-3.log` — committed, clean tree):

```
feature-check kads-new-p9-368 (base 34b5e30a2, 2 changed files)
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

`LOGS/gates/file-length.log` from that run lists only
`ScriptBindings.cpp (927)`, `ScriptEngine.cpp (657)`, `Vst3Host.cpp (649)` and
`AudioPorts.h (644)` over the limit and ends `PASS (check mode: no regressions)`.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES
   with it (exit codes)."** There is no product change, so there is nothing to
   revert — that is the verdict, not a skipped step. Rows 14–15 show it
   mechanically: `git diff -- src include plugins` is 0 bytes and `git apply -R`
   exits 128 with "No valid patches in input". The evidence runs the other way
   and is stronger for a false positive: with the product code at its committed
   state, rows 2, 6, 12 and 18 show the contract tests **PASS** (exit 0), and
   row 7's probe prints the refusal messages for `<song/>`, `<song />`,
   `<song\t/>` and `<song\n/>`. A test that failed here would mean the finding is
   real; it does not.
2. **Determinism.** The tests are pure byte-in/byte-out calls into
   `projectcontainer::reassembleContainerDocument()` /
   `deriveContainerEntries()` with literal fixtures: no clock, no sleep, no
   thread, no I/O, no random ordering. The only environmental input is Qt's own
   XML parser, and the one parser-wording-sensitive assertion is expressed as
   `!error.contains("element is empty")` rather than a pinned message.
3. **Cause and completeness.** The self-closing test is `:302` inside
   `walkToContentStart()` (`:289`); `findStartTagEnd()` (`:221`) has exactly one
   caller (`:301`), and the tree has no second self-closing check
   (`isSelfClosing` and `"/>"` searches in `src/core` are empty). Both entries
   into `locateContentInterior()` (`:367`) — derivation at `:581` and reassembly
   at `:627` — were measured: derivation refuses a document carrying `<song />`
   ("the index names 1 sections but the document carries 0 children"), and
   reassembly refuses every legal spelling.
4. **No collateral damage.** No behaviour changed, so old projects and saved
   data load exactly as before. The control slot (`:568`) is the guard against
   the *suggested* fix being applied later: skipping whitespace back from the
   `'>'` must not reclassify a real start tag such as `<song >` as empty, and
   that slot proves `<song >` still round-trips byte-identically. The family run
   (row 19, exit 0) shows `ProjectContainerTest`, `ProjectContainerSaveTest` and
   `ProjectContainerSaveAsGuiTest` unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** `src/core/ProjectContainerEntries.cpp:302`
   tests the byte immediately before the tag's `'>'`, and XML 1.0 §3.1
   production 44 keeps `'/'` and `'>'` adjacent in `EmptyElemTag`, so the test
   is exactly the empty-element rule; `:85`→`:614` shows the DOM parse precedes
   the byte check, so the malformed gap spelling cannot reach it. The intended
   contract is stated on the function itself
   (`src/core/ProjectContainerEntries.cpp:277-280`): "a self-closed content
   element has no interior to splice sections into ... so it is refused by that
   statement".

## Other findings

- **Gate 4/gate 7 helper bug in `feature_check.py` (read-only observation, code
  not in this worktree).** The gate builds its changed-file set from
  `git status --porcelain` after `.stdout.strip()`, then slices each line `l[3:]`.
  On an uncommitted working tree the strip removes the leading space of the
  FIRST porcelain line, so ` M tests/...` becomes `M tests/...` and `l[3:]`
  yields `ests/...`. Its ratchet filter `item_file(l) in changed` then matches
  nothing and the row reports PASS while it should report NEW. Two measurements
  of it, both seen this session: row 13 (`LOGS/gates-1.log`, uncommitted,
  `file-length` PASS, and its header reads `1 changed files` for a one-file
  change) against row 16 (`LOGS/submit-1.log`, the same tree after commit,
  `file-length` FAIL, 511 lines); and row 20's header counting `3 changed files`
  for a two-file change, the extra entry being `ests/src/core/ProjectContainerEntriesTest.cpp`
  — the first porcelain line stripped of its status space before the `l[3:]`
  slice. Fixed nothing here — it is outside this worktree and outside this bug.
- `walkToContentStart()` (`src/core/ProjectContainerEntries.cpp:289`) matches the
  **first** element with the content element's name at **any depth**, while the
  DOM proves a **root child** of that name exists (`openDocument()`, `:108`). A
  document carrying an earlier nested element of the same name (e.g. a `<song>`
  inside `<head>`) would make the two parsers disagree about which element's
  interior is located. Not exercised by any test, not part of this finding, and
  not changed here — listed as an observation only, unverified.
