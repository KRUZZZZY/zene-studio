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
- `src/core/ProjectInfo.cpp:90-98`: `setFields` first copies the input (`const auto input = fields;`, line 95),
  then clears `m_fields` (not `clear()`, so the document type is untouched, preserving prior semantics) and
  routes every entry through `setField()` — unknown names dropped, empty values clear, values truncated to
  `MaxFieldLength`. The copy is load-bearing (round-2 QA correction, commit `d00a06896`): the argument may
  alias `m_fields` itself via `info.setFields(info.fields())`, and clearing `m_fields` before iterating the
  aliased argument would silently erase all metadata. Old projects load exactly as before (`load()` already
  used `setField` and is unchanged).
- No audio-thread, undo, or control-command changes: `project.metadata` still records one undo step via
  `setFields(before/after)`, now with validation applied on both directions.

## Regression test
`tests/src/core/ProjectStateTest.cpp:369-406` `setFieldsFiltersUnknownAndTruncates`: unknown-only bulk set
leaves fields empty and `shouldPersist()` false; oversized title truncated to 4096, unknown/empty dropped,
known value kept; self-assignment `info.setFields(info.fields())` (lines 388-390) retains album and the
truncated title; saved XML contains no unknown attribute and truncated title; bulk replace preserves the
document type. Deterministic, no timing/sleeps.

## Round 2 (aliasing QA correction) commands and EXIT codes (logs in .../runs/new-p8-194.r2/logs)
Round 1's intermediate `setFields` cleared `m_fields` then iterated the argument; `setFields(info.fields())`
therefore cleared its own input (data loss). QA commit `d00a06896` preserves the input first; this round
re-verified both defects from scratch:
- Current HEAD green: `cmake --build build --target zene ProjectStateTest -j4 > .../r2/logs/build-1-green-current.log` -> EXIT=0;
  `ctest -R '^ProjectStateTest$' > .../r2/logs/test-1-green-current.log` (from build/tests) -> EXIT=0
- Alias RED: removed only the input-copy line (saved as `.../r2/logs/alias-revert.patch`, EXIT=0), rebuilt
  (`build-2-alias-red.log` EXIT=0), `ctest -R '^ProjectStateTest$' > .../r2/logs/test-2-alias-red.log` -> EXIT=8
  (`FAIL! ... Compared values are not the same Actual (info.field("album")): "" Expected "Keep" Loc: ProjectStateTest.cpp(389)`);
  restored with `git apply -R alias-revert.patch` -> EXIT=0
- Full 4b proof vs base `8e48d6bd35`: `git diff 8e48d6bd35 HEAD -- include/ProjectInfo.h src/core/ProjectInfo.cpp > .../r2/logs/fix.patch` -> EXIT=0;
  `git apply -R fix.patch` EXIT=0, rebuild `build-3-full-revert.log` EXIT=0,
  `ctest -R '^ProjectStateTest$' > test-3-full-revert-red.log` -> EXIT=8 (line 376, unknown-only fields not empty);
  `git apply fix.patch` EXIT=0, rebuild `build-4-reapplied.log` EXIT=0,
  `ctest -R '^ProjectStateTest$' > test-4-reapplied-green.log` -> EXIT=0
- Sibling: `cmake --build build --target ArrangingSpacerReferenceTest > build-5-sibling.log` EXIT=0;
  `ctest -R '^ArrangingSpacerReferenceTest$' > test-5-sibling.log` EXIT=0
- Gates: `feature_check.py` -> EXIT=0, RESULT PASS (`feature-check-1.log`, r2)
- Completion check r2: see Self-check below (`submit-check-*.log`, r2). The pre-existing untracked `Testing/`
  directory noted by QA was already absent from this worktree (`git status` clean); nothing was moved this round.

## Round 1 commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-194.r1/logs)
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
- Regression FAILS without the fix / PASSES with it: YES, both directions and both defects. Full revert to
  base (`git apply -R fix.patch`, r2): ctest EXIT=8 at ProjectStateTest.cpp:376 (r2 test-3-full-revert-red.log);
  reapplied: EXIT=0 (r2 test-4-reapplied-green.log). Alias-only revert (input copy removed): EXIT=8 at
  ProjectStateTest.cpp:389, album cleared (r2 test-2-alias-red.log); with the copy: EXIT=0 (r2 test-1/test-4).
- Deterministic (no wall-clock/sleeps/races): YES. The test (tests/src/core/ProjectStateTest.cpp:371-406)
  drives `ProjectInfo::setFields/setField/save` directly with fixed literal strings (MaxFieldLength+10 'a'
  string, self-assignment via `info.fields()`); no clocks, sleeps, threads, or filesystem state beyond an
  in-memory QDomDocument. No test seam was needed.
- Fix at the cause, every caller/sibling checked: YES. fff grep for `setFields` found only the definition
  (include/ProjectInfo.h) and the undo pair at src/core/ControlCommandsProjectInfo.cpp:138, whose before/after
  snapshots come from the validated `setField` path (lines 131-135); delegating to `setField` plus copying the
  input before clearing keeps that caller and any aliasing caller consistent. Siblings `setField`, `load()`
  (already routes through `setField`), `save()`, `shouldPersist()` read and left unchanged.
  ArrangingSpacerReferenceTest (drives `project.metadata`) Passed this round (r2 test-5-sibling.log, EXIT=0).
- No collateral damage: YES. `load()` untouched, so old projects load exactly as before; truncation matches
  the existing `setField` MaxFieldLength limit the only caller already imposed, so no legitimate caller is
  rejected. The input copy makes `setFields(info.fields())` a retains-everything no-op instead of data loss;
  bulk replace still preserves the document type (asserted in the test).
- ALREADY-FIXED / FALSE-POSITIVE: N/A — verdict FIXED (real bug; evidence above).
- submit_check.py: run pre-commit in r2 (expected FAILs only for uncommitted state) and post-commit; results
  recorded in r2 logs submit-check-1.log / submit-check-2.log and in the session's final report. Gates
  (feature_check.py) EXIT=0 PASS in r2.

## Other findings
- Pre-existing environment failures in sibling tests (not caused by this change, no ProjectInfo assertion):
  ControlSuccessPathsTest (could not write controller template under ~/Documents/Zene Studio; QDir().mkpath
  failures), MasteringSequenceTest (mastering template could not be written under ~/.cache), and
  ArrangingCatchUpTest (same template write failure; tripleoscillator/amplifier plug-in not found). Evidence:
  logs/test-5-siblings.log. Left untouched per scope rules.
