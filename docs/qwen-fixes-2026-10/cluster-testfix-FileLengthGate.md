ALREADY-FIXED

## Finding

`cluster testfix-FileLengthGate`, from Luna's patrol: "train: test FileLengthGate fails on the train branch". No file or line was given, so the gate's own failure message had to be reproduced.

## Verdict and evidence

The finding was true on the train tip it names, and the train has since repaired it by itself. The branch's own attempt at a fix (commit `32aaa83dc6`, which moved six `MasteringTest` slot definitions into `tests/src/core/MasteringTestParts1.h`) does not change the gate's verdict, so it is reverted here (`39f9c527f7`) and the branch's product bytes are the train's again.

1. **Red at the tip the finding names.** `git show a4b87179d5:tests/src/core/MasteringTest.cpp` measures **541 code lines** (740 physical) with the gate's own counting rules (`logs/measure-1-content.log`). 541 > 500, so FileLengthGate was red there.
2. **Green on the train this branch is merged with.** The merged tip, `050/m0-train-61` @ `30e6778447`, carries the same file at **500 code lines** (689 physical), and a file exactly at the limit passes: `tests/file-length-gate.sh:226` is `[[ "$n" -gt "$LIMIT" ]] || continue`, so 500 is not "over". The worktree file after this branch's revert is byte-identical to the train's (`cmp` → `IDENTICAL` in `logs/measure-1-content.log`; `git diff 30e6778447 -- tests/src/core/MasteringTest.cpp tests/fork-sources.txt tests/all-sources.txt` prints nothing, EXIT=0). The file is measured, not exempt: `tests/fork-sources.txt:2961` lists it, and `tests/file-length-exempt.txt` holds only `tests/src/core/MixerConcurrencyTest.cpp`.
3. **The branch's split was not the fix.** Reversing it (`git apply -R .../logs/fix.patch`, EXIT=0) leaves the four files it touched byte-identical to the train tip, and `bash tests/file-length-gate.sh --check` **still exits 0** (`logs/gate-red-1-filelength-direct.log`: `file-length-gate: 2937 fork-scope sources measured; 4 exceed 500 code lines` / `PASS (check mode: no regressions; baseline not written)`). A change the gate passes with and without cannot be the fix, and no regression test can be made to fail without it.
4. **The gate is not blind to this file.** With the gate's own `FILE_LINE_LIMIT` knob at 499 (no repository change, `--check` so nothing is written), it exits **1** and names the file: `REGRESSION: new file over 499 lines: tests/src/core/MasteringTest.cpp (500)` and `FAIL: file-length ratchet regressed (check mode: baseline not written)` (`logs/gate-9-failure-path-499.log`).

## What changed on this branch

- `39f9c527f7` reverts `32aaa83dc6`. It restores the train's `tests/src/core/MasteringTest.cpp`, deletes `tests/src/core/MasteringTestParts1.h`, and removes its two manifest entries. After it, `git diff 30e6778447 -- <those files>` is empty.
- This report.

No baseline was re-anchored, no limit, exemption or manifest entry added, and no product code changed.

## Test matrix

| path | how it was exercised | result |
| --- | --- | --- |
| normal path: fork scope, 2937 sources | `ctest -R '^(FileLengthGate\|MasteringTest)$' --output-on-failure` from `build/tests` | 2/2 passed, EXIT=0 (`logs/test-4-traincontent-green.log`) |
| failure path: a file over the limit | `FILE_LINE_LIMIT=499 bash tests/file-length-gate.sh --check` | EXIT=1, names `tests/src/core/MasteringTest.cpp (500)` (`logs/gate-9-failure-path-499.log`) |
| exhaustion | not applicable: the gate counts lines in a fixed manifest and allocates nothing bounded; this branch adds no code path | — |
| reconfiguration (`--scope all`, `--scope tools`, `--reanchor*`) | unchanged by this branch: no baseline, manifest, exemption or limit modified | — |
| audio thread | no product code touched; the restored file is a `QTEST_GUILESS_MAIN` fixture, not process/render code | — |
| platform (Qt 5.15 / Qt 6, MSVC / POSIX) | the restored file is the train's own single-translation-unit C++ (`MasteringTest.cpp` + `MasteringTest.moc`); no Qt-6-only API, no platform header, no new build input | — |

## Commands and exit codes (all from this session)

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cd build/tests && ctest -R FileLengthGate --output-on-failure` (branch with the split) | 0 | `logs/test-2-filelengthgate-repro.log` |
| 2 | `cmake --build build --target MasteringTest -j4` | 0 | `logs/build-20-green-masteringtest.log` |
| 3 | `cd build/tests && ctest -R 'Mastering\|FileLengthGate' --output-on-failure` | 8 | `logs/test-3-mastering-and-gate-family.log` |
| 4 | `touch /home/kruzzzzy/.cache/.write-probe-62963` | 1 (`Read-only file system`) | tool output, quoted below |
| 5 | `git diff 32aaa83dc6^ 32aaa83dc6 -- tests/ > .../logs/fix.patch` | 0 | `logs/fix.patch` |
| 6 | `git apply --check -R .../logs/fix.patch` | 0 | tool output |
| 7 | `git apply -R .../logs/fix.patch` | 0 | tool output (`REVERSE_APPLY_EXIT=0`) |
| 8 | `bash tests/file-length-gate.sh --check` (split reversed) | **0** | `logs/gate-red-1-filelength-direct.log` |
| 9 | `git diff --stat 30e6778447 -- tests/src/core/MasteringTest.cpp tests/src/core/MasteringTestParts1.h tests/fork-sources.txt tests/all-sources.txt` (split reversed) | 0 (empty) | tool output |
| 10 | `cmake --build build --target MasteringTest -j4` (train content) | 0 | `logs/build-21-traincontent-masteringtest.log` |
| 11 | `cd build/tests && ctest -R '^(FileLengthGate\|MasteringTest)$' --output-on-failure` | **0** | `logs/test-4-traincontent-green.log` |
| 12 | `git commit` (revert of `32aaa83dc6`) | 0 | `39f9c527f7` |
| 13 | `FEATURE_CHECK_LOG_DIR=... python3 .../feature_check.py <worktree>` | **0** (`RESULT: PASS`) | `logs/gates-8-feature-check.log` |
| 14 | `FILE_LINE_LIMIT=499 bash tests/file-length-gate.sh --check` | 1 | `logs/gate-9-failure-path-499.log` |
| 15 | code-line measurement of `a4b87179d5` / `4a2f1a27cf` / `30e6778447` / worktree, plus `cmp` | 0 | `logs/measure-1-content.log` |
| 16 | `cd build/tests && ctest -R '^MasteringSequenceTest$' --output-on-failure` (current tree = merged train content) | 8 | `logs/test-5-sequences-cache-readonly.log` |

`logs/measure-1-content.log`:

```
a4b87179d5 code_lines=541 physical=740
4a2f1a27cf code_lines=500 physical=689
30e6778447 code_lines=500 physical=689
worktree(today) code_lines=500 physical=689
cmp train-tip-vs-worktree: IDENTICAL
```

`logs/gate-red-1-filelength-direct.log` (the run that closes the finding — the branch's fix reversed):

```
file-length-gate: 2937 fork-scope sources measured; 4 exceed 500 code lines
...
PASS (check mode: no regressions; baseline not written)
```

`logs/test-4-traincontent-green.log`:

```
1/2 Test #146: MasteringTest ....................   Passed    7.88 sec
2/2 Test #934: FileLengthGate ...................   Passed   20.03 sec
100% tests passed out of 2
```

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable to this verdict, and that is the finding's outcome: there is no product change left to revert. The gate the finding names passes *with* the branch's split (`#1`, EXIT=0) and *without* it (`#8`, EXIT=0) and on the reverted, train-identical tree (`#11`, EXIT=0). It still fails on a genuinely over-limit file (`#14`, EXIT=1, naming `tests/src/core/MasteringTest.cpp (500)`), so the pass is not a blind pass. Claiming FIXED here would have needed a red run that does not exist.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
`tests/file-length-gate.sh` counts code lines of the files listed in `tests/fork-sources.txt` with `awk` and compares them with a committed baseline; there is no timing, sleep, thread or clock. The only environment input used in this session is the gate's documented `FILE_LINE_LIMIT` override in command `#14`; the repository's limit stayed 500.

**ASK: The fix is at the cause and complete: every caller and sibling checked.**
The cause was one test file over the 500-code-line ratchet at train tip `a4b87179d5` (541). The merged train carries it at 500 (`logs/measure-1-content.log`) and the gate's comparison accepts exactly-at-limit (`tests/file-length-gate.sh:226`). Siblings checked: the other measured sources (2937 in the same run, 4 over the limit and all grandfathered), the other two scopes (`all`, `tools`) and the exemption list, none of which this branch touches; the four files the branch's split touched are byte-identical to the train's after the revert.

**ASK: No collateral damage: old projects and saved data still load as before; no limit or check hits other callers.**
No product, data, save or load path is touched: the branch's only change against the train is this report (`git diff 30e6778447 --stat -- tests/` is empty after `39f9c527f7`). `MasteringTest` — the test whose file moved — passes on the restored file (`#11`). No baseline entry, exemption, manifest line or gate limit was added, moved or re-anchored.

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or intended contract that shows it.**
`tests/file-length-gate.sh:226` — `[[ "$n" -gt "$LIMIT" ]] || continue` — a measured count of exactly 500 is not over the 500 limit, so the train's `tests/src/core/MasteringTest.cpp` (500 code lines, measured in `logs/measure-1-content.log`) passes; `tests/fork-sources.txt:2961` shows the file is in the measured set, not exempt; the historical red is the same file at `a4b87179d5` with 541 code lines.

## Other findings

- `MasteringSequenceTest` (CTest #404) fails on this host for an environment reason, not a code one: its cases report `the mastering template could not be written to /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt`, and `touch /home/kruzzzzy/.cache/.write-probe-62963` prints `Read-only file system` (EXIT=1). It fails the same way on the tree as it stands now, which is byte-identical to the merged train (`#16`: 3 passed, 6 failed, EXIT=8, same message). Commands `#3` and `#16` are red for that reason alone.
- `tests/src/core/MasteringTest.cpp` sits exactly at the limit on the train (500/500), so the next appended test case turns FileLengthGate red again. A note for the train owner, not a change made here.
