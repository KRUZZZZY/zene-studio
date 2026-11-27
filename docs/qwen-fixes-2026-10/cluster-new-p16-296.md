FIXED

# new-p16-296: AutomationSwitches::save() / shouldPersist() read the packed atomic once per switch

## Verdict evidence (REAL)
- `src/core/AutomationSwitches.cpp:56-61` (before): `save()` called `reads()`, `writes()`, `punchedWrites()`, each doing its own `m_bits.load()`. `set()` (`AutomationSwitches.cpp:44-47`) stores all three bits in one atomic store, so a `set()` between those loads let `save()` write attributes from two different states. `shouldPersist()` (`include/AutomationSwitches.h:54`, before) had the same three separate loads.
- Callers checked: `reads()`/`writes()`/`punchedWrites()` are used for single-switch reads (`ControlCommandsAutomationTools.cpp:62`), which are not affected. `writesAt()` (`AutomationSwitches.cpp:49-54`) already takes one snapshot. `load()` goes through `set()`, which is atomic.

## Fix
- `save()` now takes one `loadBits()` snapshot and derives `read`/`write`/`punched` from it (`src/core/AutomationSwitches.cpp:56-64`). `shouldPersist()` does the same (`include/AutomationSwitches.h:54-59`). The saved format is unchanged, so old projects load as before.
- Test seam (commit 60a62f3a81, before the fix): `loadBits()` runs a static hook after each atomic load (`include/AutomationSwitches.h`, `setAfterLoadHookForTest`). The accessors `reads()`/`writes()`/`punchedWrites()` go through it, which adds one null-checked relaxed pointer load per call. Nothing allocates, locks or logs. Production never sets the hook.
- No control command added; no audio-thread allocation, lock or log added.

## Regression test
`tests/src/core/AudioAutomationToolsTest.cpp`, `savingTheSwitchesTakesOneSnapshot`. The hook flips all three switches right after the first read, which is deterministic and has no threads or sleeps. It asserts that `save()` writes no attributes (the all-default state it started with) and that `shouldPersist()` returns false for that state.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-296.r1/logs)
- RED, seam committed and no fix: `cmake --build build --target zene AudioAutomationToolsTest -j4 > build-1.log` EXIT=0; `cd build/tests && ctest -R AudioAutomationToolsTest --output-on-failure > test-1-red.log` EXIT=8. Failure: `!saved.hasAttribute("write")` returned FALSE at `AudioAutomationToolsTest.cpp:212`. 9 passed, 1 failed.
- GREEN, fix applied: build (`build-2.log`) EXIT=0; ctest (`test-2-green.log`) EXIT=0, 100% passed 1/1.
- 4b, fix reversed (`git diff -- src/core/AutomationSwitches.cpp include/AutomationSwitches.h > fix.patch && git apply -R fix.patch`) EXIT=0: build (`build-3.log`) EXIT=0; ctest (`test-3-red.log`) EXIT=8, the same failure at line 212. Fix reapplied (`git apply fix.patch`) EXIT=0: build (`build-4.log`) EXIT=0; ctest (`test-4-green.log`) EXIT=0.
  The first reverse/rebuild/ctest attempt was issued in parallel by mistake. The logs above are from the sequential rerun.
- The test binary ran as one ctest entry, `AudioAutomationToolsTest`, which also covers the family's other test functions (including `theAutomationSwitches`). They all passed in the green runs.

## Gates
- `python3 .../feature_check.py <worktree>` EXIT=1 (`gates-1.log`): not run. The script's baseline step runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the lane guard refused it ("bunny-guard: ... is not allowed in a Bunny lane"). I did not work around it, so the gate table is unavailable (BLOCKED for this step).
- Checked by hand instead: no new file (both product files and the test file were already registered in `tests/fork-sources.txt`); the new/changed functions have CCN well under 10; no file crossed 500 lines.

## Unverified
- Thread-safety was reasoned from the design, not run under TSan (not available locally).

## Other findings
- None.

Delegation: Haiku ran the RED build/test, and the GREEN plus revert/reapply (4b) build/test sequence, and reported exit codes and failing lines. I read the diff and the logs' result lines myself.

## Self-check
- Fails reverted, passes with the fix: red EXIT=8 (`test-3-red.log`, `AudioAutomationToolsTest.cpp:212`), green EXIT=0 (`test-4-green.log`), see Commands above.
- Deterministic: the test uses the after-load hook seam (`AutomationSwitches::setAfterLoadHookForTest`) to call `set()` at the exact point a concurrent writer would land. There are no threads, sleeps or timestamps.
- Complete: `save()` and `shouldPersist()` were the only multi-load readers. `writesAt()` already took one snapshot, `load()` goes through the atomic `set()`, and the single-switch accessors read one bit each.
- No collateral damage: the saved attributes and their defaults are unchanged (read/write omitted when on, punched omitted when off), so old projects load exactly as before. No limit or check was added.
- Not applicable: the verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.
- Gate item: `feature_check.py` could not run (refused by the lane guard, see Gates), so `submit_check.py` reports that gate item as FAIL. This is an environment block, not a gate result on my code.
