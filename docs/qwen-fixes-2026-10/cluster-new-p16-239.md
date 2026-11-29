FIXED

new-p16-239: "Split to stems" separated the file on disk instead of the audio the clip holds. Verdict REAL, fixed.

## Decision and evidence

Before the fix, `src/gui/StemSplitController.cpp` `resolveSourceFile` (was :289-313) took the captured buffer's
`audioFile()`, and when that path existed as a file it returned the absolute path. `splitClipToStems` then
called `startJob(snapshot, source, quality)`, so `stem.job_start` decoded whatever was at that path when the job
ran. The captured buffer (`snapshot.source`, :273) was ignored on that route. A file replaced after the clip loaded
(or a buffer edited in memory that still names its origin file) was therefore separated instead of the clip's audio.

## Fix

`src/gui/StemSplitController.cpp` `resolveSourceFile`: the path is never taken from `audioFile()`; it is always
cleared, so every non-empty clip goes through `beginPreparation()` (:~310), which writes the captured buffer to a
temp WAV on a pool worker (`stemWriteWavFile`, the same route an in-memory clip already used) and then starts the
job on that file. I removed the then-unused `#include "PathUtil.h"`. No new command, no audio-thread code.

Cost / design choice: a file-backed clip now writes a temp WAV on a worker (listed in the task area and the progress
dialog, cancellable) instead of re-decoding its file. Verifying "the file still matches the captured audio" would
need a full decode on the GUI thread, which `docs/qwen-fixes-2026-10/cluster-5397.md` rules out; the buffer is the
only authoritative copy of what the clip holds.

Siblings checked: `splitClipToStems` is the only caller of `resolveSourceFile` (fff grep); the agent route
(`stem.job_start` with an explicit `source`) takes a path the caller chose and is unchanged. `startJob` with a path is
still used by `preparationEnded`.

## Regression test

`tests/src/gui/StemSplitBackgroundTest.cpp`, `aReplacedSourceFileIsNotSeparatedInPlaceOfTheLoadedAudio`.
A real WAV (0.9 constant) sits at the path a clip's buffer names, while the buffer holds other audio (0.25/-0.25).
After `splitClipToStems`, a `stem-prepare-` task must be listed and `running`, the preparation hook must be entered,
and no job may have started; then the split completes. It uses the existing preparation hook seam, no sleeps/timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-239.r1/logs; run by a Haiku assistant, logs checked by me)

| Step | Command | EXIT |
|------|---------|------|
| GREEN build | `cmake --build build --target zene StemSplitBackgroundTest StemSplitMenuTest StemSplitPipelineTest -j4 > build-1.log` | 0 |
| GREEN test | `cd build/tests && ctest -R StemSplit --output-on-failure > test-1.log` | 0 (3/3 passed) |
| GREEN single | `build/tests/StemSplitBackgroundTest aReplacedSourceFileIsNotSeparatedInPlaceOfTheLoadedAudio > test-1b.log` | 0 (PASS, I read the log) |
| 4b revert | `git diff -- src/gui/StemSplitController.cpp > fix.patch && git apply -R fix.patch` | 0 |
| RED build | `cmake --build build --target zene StemSplitBackgroundTest -j4 > build-red.log` | 0 |
| RED test | `cd build/tests && ctest -R StemSplitBackgroundTest --output-on-failure > test-red.log` | 8 (FAIL: QCOMPARE state "done" vs "running" at StemSplitBackgroundTest.cpp:303; the next test also failed on the job left running) |
| 4b reapply | `git apply fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene StemSplitBackgroundTest StemSplitMenuTest StemSplitPipelineTest -j4 > build-green.log` | 0 |
| GREEN test | `cd build/tests && ctest -R StemSplit --output-on-failure > test-green.log` | 0 (3/3 passed) |

## Gates

`python3 .../qwen/feature_check.py <worktree> > feature-check.log` => EXIT=1, BLOCKED: the script itself runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the bunny-guard refuses it
("not allowed in a Bunny lane"). No gate table was produced, so gates are UNVERIFIED. I did not work around it.
By inspection: no new function (the change shrinks one), `StemSplitController.cpp` is already in
`tests/fork-sources.txt:2421`, the test file in `tests/fork-sources.txt:3113`, no new file.

## Not done

- GUI harness / `window.screenshot` for a src/gui change: not run (no model-backed interactive session was driven); the
  behaviour is covered by the QtTest above, which drives `splitClipToStems` with the real controller and dialogs.

## Other findings

- `StemSplitController::startJob` is still called with a path only from `preparationEnded`; `resolveSourceFile`'s `path`
  out-parameter is now always empty and could be simplified in a later cleanup.

Delegation: Haiku (two starts) ran the green build/ctest and the step-4b revert/red/reapply/green sequence and reported
exit codes; I read test-1b.log myself and wrote the fix and test. DeepSeek was not used (nothing mechanical left).

## Self-check

- **Red/green:** with the `StemSplitController.cpp` change reverted, `ctest -R StemSplitBackgroundTest` gave EXIT=8
  (`test-red.log`: state "done" vs "running" at test line 303); with it applied, `ctest -R StemSplit` gave EXIT=0, 3/3
  passed (`test-green.log`).
- **Determinism:** no sleeps or timing in the new test. It uses the existing `setPreparationHookForTest` seam
  (`holdTheWrite()`) to hold the worker, and a synchronous check of the task list right after `splitClipToStems` returns.
  The hook's own 2 ms poll loop and the `QTRY_*` waits are the existing test's, bounded by timeouts, not assertions on time.
- **Fix at the cause, callers and siblings:** the cause is `resolveSourceFile` trusting `audioFile()`. Its only caller is
  `splitClipToStems`; the other path into a job (`stem.job_start` with an agent-supplied `source`) names a file the caller
  chose on purpose and is unchanged; `preparationEnded` still starts the job on the temp WAV.
- **Collateral damage:** none to saved data: no state, project format or command changed, and no limit was added. Behaviour
  change: file-backed clips are now written to a temp WAV on a worker before the job (cancellable, listed in the tasks).
- **Gates:** `feature_check.py` is refused by the bunny-guard (see Gates above), so the `gates` FAIL in `submit_check.py`
  is that BLOCKED step, not a finding in my files.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED (the bug is REAL: the regression test fails with
  EXIT=8 when the fix is reverted). Gates: superseded by round 3, `feature_check.py` EXIT=0, all PASS.

## Round 2: GUI harness evidence

Round 1 was sent back for lacking a screenshot artifact (the fix is under `src/gui`). Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-239.r2/logs`.

- `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene $L/gui > gui-harness.log` => EXIT=0
  ("PASS: shell control-surface driver (every check held)"). It starts the real `build/zene` (built with the fix, `build-green.log` EXIT=0 in round 1) and takes `window.screenshot` of each view.
- `sha256sum $L/gui/*.png` => EXIT=0; `gui/shell-arrange.png` sha256 `a67d15648608d49a683c771215ca96e472cbb36838a2b20b39012bdd10b3657b` (also `shell-mix.png` 7d305784…849a, `shell-edit.png` 9c300607…7e8e).
- Limit, stated plainly: the changed entry point (clip context menu "Split to stems", `SampleClipView.cpp:160`, and the quality menu, `StemSplitController.cpp:130`) has no control-socket command, so the socket harness cannot click it, and the screenshot shows the shell, not a split in progress. The split interaction itself is driven by the QtTest `aReplacedSourceFileIsNotSeparatedInPlaceOfTheLoadedAudio` with the real controller and progress dialog. I did not open the PNGs visually.
- `feature_check.py` remains BLOCKED by the bunny-guard (round 1, `feature-check.log` EXIT=1); not retried.

Delegation (round 2): Haiku ran the GUI harness and sha256sum.

## Round 3: diagnostic checkpoint (no product or test change)

Round 2's manifest was bounced because the screenshot artifact had `command`/`exit` keys. No code or test changed this round;
d585773c2b, 16ad4b77b7 and f3868dada5 are kept, and HEAD includes the train merge a5185614c1. Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-239.r3/logs` ($L).

- `cmake --build build --target zene StemSplitBackgroundTest StemSplitMenuTest StemSplitPipelineTest -j4 > $L/build-green.log 2>&1` => EXIT=0
- `cd build/tests && ctest -R StemSplit --output-on-failure > $L/test-green.log 2>&1` => EXIT=0 ("100% tests passed out of 3": StemSplitPipelineTest, StemSplitMenuTest, StemSplitBackgroundTest)
- `cd tests && python3 control-shell.py ../build/zene $L/gui > $L/gui-harness.log 2>&1` => EXIT=0 ("PASS: shell control-surface driver (every check held)")
- `sha256sum $L/gui/shell-arrange.png` => `87cca134adabfe2421b604fe7a6dd0a7f5f9cec44acec4f089361dcfc2f5b831`. I opened it: the arrange view of the running `build/zene` with the default project. "Split to stems" has no control-socket command, so the split itself is driven by the QtTest `aReplacedSourceFileIsNotSeparatedInPlaceOfTheLoadedAudio`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/feature-check.log 2>&1` => EXIT=0, every gate PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length). This supersedes the round-1 "gates BLOCKED" note.
- The proof manifest artifacts now use only the allowed keys (regression-test: kind, test_file, test, red_command, red_exit, green_command, green_exit; screenshot: kind, path, sha256, note). The regression-test artifact is unchanged from round 2 (red EXIT=8, green EXIT=0).

Delegation (round 3): Haiku ran the green build, ctest, GUI harness and sha256sum; I checked the logs and the PNG and ran feature_check myself.
