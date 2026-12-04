ALREADY-FIXED

new-p21-23: ALREADY-FIXED

The finding says `removeWorkflow` does not trim the workflow name, so a saved trimmed name cannot be removed with surrounding spaces. On `bugs/qwen-new-p21-23` the trim is already there, with a regression test in the tree that fails when it is removed.

## Evidence in the code

[ControlCommandsMacros.cpp](../../src/gui/ControlCommandsMacros.cpp) lines 145-152:

```cpp
ControlResult removeWorkflow(const QJsonObject& args)
{
	const QString name = args.value(QStringLiteral("name")).toString().trimmed();
	QJsonObject workflows = saved();
	if (!workflows.contains(name)) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no workflow '%1'").arg(name)); }
	const QJsonValue steps = workflows.value(name).toObject().value(QStringLiteral("steps"));
	workflows.remove(name);
```

`src/gui/ControlCommandsMacros.cpp:147` is the trim the finding asks for. `git blame -L 145,150` attributes that line to `0b02a0b2a9 Fix workflow command regressions (new-p23-4, new-p22-32, new-p23-5)` (2026-10-25), whose hunk for this function changes `.toString()` to `.toString().trimmed()`; `git merge-base --is-ancestor 0b02a0b2a9 HEAD` printed `IS_ANCESTOR_EXIT=0`, so the fix is in this branch's history. The same commit added the trim to `runWorkflow` (line 186) and recorded the work in [cluster-new-p23-4.md](cluster-new-p23-4.md), which covers both commands.

## Existing regression test

[ControlCommandsMacrosTest.cpp](../../tests/src/gui/ControlCommandsMacrosTest.cpp#L79) `paddedNameWorksForRemove` saves `"  macro remove whitespace  "`, removes it with the same padded name, requires `ok`, then requires `NotFound` when the plain name is removed again. That is exactly the finding's scenario, so no new test was added.

## Negative control: the test catches the bug

This report changes no product file, so step 4b's "`git diff` of the product files" is empty. I ablated the existing fix instead: a 13-line patch that removes only line 147's `.trimmed()` (`ablation-new-p21-23.patch` in the log folder), rebuilt, ran the test, restored the patch, rebuilt and ran again.

| Phase | Exact command | Exit |
| --- | --- | ---: |
| Baseline build | `cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-23 && cmake --build build --target zene ControlCommandsMacrosTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/build-1.log 2>&1; echo EXIT=$?` | 0 |
| Baseline GREEN | `./ControlCommandsMacrosTest paddedNameWorksForRemove > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/test-1.log 2>&1; echo EXIT=$?` (cwd `build/tests`) | 0 |
| Save ablation patch | `git diff -- src/gui/ControlCommandsMacros.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/ablation-new-p21-23.patch; echo EXIT=$?` | 0 |
| Build ablated | `cmake --build build --target zene ControlCommandsMacrosTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/build-2-ablation.log 2>&1; echo EXIT=$?` | 0 |
| RED | `./ControlCommandsMacrosTest paddedNameWorksForRemove > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/test-2-red-ablation.log 2>&1; echo EXIT=$?` (cwd `build/tests`) | 1 |
| Restore | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/ablation-new-p21-23.patch; echo EXIT=$?` | 0 |
| Rebuild restored | `cmake --build build --target zene ControlCommandsMacrosTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/build-3-restored.log 2>&1; echo EXIT=$?` | 0 |
| GREEN | `./ControlCommandsMacrosTest paddedNameWorksForRemove > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/test-3-green.log 2>&1; echo EXIT=$?` (cwd `build/tests`) | 0 |

RED output (`test-2-red-ablation.log`):

```
FAIL!  : ControlCommandsMacrosTest::paddedNameWorksForRemove() 'removed.ok' returned FALSE. (no workflow '  macro remove whitespace  ')
   Loc: [../../tests/src/gui/ControlCommandsMacrosTest.cpp(97)]
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 4799ms
```

GREEN output (`test-3-green.log`): `Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 3569ms`. `git status --short` after the restore printed nothing, and line 147 is the trimmed line again.

## Family

| Phase | Exact command | Exit |
| --- | --- | ---: |
| Build the family's missing binary | `cmake --build build --target CustomAccessTest -j4 > .../build-4-customaccess.log 2>&1; echo EXIT=$?` | 0 |
| Family tests | `cd build/tests && ctest -R "ControlCommandsMacrosTest\|CustomAccessTest\|ControlCustomisation" --output-on-failure > .../test-5-family.log 2>&1; echo EXIT=$?` | 0 (3/3 passed) |

The first family run (`test-4-family.log`) exited 8 with `CustomAccessTest ... ***Not Run`: its binary had never been built, so ctest could not start it. After building that target the run is 3/3. `ControlCommandsMacrosTest` passed in both runs.

## Gates

| Phase | Exact command | Exit |
| --- | --- | ---: |
| feature_check, empty diff | `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-logs python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-23 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-1.log 2>&1; echo EXIT=$?` | 0 |
| feature_check, this report in the worktree | `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-logs-2 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-23 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-2.log 2>&1; echo EXIT=$?` | 0 |

```
feature-check kads-new-p21-23 (base 8e48d6bd3, 0 changed files; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-logs)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

That first run had an empty history diff because nothing was committed yet. The second run has this report in the worktree — `feature_check.py` counts working-tree changes — so it covers the file set the commit contains: 1 changed file, every gate PASS, exit 0. Its table:

```
feature-check kads-new-p21-23 (base 8e48d6bd3, 1 changed files; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-23.r1/logs/gate-logs-2)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Scope

The commit contains this report only. No product file, test, gate, command registration or snapshot changed, so nothing outside the reported behaviour moves.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is no product change to revert: the trim already exists. The equivalent proof is the ablation above — with only `ControlCommandsMacros.cpp:147`'s `.trimmed()` removed, the test exited **1** (`no workflow '  macro remove whitespace  '`); restored and rebuilt, it exited **0**. Logs: `test-2-red-ablation.log`, `test-3-green.log`.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).** `paddedNameWorksForRemove` runs on one thread and calls `ControlRegistry::instance()->invoke(...)` synchronously; its inputs are fixed JSON literals (`"  macro remove whitespace  "`, one `control.ping` step) and its only external state is a `QTemporaryDir` home installed by `guitest::startGui(m_home)`. There is no `QTest::qWait`, timer, sleep or clock read, and no assertion on a duration; `runWorkflow`'s queued acknowledgement is not asserted.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.** Every workflow command that takes a name trims it: `saveWorkflow` at line 127, `removeWorkflow` at 147, `runWorkflow` at 186, `recordStart` at 241. `resumeWorkflow` (line 192) takes only `skip`; `listWorkflows` and `workflowStatus` take no name. The GUI list's Run and Remove actions ([CommandLists.cpp](../../src/gui/CommandLists.cpp#L240) lines 240-242) pass the `name` field returned by `workflow.list`, which is the stored key — always already trimmed because `saveWorkflow` wrote it. `recordStop` passes the `recordStart`-trimmed name into `saveWorkflow`, so a recording cannot create a padded key either.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.** No check or limit is added. Stored workflow names were always written trimmed, so trimming the lookup can only make a lookup succeed that used to fail; an existing project's `workflow` object is read unchanged and no migration runs. Interior spaces are untouched — `"two tracks"` still resolves, which the existing `ControlCustomisation` and `CustomAccessTest` cases exercise (both passed above).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.** `src/gui/ControlCommandsMacros.cpp:147` trims in `removeWorkflow`, introduced by `0b02a0b2a9` (ancestor of HEAD), and `tests/src/gui/ControlCommandsMacrosTest.cpp:79` is the regression test for it. The ablation shows the test is sensitive to that exact line.
- **Undo and realtime.** `removeWorkflow` still does one `gui::uistore` write through `store(...)` with its existing inverse, so one removal is one undo step; nothing on the audio path is touched and nothing allocates, locks, waits or logs in render code.

## Other findings

None in this area.
