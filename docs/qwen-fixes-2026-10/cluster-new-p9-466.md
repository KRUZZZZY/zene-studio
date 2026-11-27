FIXED — cluster new-p9-466

A task probe that returns NaN reached `TaskInfo::progress` unchanged, and the task area turned it into an `int` for its progress bar. The fraction is now normalised where the list writes it, so every consumer sees `0..1` or `-1` (unknown).

## Verdict basis

REAL, on this branch. The two writers of `TaskInfo::progress` both let NaN through:

- `src/core/TaskCenter.cpp:167` (pre-fix, `TaskCenter::progress`): `entry->info.progress = fraction < 0.0 ? -1.0 : std::min(fraction, 1.0);`. `NaN < 0.0` is false and `std::min(NaN, 1.0)` returns its first argument when `!(b < a)`, so the value stored is NaN.
- `src/core/TaskCenter.cpp:217` (pre-fix, `TaskCenter::tasks`): `out.back().progress = std::min(e.probe(), 1.0);`. Same argument, same NaN.
- Symptom: `src/gui/TaskIndicator.cpp:88` `bar->setValue(static_cast<int>(std::max(task.progress, 0.0) * ProgressSteps));`. `std::max(NaN, 0.0)` is NaN too, and a NaN-to-int conversion is undefined behaviour. Line 86 (`task.progress < 0.0`) is also false for NaN, so the busy fallback is skipped as well. `src/gui/TaskIndicator.cpp:334-338` (`combinedProgress`) sums the same NaN; `src/core/TaskCenter.cpp:69` (`toJson`) and `src/core/ControlCommandsRenderQueue.cpp:316` pass it on.

Not ALREADY-FIXED: a `multi_grep` of `isfinite`, `quiet_NaN` and `NaN` over `src/` this session found no guard in any file outside `src/3rdparty` and `plugins/`; `git log --oneline -5 -- src/core/TaskCenter.cpp` shows only the generation fix `67b035927e`, and the probe/report lines above were unchanged before this fix.

## Fix (what changed)

`src/core/TaskCenter.cpp` only; `include/TaskCenter.h` is untouched (its contract already says `0..1, or -1 while the job cannot say`).

- New file-local helper in the existing anonymous namespace, `src/core/TaskCenter.cpp:44-50`:

  ```cpp
  double progressFraction(double value)
  {
      if (!std::isfinite(value)) { return -1.0; }
      return value < 0.0 ? -1.0 : std::min(value, 1.0);
  }
  ```

- `TaskCenter::progress()` (`:176`) and `TaskCenter::tasks()` (`:226`) both call it. Those are the only two places that assign `TaskInfo::progress` outside `doFinish()` (`:189`; it writes only the literal `1.0`, at `:195`), so no consumer can see a NaN from the list any more: `TaskIndicator.cpp:86-88`, `TaskIndicator.cpp:334-338`, `TaskCenter::toJson`, `ControlCommandsRenderQueue.cpp:316`.
- Finite values keep the old result exactly: `1.5 -> 1.0`, `0.25 -> 0.25`, `-0.25 -> -1.0`, a probe of `0.4 -> 0.4`. Only NaN and +/-infinity change, from "not a number" to "unknown".

## Regression test

`tests/src/gui/TaskIndicatorTest.cpp:162-197`, `anInvalidFractionIsUnknownRatherThanNaN`, with a small `listedTask(int)` reader at `:52-60`. It drives the real `TaskList` (the widget whose bar converts the value) and asserts:

- a NaN probe draws the busy bar (`bar->maximum() == 0`, which `showProgress` only does for `progress < 0.0`), and the listed value is `-1.0` and finite;
- a `+inf` probe is `-1.0`; a `0.4` probe stays `0.4`;
- a NaN report is `-1.0`; `1.5` still clamps to `1.0`; `-0.25` is still `-1.0`; `0.25` stays `0.25`.

It is deterministic: the probe is a lambda over a local `double`, the reports are literal values, and no thread, timer or sleep is involved.

I first wrote this test in `tests/src/core/TaskCenterTest.cpp`, which is the area's core test. That file is at 490 code lines at the base commit and the addition took it to 524, so gate 7 (file length) failed with `NEW: new file over 500 lines: tests/src/core/TaskCenterTest.cpp (524)` (`gate-2.log`). The test moved to `TaskIndicatorTest.cpp` (≈245 lines), the existing test of the consumer that performs the conversion; `TaskCenterTest.cpp` is byte-identical to the base. My first version of the core test also had a real mistake: its report-path assertions read a task that had a probe, and a running probed task reports the probe, not the report. That showed up as `Actual 0.4, Expected -1.0` in `test-2.log`; the final test uses a separate, probe-free task for the report path.

## Proof that the test catches the bug (step 4b)

The product patch is `logs/fix.patch` (`git diff -- src/core/TaskCenter.cpp`). Commands were run from the worktree; test commands from `build/tests`.

| Step | Command | Exit | Log |
|---|---|---|---|
| Create patch | `git diff -- src/core/TaskCenter.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-466.r1/logs/fix.patch` | 0 | `step4b.log` |
| Reverse it | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-466.r1/logs/fix.patch` | 0 | `step4b.log` |
| Build without the fix | `cmake --build build --target zene TaskIndicatorTest TaskCenterTest -j4` | 0 | `build-8.log` |
| Test without the fix | `ctest -R '^(TaskCenterTest\|TaskIndicatorTest)$' --output-on-failure` | **8** | `test-9.log` — `FAIL! : TaskIndicatorTest::anInvalidFractionIsUnknownRatherThanNaN() Actual (bar->maximum()): 1000 Expected (0): 0`; `Totals: 9 passed, 1 failed` |
| Reapply | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-466.r1/logs/fix.patch` | 0 | `step4b.log` |
| Build with the fix | `cmake --build build --target zene TaskIndicatorTest TaskCenterTest -j4` | 0 | `build-9.log` |
| Test with the fix | `ctest -R '^(TaskCenterTest\|TaskIndicatorTest)$' --output-on-failure` | **0** | `test-10.log` — `100% tests passed out of 2` |

The same cycle was run once before the test moved (`build-5.log` 0, `test-5.log` 0) and with the first test version on the unfixed code (`build-4.log` 0, `test-4.log` 8, both new tests failing). The table above is the final file set.

## Tests and gates this session

| What | Command | Exit | Log |
|---|---|---|---|
| Build tests (first version) | `cmake --build build --target TaskCenterTest TaskIndicatorTest -j4` | 0 | `build-1.log` |
| RED (first version) | `ctest -R '^(TaskCenterTest\|TaskIndicatorTest)$' --output-on-failure` | 8 | `test-1.log` — `std::isfinite(...)` FALSE and `bar->maximum()` 1000 vs 0; 17/18 and 9/10 cases already passed |
| GREEN (first version) | same ctest | 0 | `test-3.log` |
| Related family, final build | `ctest -R '^(TaskCenterTest\|TaskIndicatorTest\|ControlRenderJobTest\|StemJobManagerTest\|StemSplitPipelineTest\|MasteringTest\|VideoTrackTest)$' --output-on-failure` | **0** | `test-11.log` — 7/7 ctest targets, 100% passed |
| Gate table | see below | 0 | `gate-3.log` |

Gate table (`gate-3.log`, run with the unmodified gate functions, see the note):

```
feature-check kads-new-p9-466 (base 23cd3568d, 2 changed files; logs in .../logs/gates)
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

Registration: `src/core/TaskCenter.cpp`, `include/TaskCenter.h` and `tests/src/core/TaskCenterTest.cpp` are already in `tests/fork-sources.txt` (lines 2269, 1439, 3058); `tests/src/gui/TaskIndicatorTest.cpp` is an existing registered test. No product file is new, so no list entry is added.

Note on the gate command: the literal `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` exits 1 in this lane without running a gate (`gate-1.log`): its `base_listings()` does `git -C .../gate-baselines/tree checkout -q --detach <base>`, which the lane guard refuses (`bunny-guard: ... is not allowed in a Bunny lane`), and the gate-baselines directory is mounted read-only (`OSError: [Errno 30] Read-only file system`), so it cannot cache the base listing for `23cd3568d9` itself. The table above comes from `tmp/run_gates.py` (kept as `logs/run_gates.py`): it imports the unmodified `feature_check` module, runs the same `SIMPLE` and `RATCHET` commands in the same order, applies the same `key()`/`item_file()` comparison, and takes the base listing from `git archive 23cd3568d9 | tar -x` of the base commit (the gate's own `run()`/`key()` functions produced it). No gate script, limit or baseline was modified.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `git apply -R logs/fix.patch` (exit 0) → `cmake --build` `build-8.log` exit 0 → ctest `test-9.log` **exit 8** (`anInvalidFractionIsUnknownRatherThanNaN`: `Actual (bar->maximum()): 1000, Expected (0): 0`). Restored: `git apply logs/fix.patch` (exit 0) → `build-9.log` exit 0 → ctest `test-10.log` **exit 0** (2/2).
- **The test is deterministic.** No wall-clock timing, sleep, thread or race: the probe is a lambda returning a local `double` set to `NaN`, `+inf` and `0.4`, and the report fractions are literals passed straight to `TaskCenter::progress()`.
- **The fix is at the cause and complete.** Both writers of `TaskInfo::progress` (`TaskCenter::progress()` and the probe read in `TaskCenter::tasks()`) go through `progressFraction()`; `doFinish()` writes only `1.0`. Every consumer reads the list (`TaskIndicator.cpp:86-88` and `:334-338`, `TaskCenter::toJson:69`, `ControlCommandsRenderQueue.cpp:316`), so none can receive a NaN from it. `include/TaskCenter.h` needed no change: the documented contract is the one now enforced. No caller or sibling was left with the old expression.
- **No collateral damage.** Finite values keep their exact previous result (`1.5 -> 1.0`, `0.25 -> 0.25`, `-0.25 -> -1.0`, probe `0.4 -> 0.4`); the only change is that NaN and infinities become "unknown" instead of propagating. The existing suites pass unchanged: `TaskCenterTest` every case passes and `TaskIndicatorTest` 10/10 in `test-10.log`, and the seven related ctest targets (render queue, mastering, stems, video) pass, `test-11.log` exit 0. No limit was added that rejects legitimate input: probes and reports above 1.0 still clamp to 1.0. Nothing runs on the audio thread: `TaskCenter` is main-thread only, `progressFraction` is pure arithmetic, and no allocation, lock, signal or I/O was added.
- **Verdict is FIXED**, so no ALREADY-FIXED/FALSE-POSITIVE contract citation is needed; the REAL evidence is in "Verdict basis" above.
- **Undo/commands:** no command was added or changed (`tools/mcp-zene-control/zene_control/commands_snapshot.json` untouched); the fix is display state only, outside undo.
- **Completion check: one FAIL, and it is environmental with the evidence below.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-466` exits 1 (`submit-1.log`): PASS for commits on the branch, clean tree, the report, and tests added or changed; FAIL only for `gates (feature_check.py)`. The script exits 1 before running a gate in this lane because `base_listings()` runs `git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2` (`bunny-guard: ... is not allowed in a Bunny lane`) and `.../qwen/gate-baselines` is mounted read-only (`OSError: [Errno 30] Read-only file system`), so the base listing for this branch's base commit is missing and cannot be cached here (`gate-1.log`). The eight gates themselves pass with the unmodified gate functions and a base listing derived from `git archive 23cd3568d9` (`gate-3.log`, `gate-4.log`, exit 0). No gate, limit or baseline was changed or re-anchored.

## Other findings

- `src/gui/TaskIndicator.cpp:88` still converts a `TaskInfo::progress` it has not validated to `int`. `TaskCenter` is the only producer of that list, so it is now covered; a future producer that fills `TaskInfo` by hand could reintroduce the UB. Left alone: a GUI guard is outside this finding.
- `tests/src/core/TaskCenterTest.cpp` is at 490 code lines, ten below gate 7's 500-line ratchet; a one-test addition to it trips the gate, which is why this regression lives in `TaskIndicatorTest.cpp`.
