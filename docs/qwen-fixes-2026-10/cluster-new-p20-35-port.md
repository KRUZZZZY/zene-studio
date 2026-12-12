FIXED

# cluster new-p20-35-port: Relinking bypasses the project asset reference limit

## Verdict evidence

REAL, reproduced RED before the fix (below).

- The limit: `MaxProjectAssetReferences = 10000` (`include/ControlProjectAssets.h:163`).
- The read side enforces it: `controlScanProjectAssets()` refuses a document with
  more than the cap (`src/core/ControlProjectAssets.cpp:521-527`, `ControlErrorKind::Refused`,
  whole-answer refusal, no partial list), and its walker stops counting past the cap
  (`src/core/ControlProjectAssets.cpp:247`).
- The write side did not: `controlRelinkProjectAsset()` read the document and ran
  `collectReferencesAndRewrite()` over every asset element with no reference count
  anywhere in the file, so a project the scan refused (10001+ references) could still
  be relinked and rewritten on disk.

## Fix

`src/core/ControlProjectAssetsRelink.cpp`:

- `countReferences()` (`:127-146`) counts references exactly as the scan's
  `collectReferences()` does — a matching asset element (`elementMatches()`) with a
  non-empty path attribute — and stops as soon as the count passes the cap (`:133`),
  mirroring the scan's early stop. No path resolution or stat work is added.
- `controlRelinkProjectAsset()` enforces the cap immediately after the bounded
  document read and before the rewrite walk (`:230-237`): more than
  `MaxProjectAssetReferences` references is a typed `Refused` naming the limit
  ("nothing was rewritten"), the same kind and bound the scan uses. The file is
  byte-identical afterwards. Dry runs are refused the same way (the count precedes
  `commitRelink()`), so a preview cannot claim a rewrite the real run would refuse.

Siblings checked, kept consistent:

- `project.relink` command (`src/core/ControlCommandsProjectArchive.cpp:397`) calls
  this engine function, so it inherits the bound for both dry and real runs; a refusal
  happens before the host records any undo step.
- `project.collect_media` / `collectProjectMediaInto()` scan through
  `controlHashProjectAssets()` first
  (`src/core/ControlCommandsCollectMedia.cpp:324`, `:366`), so they were already
  cap-bound; their per-file relink calls (`:120`) now see the same bound inside the
  engine and are unchanged for within-limit projects.
- The direct engine caller in `FreezeRegionRepairTest` (small project) is unaffected;
  its suite passes (below).
- `transplant::rebaseMedia()` (`src/core/ControlCommandsImportTracks.cpp:99-109`)
  also walks `kAssetElements`, but it rebases chosen track subtrees of an imported
  document in memory; it is not a relink of a project file to disk and is outside
  this finding. Not changed.

Boundary parity: the scan refuses only *more than* the cap, so exactly
`MaxProjectAssetReferences` references still relink (regression test below). No
caller that legitimately fits the bound is rejected; old projects at or under the
limit behave exactly as before.

## Regression tests

In `tests/src/core/ControlProjectArchiveTest.cpp` (helper
`writeManyReferenceProject()` at `:183`):

- `relinkRefusesAProjectOverTheReferenceLimit()` (`:1392`): a 10001-reference project
  (precondition asserted: the scan refuses it, `Refused`); `project.relink` and its
  dry run both refuse with `Refused` naming `10000`, and the project bytes are
  unchanged after each.
- `relinkAcceptsAProjectAtTheReferenceLimit()` (`:1437`): a 10000-reference project
  still relinks successfully (`replaced == 1`) — the negative control against an
  off-by-one rejection.

No sleeps, timing or races: the fixtures are generated files and the boundary is
exercised by construction. No skips were added.

## Commands and EXIT codes

Build/test logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-35-port.r2/logs/`:

- RED build: `cmake --build build --target ControlProjectArchiveTest -j4` → EXIT=0
  (`build-1-red.log`).
- RED run: `./ControlProjectArchiveTest relinkRefusesAProjectOverTheReferenceLimit
  relinkAcceptsAProjectAtTheReferenceLimit` (from `build/tests`) → EXIT=1
  (`test-1-red.log`): `FAIL! ... '!relinked.ok' returned FALSE. (a relink over the
  reference limit succeeded)`; the at-limit test passed.
- GREEN build: same target → EXIT=0 (`build-2-green.log`).
- GREEN run: same two tests → EXIT=0 (`test-2-green.log`, 4 passed).
- Revert proof (procedure 4b):
  `git diff -- src/core/ControlProjectAssetsRelink.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` → EXIT=0;
  rebuild → EXIT=0 (`build-3-reverted.log`);
  run → EXIT=1 (`test-3-reverted.log`);
  `git apply .../logs/fix.patch` → EXIT=0;
  rebuild → EXIT=0 (`build-4-restored.log`);
  run → EXIT=0 (`test-4-restored.log`).
- Whole family: `ctest -R ControlProjectArchiveTest --output-on-failure` (from
  `build/tests`) → EXIT=0 (`test-5-ctest-archive.log`, 1/1 passed; this binary also
  carries the `project.collect_media` tests).
- Sibling engine caller: build `FreezeRegionRepairTest` → EXIT=0
  (`build-5-freeze.log`); `ctest -R FreezeRegionRepairTest --output-on-failure` →
  EXIT=0 (`test-6-ctest-freeze.log`, 1/1 passed).
- Product build: `cmake --build build --target zene -j4` → EXIT=0 (`build-6-zene.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-35-port`
  → EXIT=0 (`gates-1.log`): all eight gates PASS, `RESULT: PASS` (complexity and
  file-length: no new item in the changed files).

## Self-check

- Regression test fails without the fix and passes with it: RED run EXIT=1
  (`test-1-red.log`, "a relink over the reference limit succeeded"); with the fix
  EXIT=0 (`test-2-green.log`); reverting only
  `src/core/ControlProjectAssetsRelink.cpp` via `fix.patch` reproduced EXIT=1
  (`test-3-reverted.log`) and re-applying it restored EXIT=0 (`test-4-restored.log`).
- Deterministic: no wall-clock timing, sleeps or races. The seam is construction —
  `writeManyReferenceProject()` generates exactly 10001 (and, for the negative
  control, exactly 10000) `<sampleclip>` references in a `QTemporaryDir`; the scan
  precondition on the same fixture proves the count independently of the relink.
- At the cause and complete: the missing check was in the relink engine itself, so
  the bound is enforced in `controlRelinkProjectAsset()`
  (`src/core/ControlProjectAssetsRelink.cpp:230-237`), covering both other callers
  (the `project.relink` command and `collectOne()`'s per-file relink) and the dry-run
  path; the scan-capped `collect_media` entry and the `FreezeRegionRepairTest`
  engine caller were checked and their suites pass.
- No collateral damage: the bound is the scan's existing one, refused only above
  10000 references; the at-limit test proves a 10000-reference project still relinks,
  and both full ctest families pass unchanged for within-limit projects. Old projects
  and saved data at or under the limit are unaffected (no format, serialiser or
  stored-value change).
- Realtime/audio thread: untouched. The change is a counting walk over a `QDomDocument`
  in the existing command-thread file-rewrite function; nothing was added to any
  process/render/play-handle path, and no allocation, lock, wait or log was added
  there. Local TSan was not run (not available on this box, per the brief); the added
  code touches only the caller-owned document on the calling thread and adds no
  shared state.
- Undo/commands: no new control command (the snapshot canary is untouched; gates
  pass). A refused relink returns before any byte is written and before the command
  layer records its undo step, so undo remains one honest step for successful
  relinks, exactly as before.
- Registration: no new product file; `src/core/ControlProjectAssetsRelink.cpp` is
  already in `tests/fork-sources.txt` and named in `tests/upstream-modifications.txt`;
  the test file was already registered. The registration gates pass (above).
- Collateral: projects at or under the cap load, scan, hash, collect and relink
  identically (both ctest families pass). The only new refusal is on documents the
  scan already refused whole.
- Skips: none added (`QSKIP`/`QEXPECT_FAIL`/etc. absent from the new tests); no
  existing test, assertion or gate was weakened.

## Other findings

None.
