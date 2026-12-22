FIXED

# cluster new-p23-55: EditBracket constructed before m_depth is incremented

## Verdict: REAL, fixed

## Evidence (code as read this session, pre-fix)

- `src/core/ControlRegistry.cpp:537-538` (pre-fix): `const EditBracket edit(...)` was constructed
  BEFORE `DepthGuard depthGuard{...}`. `EditBracket`'s ctor (`src/core/ControlRegistry.cpp:364-368`)
  calls `ProjectJournal::beginEdit()`, which at the outermost bracket calls the snapshot policy's
  `capture()` (`src/core/ProjectJournalSnapshots.cpp:54-66`) — all before `DepthGuard`'s `++depth`
  (`src/core/ControlRegistry.cpp:525-529`). So during capture `m_depth` read 0, and a command
  dispatched from inside capture was treated as top-level:
  - `src/core/ControlRegistry.cpp:286` — `dispatch()` passes `m_depth` to
    `collab::CommandTap::intercepted(...)`; nested detection reads 0 there.
  - `include/ControlRegistry.h:331` — `notifyObserver` fires only when `m_depth == 0` (macro recorder).
  - `include/ControlRegistry.h:166` — `runningHandlers()` returns `m_depth`.
  - `src/core/ControlEventHub.cpp` — `journalChanged()` defers publishing while
    `runningHandlers() > 0`; during the window it read 0.
- The straight-line `m_mutatingDepth`/`m_wrapperDepth` increments
  (`src/core/ControlRegistry.cpp:509-510`, pre-fix) run before the bracket, so step-folding
  classification was already correct during capture — but if `capture()` threw, `DepthGuard` was
  never constructed, so those counts leaked (the guard's own comment claimed restoration on EVERY
  exit, which was false for a throwing bracket ctor). The journal's own `m_editDepth`/`m_capturing`
  leak the same way (`src/core/ProjectJournalSnapshots.cpp:56-65` has no RAII).
- Reachability (honest scope): `capture()` runs only when undo-history persistence is enabled
  (`src/core/UndoHistory.cpp:276-282`, default off) and I found no in-tree dispatch inside
  `captureUndoSnapshot()`/project serialization; production impact needs persistence on plus a
  re-entrant trigger during serialization (e.g. a plug-in `saveState`). The ordering defect itself
  is present verbatim and is fixed.

## Fix

`src/core/ControlRegistry.cpp`: construct `DepthGuard` BEFORE `EditBracket` (the two lines
swapped), so `++m_depth` (and the mutating/wrapper classes) cover `beginEdit()`/`capture()`, and
destruction is the reverse so `endEdit()` runs while the depth is still held. If `capture()` throws,
the guard restores every count it had raised. `EvictionHold` (constructed before the depth
increments, released after settling at :569) is untouched and still outlives the bracket.
`CommandTap::observed` / `ControlEventHub::commandFinished` still receive the outer-handler depth
after the guard scope exits (`src/core/ControlRegistry.cpp:582-583`) — unchanged. `BatchFreeze`
and `RenderQueueBounce` call `beginEdit()` directly outside `runHandler`; unaffected. No saved
data, format, realtime or command-surface change (no new commands).

## Regression test

`tests/src/core/ControlRegistryObserverTest.cpp` (existing target, already in
`tests/CMakeLists.txt:339`):

- `beginEditCaptureRunsAtRunningDepth` — installs a fake `SnapshotPolicy` via
  `journal->setSnapshotPolicy()` (`capturing()==true`); its `capture()` records
  `ControlRegistry::runningHandlers()` and synchronously invokes a nested mutating test command
  while a `CommandObserver` is set, then an outer mutating test command runs (unclassified ⇒
  bracketed per `src/core/ControlRegistry.cpp:350-358`). Before the fix: depth reads 0 and the
  nested command is observed as top-level. After: depth reads 1, observer silent for the nested
  call, one transaction.
- `throwingCaptureRestoresDispatchDepth` — `capture()` throws; the outer edit must answer with the
  typed `refused` error (dispatch contains it), and a following top-level edit must record normally
  (no leaked mutating count). Before the fix the following edit records nothing.
- The fake policy restores the real `UndoHistory` policy on destruction
  (`UndoHistory::instance().attach(journal)`, `src/core/UndoHistory.cpp:196-199`) and the observer
  is cleared, so later slots inherit nothing. No sleeps/timing; synchronous re-entry only.

## Commands and EXIT codes (logs in the run's log folder)

- RED (test added, product unfixed):
  `cmake --build build --target ControlRegistryObserverTest -j4 > .../build-11-red4.log 2>&1; echo BUILD_EXIT=$?` → BUILD_EXIT=0
  `ctest -R ControlRegistryObserverTest --output-on-failure > .../test-8-red.log 2>&1; echo EXIT=$?` (run from build/tests) → EXIT=8
  (2 FAIL: depth Actual 0 Expected 1; transactions Actual 0 Expected 1; diagnostic also showed the
  nested `test.edit_depth_inner` observed as top-level.)
- GREEN (with fix):
  `cmake --build build --target ControlRegistryObserverTest -j4 > .../build-12-green.log 2>&1; echo BUILD_EXIT=$?` → BUILD_EXIT=0
  `ctest -R ControlRegistryObserverTest --output-on-failure > .../test-9-green.log 2>&1; echo EXIT=$?` → EXIT=0
- Family (with fix, diagnostic removed):
  `cmake --build build --target ControlRegistryObserverTest ControlRegistryNestingTest ControlRegistryFailedEditTest ControlEventHubTest -j4 > .../build-13-family.log 2>&1; echo BUILD_EXIT=$?` → BUILD_EXIT=0
  `ctest -R 'ControlRegistryObserverTest|ControlRegistryNestingTest|ControlRegistryFailedEditTest|ControlEventHubTest' --output-on-failure > .../test-10-family.log 2>&1; echo EXIT=$?` → EXIT=0 (4/4 passed)
- Whole app: `cmake --build build --target zene -j4 > .../build-14-zene.log 2>&1; echo BUILD_ZENE_EXIT=$?` → BUILD_ZENE_EXIT=0
- 4b proof:
  `git diff -- src/core/ControlRegistry.cpp > .../fix.patch && git apply -R .../fix.patch > .../4b-revert-apply.log 2>&1; echo REVERT_EXIT=$?` → REVERT_EXIT=0
  `cmake --build build --target ControlRegistryObserverTest -j4 > .../build-15-red-proof.log 2>&1; echo BUILD_EXIT=$?` → BUILD_EXIT=0
  `ctest -R ControlRegistryObserverTest --output-on-failure > .../test-11-red-proof.log 2>&1; echo EXIT=$?` → EXIT=8 (same 2 FAILs)
  `git apply .../fix.patch > .../4b-reapply.log 2>&1; echo APPLY_EXIT=$?` → APPLY_EXIT=0
  `cmake --build build --target ControlRegistryObserverTest -j4 > .../build-16-green-proof.log 2>&1; echo BUILD_EXIT=$?` → BUILD_EXIT=0
  `ctest -R ControlRegistryObserverTest --output-on-failure > .../test-12-green-proof.log 2>&1; echo EXIT=$?` → EXIT=0
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check.log 2>&1; echo EXIT=$?` → EXIT=0 (RESULT: PASS, all 8 gates)

Note on the first RED attempt (log `test-6-red.log`, EXIT=0): the new slots were initially placed
outside `private slots:`, so QtTest never ran them and the suite passed vacuously. Caught by
`./build/tests/ControlRegistryObserverTest -functions` (only the 2 old slots listed), restructured,
and re-run as the real RED above. A test that "passes" without discovering its cases is not
evidence, so the working-tree test was fixed before any green claim.

## Self-check

- Verdict backed by evidence? Yes — pre-fix code read at `src/core/ControlRegistry.cpp:364-368,
  509-510, 525-538`, `src/core/ProjectJournalSnapshots.cpp:54-66`, `include/ControlRegistry.h:166,
  331`, and the RED run (`test-8-red.log`, EXIT=8) observing depth 0 and the nested command
  observed as top-level.
- Test fails without fix / passes with it? Yes — 4b revert/reapply cycle this session
  (`test-11-red-proof.log` EXIT=8 → `test-12-green-proof.log` EXIT=0), after first confirming the
  slots are actually discovered (`-functions` lists all 4).
- Smallest fix at the cause, siblings consistent? Yes — one declaration-order swap in
  `runHandler`. `EvictionHold` lifetime unchanged; post-handler notifications
  (`CommandTap::observed`, `ControlEventHub::commandFinished`, observer) still see the outer depth;
  direct `beginEdit()` callers (`BatchFreeze`, `RenderQueueBounce`) untouched and rely on the same
  journal nesting, which is unchanged.
- Collateral damage? None found: the 4-test family passes, `zene` builds, no format/registration/
  header change (`ControlRegistry.cpp` + a test file only; no new product file, no upstream-list
  entry needed — `feature_check` PASS confirms). Saved projects/undo steps unchanged: only the
  depth a re-entrant call observes during capture changes.
- Realtime/undo/commands? UI-thread-only reordering of two RAII guards; nothing added to the audio
  thread; undo stays one step (the nested-in-capture edit now folds into the outer step, which is
  the intended contract); no control commands added.
- Registration/gates pass? `feature_check.py` EXIT=0, RESULT: PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity, file-length).

## Other findings

- Pre-existing, not fixed here (out of scope): `ProjectJournal::beginEdit`
  (`src/core/ProjectJournalSnapshots.cpp:56-65`) sets `m_capturing = true` then calls
  `capture()` with no RAII reset, so a throwing capture also leaks the journal's `m_capturing`
  (and `m_editDepth` has been incremented past its guard return). The same unguarded pattern is in
  `snapshotForObjectStep` (`:90-92`). After this fix the registry counts are restored, but the
  journal's own capture latch still sticks if `capture()` throws; a try/catch in
  `ProjectJournalSnapshots.cpp` would close it properly. Left as a follow-up: changing the journal
  needs its own owner/test, and the present bug's contract is the registry depth.

## Independent verification (second session, same commit 30edf963b3)

This session found the fix already committed on this branch (HEAD
`30edf963b3ca9887fc28a20793673f3bd34d11e2`, clean tree) and re-verified it in place rather
than re-implementing: the ordering fix is present at
`src/core/ControlRegistry.cpp:543-544` (`DepthGuard` before `EditBracket`), the regression
slots are at `tests/src/core/ControlRegistryObserverTest.cpp` (`beginEditCaptureRunsAtRunningDepth`,
`throwingCaptureRestoresDispatchDepth`), and `submit_check.py` passes (RESULT: PASS - submit,
`submit-check-verify.log`). Fresh runs this session:

- GREEN (fix applied): `cmake --build build --target ControlRegistryObserverTest
  ControlRegistryNestingTest ControlRegistryFailedEditTest ControlEventHubTest -j4 >
  .../build-17-verify.log 2>&1; echo EXIT=$?` → EXIT=0;
  `ctest -R 'ControlRegistryObserverTest|ControlRegistryNestingTest|ControlRegistryFailedEditTest|ControlEventHubTest'
  --output-on-failure > .../test-13-verify.log 2>&1; echo EXIT=$?` (from build/tests) → EXIT=0, 4/4 passed.
- RED proof (product change reverted only):
  `git apply -R .../fix.patch > .../4b-verify-revert.log 2>&1; echo EXIT=$?` → EXIT=0;
  `cmake --build build --target ControlRegistryObserverTest -j4 >
  .../build-18-verify-red.log 2>&1; echo EXIT=$?` → EXIT=0;
  `ctest -R ControlRegistryObserverTest --output-on-failure >
  .../test-15-verify-red.log 2>&1; echo EXIT=$?` → EXIT=8 (depth Actual 0 Expected 1;
  transactions Actual 0 Expected 1).
- GREEN proof (reapplied):
  `git apply .../fix.patch > .../4b-verify-reapply.log 2>&1; echo EXIT=$?` → EXIT=0;
  `cmake --build build --target ControlRegistryObserverTest -j4 >
  .../build-19-verify-green.log 2>&1; echo EXIT=$?` → EXIT=0;
  `ctest -R ControlRegistryObserverTest --output-on-failure >
  .../test-16-verify-green.log 2>&1; echo EXIT=$?` → EXIT=0.
- Whole app: `cmake --build build --target zene -j4 >
  .../build-20-verify-zene.log 2>&1; echo EXIT=$?` → EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> >
  .../feature-check-verify.log 2>&1; echo EXIT=$?` → EXIT=0 (RESULT: PASS, all 8 gates).

`git status` clean afterwards (the revert/reapply restored the committed bytes exactly).
No product or test bytes changed by this verification session.
