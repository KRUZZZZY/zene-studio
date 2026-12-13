FIXED

Cluster new-p12-256 — Destroying a controller can leave its progress dialog behind.

Evidence the bug was real (base `be86a89e2`, files in this worktree):

- `src/gui/StemSplitController.cpp:79-84` (before the fix): the destructor only
  set `m_preparation->cancel`, called `TaskCenter::forget(this)` and
  `releaseTemp()` — no `closeDialog()`, no `stem.job_cancel` for `m_jobId`.
- `src/gui/StemSplitController.cpp:435` (`showProgress()`): the one shared
  dialog is created parented to the window, not the controller:
  `m_dialog = new QProgressDialog(label, tr("Cancel"), 0, maximum, m_parent);`
  with `include/StemSplitController.h:158-159`
  `QWidget* m_parent` / `QProgressDialog* m_dialog`, so destroying the
  controller does not destroy it.
- `src/gui/StemSplitController.cpp:609` `closeDialog()`
  (`close(); deleteLater(); m_dialog = nullptr;`) exists and every other exit
  calls it — `cancelPreparation` (:392), `preparationEnded` on failure (:408),
  `startJob` failure (:458), `pollJob` cancelled (:533), `completeJob` (:542),
  `failJob` (:587) — but the destructor never did.
- `src/gui/StemSplitController.cpp:475-484`: the job Cancel lambda invokes
  `stem.job_cancel` with `m_jobId` only from the dialog signal; `:484`
  `m_poll = new QTimer(this)` is a child of the controller and dies with it, so
  after destruction nothing polls, updates or closes the orphaned WindowModal
  dialog, and the job behind it is never cancelled.
- `src/gui/StemSplitController.cpp:366`: the same `m_dialog` is also shown
  during preparation (connected to `cancelPreparation`), so the preparation
  phase orphaned it too; the destructor's raw `cancel.store(true)` bypassed
  `cancelPreparation()` which is what calls `closeDialog()`.
- `src/gui/StemSplitController.cpp:127-139`: `instance()` parented the
  singleton to `app->mainWindow()` (:132-136), which masks the bug at normal
  shutdown (both die with the window) but not when a controller is
  deleted/stack-scoped while the window lives — the form the existing harness
  uses (`tests/src/core/StemSplitPipelineTest.cpp:572,611,661,738` stack
  controllers, parent null, dialog top-level).
- Latent sibling seen while scouting: `instance()`'s old function-local static
  `s_instance` was never cleared in the destructor, so destroying the singleton
  while its parent lives left `instance()` returning a dangling pointer.

Fix (production code):

- `src/gui/StemSplitController.cpp:79-118` (`~StemSplitController`): when
  `m_jobId >= 0`, invoke `stem.job_cancel` exactly as the dialog's canceled
  lambda does (:475-484), tolerating a gone registry at shutdown by
  null-checking `ControlRegistry::instance()` and ignoring the result; when a
  preparation is active, finish its TaskCenter row as `Cancelled` (as
  `cancelPreparation()` does) before `TaskCenter::forget(this)`; disconnect
  `QProgressDialog::canceled` from `this` (both the preparation lambda at :366
  and the job lambda at :475 capture `this`), then `close()` + synchronous
  `delete m_dialog` (a deferred `deleteLater()` from `closeDialog()` would keep
  the window visible past the destructor; synchronous deletion after
  disconnect has no dangling-capture hazard); finally clear `s_instance` when
  it names this controller.
- `src/gui/StemSplitController.cpp:123-125` + `include/StemSplitController.h:153`:
  `s_instance` became a class static, cleared by the destructor, so
  `instance()` can never hand back a destroyed controller.

Consistency with siblings: every other exit path already called
`closeDialog()` / finished its task row / cancelled its job; the destructor was
the only exit path that did not. `showProgress()` (:430-446) confirms the
single shared dialog (preparation then job), so the one destructor fix covers
both phases. No new control command: the fix reuses the existing
`stem.job_cancel` the dialog already invokes.

Regression tests (deterministic; no sleeps, no wall-clock decisions):

- `tests/src/core/StemSplitPipelineTest.cpp:782`
  `destroyingControllerClosesDialogAndCancelsJob` (job phase): scripts
  `setStatusReaderForTest` to always report `state=running` (:802-812) so the
  real job behind the dialog keeps running; drains the preparation with
  `QThreadPool::waitForDone` + `sendPostedEvents(QEvent::MetaCall)` (:822-823,
  as `pollRestoresPhaseLabelWhenFetchingEnds` at :742-743 does); invokes
  `pollJob` directly (:832); captures the visible `QProgressDialog` in a
  `QPointer`; deletes the controller while `QWidget parent` survives (:836);
  asserts the pointer is null and the REAL `stem.job_status` answers
  `cancel_requested`/`cancelled` (:838-848). Before the fix this failed with
  `'progress.isNull()' returned FALSE`.
- `tests/src/gui/StemSplitBackgroundTest.cpp:378`
  `destroyingControllerClosesPreparationDialog` (preparation phase):
  `holdTheWrite()` (:145-156) holds the worker deterministically; a controller
  parented to a surviving `QWidget` starts a split; the visible dialog is
  captured in a `QPointer`; the controller is deleted while the write is still
  held; asserts the pointer is null, then releases the write and asserts no
  temp file and no new job remain. Before the fix this failed with
  `'progress.isNull()' returned FALSE. (destroying the controller must
  close/delete its preparation dialog)`.
- GUI proof (r2 lifecycle, addressing the reviewer's test-proves-nothing
  point — r1's PNG showed only the pre-destruction state):
  `tests/src/gui/StemSplitBackgroundTest.cpp:112` `grabWidget()` (the
  established `window.screenshot window=active` → `grab()` fallback of
  `src/gui/ControlCommandsShell.cpp`'s `window.screenshot` handler) is used
  by `:139` `captureDialogProof()` (called BEFORE the controller is
  destroyed, `destroyingControllerClosesPreparationDialog` at :424) and by
  `:151` `saveLifecycleShot()` (called AFTER, on the surviving parent
  window). One PNG stacks the two states: top = the real preparation
  progress dialog in use ("Preparing the clip's audio..." with Cancel)
  BEFORE destruction; bottom = the surviving parent window ("Surviving
  parent window - the dialog must be gone after controller destruction")
  AFTER destruction with no dialog on it. Log lines (r2 `test-6-final.log`):
  `captured with the widget's own grab() (no active window here)` ×2 and
  `wrote the lifecycle proof (dialog before destruction, surviving parent
  after)`. PNG sha256
  `95bd54a8e7cdbd244c7e894bb634d3ab44c14b01ab200ae8e89a98ac572bbfe0`
  (10058 bytes), opened and visually confirmed to show both states in that
  order — the visual proof of the driven lifecycle the reviewer asked for.
  The interaction is driven through the real widget path: a
  `StemSplitController` parented to a shown `QWidget` starts a split on a
  held in-memory clip; no control command triggers the dialog.

Evidence (all commands run from the worktree
/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-256,
logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-256.r1/logs):

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| RED build (tests only) | `cmake --build build -j4 --target StemSplitPipelineTest StemSplitBackgroundTest` (log `build-1-red.log`) | 0 | built |
| RED bg test | `ctest -R "StemSplitBackgroundTest" -V` in `build/tests` (log `test-3-red-background.log`) | 8 | `FAIL! ... 'progress.isNull()' returned FALSE. (destroying the controller must close/delete its preparation dialog)`, `8 passed, 1 failed` |
| RED pipeline test (corrected ordering) | `ctest -R "StemSplitPipelineTest" -V` in `build/tests` (log `test-4-red-pipeline2.log`) | 8 | `FAIL! ... 'progress.isNull()' returned FALSE. (destroying the controller must close/delete its progress dialog)`, `17 passed, 1 failed` |
| GREEN build | `cmake --build build -j4 --target zene StemSplitPipelineTest StemSplitBackgroundTest StemSplitMenuTest` (log `build-3-green.log`) | 0 | built |
| GREEN family | `ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest|StemSplitMenuTest" -V` in `build/tests` (log `test-5-green.log`) | 0 | 3/3 passed; `18 passed`, `4 passed`, `9 passed`; both new tests PASS |
| RED proof: revert product fix | `git diff -- src/gui/StemSplitController.cpp include/StemSplitController.h > logs/fix.patch` (EXIT 0), `git apply -R logs/fix.patch` (EXIT 0) | 0 | product fix removed, tests kept |
| RED proof build+run | rebuild (log `build-4-reverted.log` EXIT 0); `ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest" -V` (log `test-6-reverted.log`) | 8 | both new tests FAIL with the orphaned-dialog assertion; all other tests in both files pass |
| GREEN proof: reapply | `git apply logs/fix.patch` (EXIT 0); rebuild (log `build-5-final.log` EXIT 0); family ctest (log `test-7-final.log`) | 0 | 3/3 passed |
| Screenshot run | rebuild (log `build-6-shot.log` EXIT 0); `STEM_SPLIT_SHOT=.../logs/stem-split-dialog.png ctest -R "StemSplitBackgroundTest" -V` (log `test-8-shot.log`) | 0 | `9 passed`; PNG written (4313 bytes) and visually confirmed |
| Final family run | `ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest|StemSplitMenuTest"` in `build/tests` (log `test-9-final-family.log`) | 0 | 3/3 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (logs `gates-1.log`, `gates-2.log`) | 0 | `RESULT: PASS`; all 8 rows PASS, complexity/file-length "no new item in your files" |
| Pre-submit (before commit) | `python3 .../submit_check.py <worktree> new-p12-256` (log `submit-1.log`) | 1 | FAIL only on not-yet-committed/report-missing items; `gates (feature_check.py)` PASS. Re-run after commit (below) |

Round 2 (logs in .../runs/new-p12-256.r2/logs; reviewer: r1 screenshot
showed only the pre-destruction state). Product code unchanged from r1
(`9326e54a2a`); only the test's proof capture changed
(`tests/src/gui/StemSplitBackgroundTest.cpp`).

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| Lifecycle proof build | `cmake --build build -j4 --target StemSplitBackgroundTest` (log `build-2-shot.log` initially EXIT 2 — first draft kept a namespace-scope `QPixmap`, which aborts at static-init before main: gdb backtrace `QPixmap::QPixmap()` ← `_GLOBAL__sub_I_StemSplitBackgroundTest.cpp`; fixed by passing the before-pixmap by value) then `build-4-shot2.log` | 0 | built |
| Lifecycle proof run | `STEM_SPLIT_SHOT=.../r2/logs/stem-split-lifecycle.png ctest -R "StemSplitBackgroundTest" -V` in `build/tests` (logs `test-4-shot2.log`) | 0 | `9 passed`; both `grab()` captures logged; PNG written and opened (dialog before, surviving parent after) |
| RED proof (r2) | `git diff be86a89e2f -- src/gui/StemSplitController.cpp include/StemSplitController.h > r2/logs/fix.patch` (EXIT 0); `git apply -R` (EXIT 0); rebuild (log `build-5-reverted.log` EXIT 0); `ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest" -V` (log `test-5-reverted.log`) | 8 | both new tests FAIL on the orphaned-dialog assertion; all other tests pass |
| GREEN proof (r2) | `git apply r2/logs/fix.patch` (EXIT 0); rebuild (log `build-6-final.log` EXIT 0); `STEM_SPLIT_SHOT=... ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest|StemSplitMenuTest" -V` (log `test-6-final.log`) | 0 | 3/3 passed (18/4/9); both new tests PASS; lifecycle PNG re-written, sha256 `95bd54a8...`, visually re-confirmed |
| Gates (r2) | `feature_check.py <worktree>` (log `gates-1.log`) | 0 | `RESULT: PASS` (6 changed files vs base) |
| Submit check (r2) | `submit_check.py <worktree> new-p12-256` (log `submit-2.log`) | 0 | `RESULT: PASS - submit` — re-run after the r2 commit |

Local TSan does not run on this box (AGENTS.md); the race reasoning: the
preparation worker holds `QPointer<StemSplitController>` and the shared
`Preparation`, and its report checks `controller == nullptr` before touching
it (`src/gui/StemSplitController.cpp:339-342` area) — the destructor changes
none of that; it only adds GUI-thread teardown (command invoke, task finish,
disconnect, dialog delete) plus an atomic `cancel.store(true)` the worker
already polls. The dialog `canceled` lambdas capture `this` and are
disconnected before the synchronous delete, and Qt also auto-disconnects
receivers on destruction, so no lambda can run against the dying controller.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with
  it (exit codes). `git apply -R logs/fix.patch` (EXIT 0, log table above) →
  rebuild EXIT 0 → `ctest -R "StemSplitPipelineTest|StemSplitBackgroundTest"`
  EXIT 8 with exactly the two new tests failing on the orphaned-dialog
  assertion (`test-6-reverted.log`), every pre-existing test in both files
  still passing. `git apply logs/fix.patch` (EXIT 0) → rebuild EXIT 0 →
  family ctest EXIT 0 (`test-7-final.log`, `test-9-final-family.log`).
  Re-proven identically in r2 against the committed tree (`git diff
  be86a89e2f -- <product files> > r2/logs/fix.patch`, `git apply -R` EXIT 0 →
  EXIT 8, `test-5-reverted.log`; `git apply` EXIT 0 → EXIT 0,
  `test-6-final.log`). The
  earlier standalone RED runs (`test-3-red-background.log`,
  `test-4-red-pipeline2.log`, both EXIT 8) show the same failures before the
  fix ever existed; the patch-reversal proof above is the formal 4b check.
- The test is deterministic: no wall-clock timing, sleeps or races decide
  pass/fail. Seams: the scripted status reader
  `StemSplitController::setStatusReaderForTest`
  (`include/StemSplitController.h:104`, used at
  `tests/src/core/StemSplitPipelineTest.cpp:802`) supplies fixed job states;
  `QThreadPool::globalInstance()->waitForDone(60000)` +
  `sendPostedEvents(..., QEvent::MetaCall)` drain the preparation report
  deterministically (:822-823); `QMetaObject::invokeMethod(..., DirectConnection)`
  drives `pollJob` synchronously (:832). The preparation test uses the
  `setPreparationHookForTest` hold (`tests/src/gui/StemSplitBackgroundTest.cpp:145-156`)
  plus `QTRY_VERIFY_WITH_TIMEOUT(m_entered.load(), 5000)` as a bounded
  synchronisation wait on an atomic flag the hook itself sets — the same
  pattern the file's existing tests use. `previousContents`-free: no
  timestamps are injected because none are read.
- The fix is at the cause and complete: the ownership mismatch was that all
  teardown lived in the controller while the dialog was parented to the
  window; the destructor now performs the same teardown every other exit path
  performs through `closeDialog()` (:392, :408, :458, :533, :542, :587) plus
  the job cancel the dialog's own lambda performs (:475-484). Siblings
  checked: both `QProgressDialog::canceled` connections (preparation :366 and
  job :475) are disconnected before the synchronous delete; the single shared
  dialog (`showProgress` :430-446) means one fix covers both phases, and both
  phases have a regression test; the preparation `TaskCenter` row is finished
  as `cancelPreparation()` does instead of lingering `running` until
  `forget()` sweeps it; the `s_instance` dangling-pointer sibling is fixed by
  clearing it in the destructor; `instance()` (:127-139) is otherwise
  unchanged and the header/impl change together (`include/StemSplitController.h:153`,
  `src/gui/StemSplitController.cpp:123-125`) with every including target
  rebuilt (`zene` + 3 test targets, EXIT 0).
- No collateral damage: no project/save format, undo, or command registration
  is touched (no new control command; `stem.job_cancel` already existed and is
  invoked exactly as before, only from one more GUI-thread exit path). No
  limit or check was added. Behaviour outside the bug is unchanged: a
  controller destroyed with no dialog, no job and no preparation runs the
  identical `forget`/`releaseTemp` sequence as before; a completed/failed/
  cancelled job already reset `m_jobId` to -1 (`resetJob()` :633-638), so the
  destructor's cancel is a no-op there. The whole StemSplit family
  (Pipeline 18, Menu 4, Background 9) passes, including the one-undo-step and
  snapshot tests. No realtime/undo/save concerns: GUI-thread teardown only,
  nothing new on the audio thread.
- The verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE, so the
  code-contract item does not apply. The evidence for REAL is the pre-fix code
  cited at the top (destructor :79-84 with no dialog/job teardown; dialog
  parented to the window :435; every sibling exit calling `closeDialog()`),
  confirmed by both tests failing on the orphaned dialog before the fix and
  passing after it.

## Other findings

- (Unchanged by this fix, noted only) `StemSplitController::closeDialog()`
  `:609-617` still uses `deleteLater()` for the live-controller paths; that is
  correct there because the controller outlives the deferred deletion. Only
  the destructor needs the synchronous delete, and it now performs its own.
