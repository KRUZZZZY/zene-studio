FIXED

Cluster new-p8-189 — "Provenance loading claims sections whose header metadata it will discard"

## Verdict evidence

REAL. `Section::load()` (pre-fix `src/core/ProvenanceSection.cpp`, base `8e48d6bd35` lines
325-352) checked `v` and the child entries but never the section element's own attributes;
a claimed section is then rewritten by `writeTo()` (`src/core/ProvenanceSection.cpp:423-469`
in this branch), which emits exactly `xmlns:z`, `seq` and `v`. The child-entry side was
already strict (`hasOnlySupportedAttributes`), so only the header shape needed the same
treatment. The contract is the one the header states: "Adopt \a section's entries. Returns
false - claiming NOTHING - unless the section is exactly what this writer produces"
(`include/ProvenanceSection.h:103-108`), and `Song::restoreNamedSection`
(`src/core/Song.cpp:2992-2998`) preserves a refused element verbatim as unclaimed, so
refusal is the append-only outcome the finding asks for.

Round 1 added `headerMatchesWriter` but the reviewer found two surviving rewrite cases,
both closed here:

- a present empty namespace binding (`xmlns:z=""`) was accepted:
  `boundNamespace.isEmpty()` could not distinguish absent from present-empty. Now
  `headerNamespaceMatches` (`src/core/ProvenanceSection.cpp:317-321`) uses
  `hasAttribute`: absent passes, present must equal `documentIndexNamespaceUri()`.
- version headers the writer would change were accepted: the old gate refused only
  values outside `{"", "1", "2"}`, so `v="2"` with no `nested` entry (writeTo derives
  `"1"`), `v="1"`... with nested entries were already refused by `parseEntries`, and a
  present empty `v=""` (writeTo always writes `"1"` or `"2"`) was claimed and rewritten.
  Now `headerVersionMatches` (`:311-315`) requires a present `v` to equal the value
  writeTo derives from the parsed entries (anyNested ? "2" : "1"); absent `v` stays the
  legacy spelling and still loads.

## Fix

`headerRefused(section, parsed, highest)` (`src/core/ProvenanceSection.cpp:353-361`) is
called from `Section::load()` after the entries parse and before anything is claimed. It
requires, in small helpers so each stays within the complexity target:

- `headerVersionMatches`: absent `v`, or present `v` equal to writeTo's derived value;
- `headerNamespaceMatches`: absent `xmlns:z`, or present and equal to the writer's URI
  (`documentIndexNamespaceUri()`, `src/core/DocumentIndex.cpp:215-218`);
- `headerSeqMatches`: `seq` present, parses as `quint64`, and equals the canonical
  spelling of the highest child `seq` (`QString::number(highest)`);
- `headerAttributesSupported`: every attribute is one writeTo emits (`v`, `seq`,
  `xmlns:z`);
- plus the pre-existing empty-section and exhausted-sequence refusals, folded into the
  same predicate (the round-1 inline form pushed `Section::load` to CCN 13; the helper
  split keeps every new function at CCN <= 10 — `gates-1.log` showed CCN 12/11 before,
  `gates-4.log` PASS after).

On failure `load()` returns false claiming nothing; `Song::restoreNamedSection` captures
the element verbatim as unclaimed (`src/core/Song.cpp:2277-2280`) and the next save
re-emits it byte-for-byte, exactly like a future version or a foreign child. Every
section this writer produces still loads (both provenance suites pass unchanged), and
the legacy absent-`v`/absent-binding header still loads.

Scoped sibling check: `loadLanesSection` (`src/core/Song.cpp:2903-2931`) has the same
loose pattern (checks only `v="1"`). It is out of scope for this finding; noted under
"Other findings" rather than fixed here.

## Regression test

`ProvenanceVersionTest::aSectionWithAForeignOrMismatchedHeaderIsPreservedWhenTheProjectIsResaved`
(`tests/src/core/ProvenanceVersionTest.cpp`). Round 1 placed this slot in
`ProvenanceSectionTest.cpp`, taking it to 510 code lines, and the attempt re-anchored the
file-length baseline. The reviewer sent that back as a weakened check. This round moves
the slot — every original assertion retained verbatim — into `ProvenanceVersionTest.cpp`
(the version/section test file, already registered), restoring `ProvenanceSectionTest.cpp`
to its inherited 465 code lines and `tests/file-length-baseline.tsv` to its base contents
(the 510 entry removed; `git diff 8e48d6bd35 -- tests/file-length-baseline.tsv` is empty).
The slot now also covers the two reviewer cases (present-empty `xmlns:z=""`, derived-
version mismatches `v="2"` without nested and `v=""`), for nine refused headers total,
plus the load+resave preservation leg and the legacy-header control. Deterministic:
literal XML, no clock, no threads, no timing.

RED (round-2 product change reverted, test present): the new slot FAILs at the
present-empty binding case — `'!load(...)' returned FALSE` — while the other six slots
pass. GREEN: all slots pass, and `ctest -R Provenance` passes 2/2.

## Commands (EXIT codes copied from the logs)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-189.r2/logs/`.

- `cmake --build build --target ProvenanceSectionTest ProvenanceVersionTest -j4` →
  `build-1.log`, EXIT=0
- `ctest -R ProvenanceVersionTest --output-on-failure` (from `build/tests`) → `test-1.log`,
  EXIT=8 — RED on the round-1 product code: "6 passed, 1 failed" (the moved slot).
- `cmake --build build --target ProvenanceSectionTest ProvenanceVersionTest zene -j4` →
  `build-2.log`, EXIT=0; `ctest -R Provenance` → `test-2.log`, EXIT=0 — 2/2 passed.
- `git diff -- src/core/ProvenanceSection.cpp > fix.patch && git apply -R fix.patch` →
  REVERT_EXIT=0; rebuild `build-3.log` EXIT=0; `ctest -R ProvenanceVersionTest` →
  `test-red.log`, EXIT=8 (new slot FAILs without the round-2 fix);
  `git apply fix.patch` → APPLY_EXIT=0; rebuild `build-4.log` EXIT=0;
  `ctest -R Provenance` → `test-green.log`, EXIT=0.
- Gates: `python3 feature_check.py <worktree>` → `gates-1.log`, EXIT=1 (complexity NEW:
  `headerMatchesWriter` CCN 12, `Section::load` CCN 11; file-length PASS — the restored
  baseline works). After splitting the header check into helpers and folding the
  refusal predicate: `gates-2.log` EXIT=1 (`Section::load` CCN 11), `gates-3.log` EXIT=1
  (still CCN 11 — the `||` chain counts the same), final `gates-4.log` EXIT=0, all 9 rows
  PASS. No baseline, limit or gate was changed by this round; the only baseline change
  is the removal of the round-1 entry, restoring the base file byte-for-byte.
- Final red/green on the committed code (commit `e5aaaf382b41`): product patch from
  round-1 commit `9db0ebcbe8` reverted → rebuild `build-8.log` EXIT=0 →
  `test-red-final.log` EXIT=8 ("6 passed, 1 failed"); reapplied (APPLY_EXIT=0) → rebuild
  `build-9.log` EXIT=0 → `test-green-final.log` EXIT=0 ("100% tests passed out of 2").
  `git status --short` clean at that point (STATUS_EXIT=0).

Commits on `bugs/qwen-new-p8-189`: round 1 (`7ac7bdcb61b8` fix+test, `565fe41d7233`
helper refactor, `499318fedf33` length re-anchor, `9db0ebcbe833` report); round 2
(`e5aaaf382b41` present-binding/derived-version fix + test move + baseline restore).
Qt 5, Windows and macOS builds were not run on this Linux machine; the code uses only
QtCore DOM APIs already used in the same function.

## Self-check

- Commit recorded in this report matches `git rev-parse HEAD` at writing time; product
  code is unchanged since the last green run (`git status --short` was clean empty;
  the only later change is this report file itself).
- Registration gates pass (`gates-4.log`: `fork-sources` and `all-sources-reproduce`
  PASS); no new product file, no changed header declaration, so no manifest updates are
  owed. `ProvenanceVersionTest.cpp` is already registered (`tests/CMakeLists.txt:1337`).
- No realtime impact: the change is load/save-time DOM validation on the UI thread
  (`Section::load` is called from `Song::restoreNamedSection` during project load);
  nothing allocates on the audio thread, and no control command was added.
- No undo impact: refusing a section keeps it unclaimed and verbatim; the journal's
  undo behaviour is untouched (the unchanged `ProvenanceSectionTest` slots pass).
- FAILS without the fix / PASSES with it: on the final committed code, reverting the
  round-2 product change (`git apply -R fix-final.patch`, REVERT_EXIT=0) and rebuilding
  (`build-8.log`, EXIT=0) makes the new slot FAIL (`test-red-final.log`, ctest EXIT=8,
  "6 passed, 1 failed"); reapplying (`git apply`, APPLY_EXIT=0), rebuilding
  (`build-9.log`, EXIT=0) and rerunning the family (`test-green-final.log`, EXIT=0,
  "100% tests passed out of 2") passes. The intermediate proofs (`test-red.log`/
  `test-green.log`) show the same pair.
- Deterministic: the slot parses literal XML strings into `QDomDocument` and drives
  `Section::load`/`loadProject`/`saveProjectFile` on temp files; the `at`/digest values
  in the fixtures are fixed literals, no clock values are asserted, no sleeps, no
  threads. Same pattern as the neighbouring refusal slots.
- At the cause, complete: the claim decision is `Section::load`'s alone; its only
  caller is `Song::restoreNamedSection` (`src/core/Song.cpp:2994`), which already
  preserves a refused element verbatim, so no caller change was needed. Siblings
  checked: the entry schema (`parseChange`), the version gate (future versions still
  refused before parsing), `parseEntries` ascending order and the nested-in-v1 refusal
  are unchanged and still pass; the exhaustive header sweep now covers every attribute
  writeTo emits. `loadLanesSection` and `scenesSectionDims` share the loose pattern
  but are outside this finding (listed under Other findings).
- No collateral damage: every section this writer produces still loads (the unchanged
  round-trip slots plus both suites passing), and the legacy absent-`v`/absent-binding
  header is still adopted (the slot's control leg). The new refusals cover only shapes
  no writer emits; nothing already saved by this build or the first writer can trip
  them, since both always write `seq` = highest child, a derived `v`, and the correct
  binding or none (the pre-D4b writer put the binding on the root, not the section,
  so a section-level binding is absent there — still claimable). A present empty
  binding or a hand-made `v=""` was never written by any build and is now preserved
  verbatim instead of rewritten.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable — verdict is FIXED, with the
  before-evidence at `src/core/ProvenanceSection.cpp` base lines 325-352 (no header
  attribute or `seq` check) and the round-1 gaps at the submitted `9db0ebcbe8` lines
  313 (empty binding) and 355/455 (version values writeTo changes), quoted above.
- Provenance proof manifest: `logs/proof.json` names the round-2 commit
  `e5aaaf382b41…` with a `regression-test` artifact (`red_exit` 8, `green_exit` 0) at
  writing time.
- Not verified here: no run on MSVC/Qt5 hosted CI (the code uses only QtCore DOM APIs
  already used in the same function).

## Other findings

- `loadLanesSection` (`src/core/Song.cpp:2903-2931`) claims a `<z:lanes>` section checking
  only `v="1"`; a foreign attribute or a wrong binding on that header would be dropped
  or changed by its writer the same way. Out of scope for new-p8-189; same helper shape
  would fix it.
- `scenesSectionDims` (`src/core/SessionModelPrivate.h:211-233`) likewise checks `v` and
  the two dimensions but not unknown attributes on `<z:scenes>`. Out of scope here.
