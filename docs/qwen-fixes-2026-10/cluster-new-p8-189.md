FIXED

Cluster new-p8-189 — "Provenance loading claims sections whose header metadata it will discard"

## Verdict evidence

REAL, narrowed. `Section::load()` (`src/core/ProvenanceSection.cpp`, pre-fix lines 325-352)
checked `v` and the child entries but never the section element's own attributes; a claimed
section is then rewritten by `writeTo()` (`src/core/ProvenanceSection.cpp:393-443`), which
emits exactly `xmlns:z`, `seq` and `v`. Two sub-cases were real:

- an unknown header attribute (e.g. `future="x"`) was claimed and silently dropped on the
  next save;
- a mismatched, missing, noncanonical or overflowing header `seq` was claimed and changed
  on the next save.

The child-entry side was already strict (`hasOnlySupportedAttributes` at
`src/core/ProvenanceSection.cpp:194`, ascending `seq`), and the header `v` was already
checked, so only the header shape needed the same treatment. The contract is the one the
header states: "Adopt \a section's entries. Returns false - claiming NOTHING - unless the
section is exactly what this writer produces" (`include/ProvenanceSection.h:103-108`), and
`Song::restoreNamedSection` (`src/core/Song.cpp:2992-2998`) preserves a refused element
verbatim as unclaimed, so refusal is the append-only outcome the finding asks for
("preserve the whole section when it does not match").

One part of the finding's fix shape was not adopted as written: "require its `seq` to match
the highest child sequence" unconditionally would reject the legacy header. The first
writer (commit `2f1258dbbc`) already emitted `v` and `seq`, but the loader has always
accepted an absent `v` ("version 1 (or absent)", `include/ProvenanceSection.h:104`), and
`writeTo` always re-emits `v` — so an absent-`v` header was already normalised on resave
before this fix. The fix keeps that legacy shape claimable (absent `v`, matching `seq`)
and refuses only the attributes/values `writeTo` would silently drop or change, plus a
`xmlns:z` bound to a different URI (the D4b lesson: a wrong binding is exactly what a
rewrite would change). A header with no `seq` at all is refused, since `writeTo` always
writes one.

## Fix

`headerMatchesWriter(section, highest)` (`src/core/ProvenanceSection.cpp`) is called from
`Section::load()` after the entries parse and before anything is claimed. It requires:

- every attribute on the section to be one `writeTo` emits (`v`, `seq`, or the
  `xmlns:z` binding);
- the `xmlns:z` binding, when present, to be the writer's URI
  (`documentIndexNamespaceUri()`, `src/core/DocumentIndex.cpp:215-218`);
- `seq` to be present, parse as a `quint64`, and equal the canonical spelling of the
  highest child `seq` (`QString::number(highest)`), mirroring the entry-side rule
  (`seqText != QString::number(seq)` refused at line 223 pre-fix).

On failure `load()` returns false claiming nothing; `Song::restoreNamedSection` then
captures the element verbatim as unclaimed (`captureUnclaimed`, `src/core/Song.cpp:2277-2280`)
and the next save re-emits it byte-for-byte, exactly like a future version or a foreign
child. No product behaviour outside this shape changes: every section this writer produces
passes (`ProvenanceSectionTest` round-trips and `ProvenanceVersionTest` pass unchanged),
and the legacy absent-`v` header still loads.

Scoped sibling check: `loadLanesSection` (`src/core/Song.cpp:2903-2931`) has the same
loose pattern (checks only `v="1"`). It is out of scope for this finding; noted under
"Other findings" rather than fixed here. The header check lives in `headerMatchesWriter`
rather than inline in `load()` because the inline form pushed `Section::load` to CCN 13
(gate: `complexity` FAIL in `gates-2.log`); the helper keeps `load` within the target.

## Regression test

`ProvenanceSectionTest::aSectionWithAForeignOrMismatchedHeaderIsPreservedWhenTheProjectIsResaved`
(`tests/src/core/ProvenanceSectionTest.cpp`), one slot with six refused headers plus a
load+resave preservation leg plus a legacy-header control:

- foreign `future="x"` with a differently bound `xmlns:z` — claimed pre-fix, dropped by
  `writeTo`;
- mismatched `seq="9"` — claimed pre-fix, rewritten to the child's `1`;
- absent `seq`; noncanonical `seq="01"` (the entry side already refuses `01`);
  overflowing `seq="18446744073709551616"`;
- differently bound `xmlns:z` alone.

Each refused header must leave the in-memory section untouched (the established refusal
contract), the foreign-header project must round-trip through `loadProject`/`saveProjectFile`
with `future="x"` and the foreign binding intact, and a legacy header (no `v`, no
`xmlns:z`, matching `seq`) must still be adopted. Deterministic: literal XML, no clock,
no threads, no timing.

RED (product fix reverted, test present): the new slot FAILs at the first foreign header —
`'!provenance::Section::instance().load(...)' returned FALSE` — while the other 14 slots
pass. GREEN (fix applied): all slots pass, and the wider family
(`ProvenanceSectionTest`, `ProvenanceVersionTest`) passes 2/2.

## Commands (EXIT codes copied from the logs)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-189.r1/logs/`.

- `cmake --build build --target ProvenanceSectionTest -j4` → `build-1.log`, EXIT=0
- `ctest -R ProvenanceSectionTest --output-on-failure` (from `build/tests`) → `test-1.log`,
  EXIT=8 — RED: 14 passed, 1 failed (the new slot).
- `cmake --build build --target ProvenanceSectionTest ProvenanceVersionTest zene -j4` →
  `build-3.log`, EXIT=0 (an earlier build-2 attempt failed on a `QLatin1String(QString)`
  conversion, fixed before this run).
- `ctest -R Provenance --output-on-failure` → `test-2.log`, EXIT=0 — 2/2 passed.
- `ctest -R 'DocumentSections|DocumentIndex' --output-on-failure` → `test-4.log`,
  EXIT=0 — 2/2 passed (after building the two targets, `build-6.log`, EXIT=0; the first
  `test-3.log` run was EXIT=8 because the binaries had never been built in this worktree).
- `git diff -- src/core/ProvenanceSection.cpp > fix.patch && git apply -R fix.patch` →
  REVERT_EXIT=0; rebuild `build-4.log` EXIT=0; `ctest -R ProvenanceSectionTest` →
  `test-red.log`, EXIT=8 (new slot FAILs without the fix);
  `git apply fix.patch` → APPLY_EXIT=0; rebuild `build-5.log` EXIT=0;
  `ctest -R Provenance` → `test-green.log`, EXIT=0.
- Gates: `python3 feature_check.py <worktree>` → `gates-1.log`, EXIT=1 (file-length NEW on
  the test file, 514 code lines); the test slot was trimmed (same assertions, denser
  formatting of inherited helpers only) to 510, then a single-file re-anchor recorded it:
  `bash tests/file-length-gate.sh --reanchor-file tests/src/core/ProvenanceSectionTest.cpp "<reason>"`
  → `reanchor.log`, EXIT=0 (path `none -> 510`). The intermediate complexity FAIL
  (`Section::load` CCN 13, `gates-2.log`) was fixed by folding the header check into
  `headerMatchesWriter`; final gates → `gates-4.log`, EXIT=0, all 9 rows PASS.
- Final red/green on the committed code: revert the product patch (from base `8e48d6bd3`)
  → rebuild `build-12.log` EXIT=0 → `test-red-final.log` EXIT=8 (new slot FAILs, 14 pass);
  reapply → APPLY_EXIT=0 → rebuild `build-13.log` EXIT=0 → `test-green-final.log` EXIT=0
  (2/2 passed). `git status --short` clean at that point (STATUS_EXIT=0).

Commits on `bugs/qwen-new-p8-189`: product fix + test (`7ac7bdcb61b8…`), header-check
helper refactor (`565fe41d7233…`), length re-anchor (`499318fedf33…`), this report.

## Self-check

- Commit recorded in this report matches `git rev-parse HEAD` at writing time; product
  code is unchanged since the last green run (`git status --short` was clean empty;
  the only later change is this report file itself).
- FAILS without the fix / PASSES with it: on the final committed code, reverting
  `src/core/ProvenanceSection.cpp` alone (`git apply -R fix-final.patch`, REVERT_EXIT=0)
  and rebuilding (`build-12.log`, EXIT=0) makes the new slot FAIL (`test-red-final.log`,
  ctest EXIT=8, "14 passed, 1 failed"); reapplying (`git apply`, APPLY_EXIT=0), rebuilding
  (`build-13.log`, EXIT=0) and rerunning the family (`test-green-final.log`, EXIT=0,
  "100% tests passed out of 2") passes. The intermediate proofs (`test-red.log`/
  `test-green.log`, `test-red2.log``/`test-green2.log`) show the same pair.
- Deterministic: the slot parses literal XML strings into `QDomDocument` and drives
  `Section::load`/`loadProject`/`saveProjectFile` on temp files; no clock values are
  asserted (the one-fill `at`/digests in the fixtures are fixed literals), no sleeps,
  no threads, no timing. Same pattern as the neighbouring refusal slots.
- At the cause, complete: the claim decision is `Section::load`'s alone; its only
  caller is `Song::restoreNamedSection` (`src/core/Song.cpp:2994`), which already
  preserves a refused element verbatim, so no caller change was needed. Siblings
  checked: the entry schema (`parseChange`), the version gate (v="1"/"2"/absent),
  the exhausted-sequence refusal and `parseEntries` ascending order are unchanged and
  still pass; `loadLanesSection` and `scenesSectionDims` share the loose pattern but
  are outside this finding (listed under Other findings, not silently fixed).
- No collateral damage: every section this writer produces still loads (the unchanged
  round-trip slots plus `ProvenanceVersionTest` 2/2, `test-green-final.log` EXIT=0),
  and the legacy absent-`v` header is still adopted (the slot's control leg). The new
  check refuses only shapes no writer emits; nothing already saved by this build or
  the first writer can trip it, since both always write `seq` = highest child and no
  other header attribute (the sole exception, a pre-`seq` hand-made header, was never
  written by any build and is now preserved verbatim instead of rewritten).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable — verdict is FIXED, with the
  before-evidence at `src/core/ProvenanceSection.cpp` pre-fix lines 325-352 (no header
  attribute or `seq` check) quoted above.
- Registration gates pass (`gates-4.log`: `fork-sources` and `all-sources-reproduce` PASS);
  no new product file, no changed header declaration, so no manifest updates are owed.
  The test file is already registered (`tests/fork-sources.txt:3050`).
- No realtime impact: the change is load/save-time DOM validation on the UI thread
  (`Section::load` is called from `Song::restoreNamedSection` during project load);
  nothing allocates on the audio thread, and no control command was added.
- No undo impact: refusing a section keeps it unclaimed and verbatim; the journal's
  undo behaviour is untouched (`ProvenanceSectionTest` undo-adjacent slots pass).
- Provenance proof manifest: `logs/proof.json` names commit `499318fedf33…` with a
  `regression-test` artifact (`red_exit` 8, `green_exit` 0) at writing time.
- Not verified here: no run on MSVC/Qt5 hosted CI (the code uses only QtCore DOM APIs
  already used in the same function). The `xmlns:z` on the section is read via
  `attribute()` with namespace processing off, the same literal matching the rest of
  this file uses.

## Other findings

- `loadLanesSection` (`src/core/Song.cpp:2903-2931`) claims a `<z:lanes>` section checking
  only `v="1"`; a foreign attribute on that header would be dropped by its writer the
  same way. Out of scope for new-p8-189; same helper shape would fix it.
- `scenesSectionDims` (`src/core/SessionModelPrivate.h:211-233`) likewise checks `v` and
  the two dimensions but not unknown attributes on `<z:scenes>`. Out of scope here.
