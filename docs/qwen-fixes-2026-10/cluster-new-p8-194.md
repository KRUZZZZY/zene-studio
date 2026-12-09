FIXED

# Cluster new-p8-194: ProjectInfo::setFields() bypasses validation

## Verdict evidence (REAL)
- Before the fix, `include/ProjectInfo.h:60` was `void setFields(...) { m_fields = fields; }` — a direct bulk
  assignment bypassing `setField()` (`src/core/ProjectInfo.cpp:82-88`), which rejects names not in
  `fieldNames()`, removes empty values, and truncates to `MaxFieldLength` (4096, `include/ProjectInfo.h:48`).
- `save()` (`src/core/ProjectInfo.cpp:101-111` pre-fix) writes only `fieldNames()`, so an unknown-only
  `setFields({"unknown":"x"})` made `shouldPersist()` true (non-empty `m_fields`, `include/ProjectInfo.h:77`)
  yet serialized as `<project-info/>`, losing the field on load; oversized values were saved untruncated.
- Only in-tree caller of `setFields` is the `project.metadata` undo pair in
  `src/core/ControlCommandsProjectInfo.cpp:138` (capturing `fields()` snapshots from the validated `setField`
  path at lines 131-135), so filtering inside `setFields` keeps that undo honest and changes no other caller.

## Fix
- `include/ProjectInfo.h:60-61`: `setFields` is now a declaration (moved out of line).
- `src/core/ProjectInfo.cpp:90-97`: `setFields` clears `m_fields` (not `clear()`, so the document type is
  untouched, preserving prior semantics) and routes every entry through `setField()` — unknown names dropped,
  empty values clear, values truncated to `MaxFieldLength`. Old projects load exactly as before (`load()` at
  `src/core/ProjectInfo.cpp:122-128` already used `setField` and is unchanged).
- No audio-thread, undo, or control-command changes: `project.metadata` still records one undo step via
  `setFields(before/after)`, now with validation applied on both directions.

## Regression test
`tests/src/core/ProjectStateTest.cpp:369-403` `setFieldsFiltersUnknownAndTruncates`: unknown-only bulk set
leaves fields empty and `shouldPersist()` false; oversized title truncated to 4096, unknown/empty dropped,
known value kept, saved XML contains no unknown attribute and truncated title; bulk replace preserves the
document type. Deterministic, no timing/sleeps.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-194.r1/logs)
- RED build: `cmake --build build --target ProjectStateTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$?` -> EXIT=0
- RED run (from build/tests): `ctest -R '^ProjectStateTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` -> EXIT=8
  (`FAIL!: ProjectStateTest::setFieldsFiltersUnknownAndTruncates() 'info.fields().isEmpty()' returned FALSE` at tests/src/core/ProjectStateTest.cpp:376)
- GREEN build: `cmake --build build --target zene ProjectStateTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- GREEN run: `ctest -R '^ProjectStateTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- Proof the test catches the bug (fix.patch = product files only):
  - `git diff -- include/ProjectInfo.h src/core/ProjectInfo.cpp > .../logs/fix.patch` -> EXIT=0
  - `git apply -R .../logs/fix.patch` -> EXIT=0; rebuild `.../logs/build-3-reverse.log` -> EXIT=0; `ctest -R '^ProjectStateTest$' > .../logs/test-3-reverse-red.log` -> EXIT=8
  - `git apply .../logs/fix.patch` -> EXIT=0; rebuild `.../logs/build-4-reapplied.log` -> EXIT=0; `ctest -R '^ProjectStateTest$' > .../logs/test-4-reapplied-green.log` -> EXIT=0
- Sibling header includers: `cmake --build build --target ArrangingSpacerReferenceTest ControlSuccessPathsTest MasteringSequenceTest ArrangingCatchUpTest -j4 > .../logs/build-5-siblings.log` -> EXIT=0;
  `ctest -R '^(ArrangingSpacerReferenceTest|ControlSuccessPathsTest|MasteringSequenceTest|ArrangingCatchUpTest)$' > .../logs/test-5-siblings.log` -> EXIT=8.
  ArrangingSpacerReferenceTest (exercises `project.metadata`) Passed. The other three failed on unrelated
  environment issues visible in that log (built-in plugins not found, template/cache files could not be
  written under ~/.cache / ~/Documents/Zene Studio) — no ProjectInfo/setFields failure. See Other findings.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (RESULT: PASS, all 8 gates PASS).
- Completion check: see Self-check below.

## Self-check
- Regression fails without fix / passes with it: YES. Without product change (initial RED, and again via
  `git apply -R fix.patch`): ctest EXIT=8, `setFieldsFiltersUnknownAndTruncates() 'info.fields().isEmpty()'
  returned FALSE` (logs/test-1-red.log, logs/test-3-reverse-red.log). With fix (initial GREEN and after
  `git apply fix.patch`): ctest EXIT=0 (logs/test-2-green.log, logs/test-4-reapplied-green.log).
- Deterministic, no timing/sleeps/races: YES. The test (tests/src/core/ProjectStateTest.cpp:371-403) drives
  `ProjectInfo::setFields/setField/save` directly with fixed literal strings (including a fixed
  MaxFieldLength+10 'a' string); no clocks, sleeps, threads, or filesystem state beyond an in-memory QDomDocument.
- Fix at the cause, every caller/sibling checked: YES. fff grep for `setFields` found only the definition
  (include/ProjectInfo.h) and the undo pair at src/core/ControlCommandsProjectInfo.cpp:138, whose before/after
  snapshots come from the already-validated `setField` path (lines 131-135); delegating `setFields` to
  `setField` therefore keeps that caller consistent. Siblings `setField` (unchanged), `load()` (already routes
  through `setField`), `save()` and `shouldPersist()` were read and left unchanged. ArrangingSpacerReferenceTest,
  which drives `project.metadata`, Passed (logs/test-5-siblings.log).
- No collateral damage: YES. `load()` is untouched, so old projects load exactly as before; `setFields`
  truncation matches the existing `setField` limit (MaxFieldLength) that the only caller already imposed via
  `setField`, so no legitimate caller is rejected (unknown/empty/oversized inputs are normalized exactly as
  `setField` normalized them). Bulk replace still preserves the document type (asserted in the test).
- ALREADY-FIXED / FALSE-POSITIVE evidence: N/A — verdict is FIXED (real bug, evidence above).
- submit_check.py run before commit: EXIT=1 with FAILs only for "nothing committed since the base",
  "working tree clean", and "tests added or changed" (all pre-commit state, logs/submit-check-1.log);
  report and gates PASS. Re-run after commit below.
- submit_check post-commit: see final answer / log submit-check-2.log recorded in the commit message thread.

## Other findings
- Pre-existing environment failures in sibling tests (not caused by this change, no ProjectInfo assertion):
  ControlSuccessPathsTest (could not write controller template under ~/Documents/Zene Studio; QDir().mkpath
  failures), MasteringSequenceTest (mastering template could not be written under ~/.cache), and
  ArrangingCatchUpTest (same template write failure; tripleoscillator/amplifier plug-in not found). Evidence:
  logs/test-5-siblings.log. Left untouched per scope rules.
