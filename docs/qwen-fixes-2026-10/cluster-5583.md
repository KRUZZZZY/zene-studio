ALREADY-FIXED

5583: ALREADY-FIXED. "Applying a chain preset can destroy the old chain before failing" (`src/core/ControlChainPresetSupport.cpp:363`; that is the historical line, and the function now starts at line 450).

## Evidence (code on this branch, bugs/qwen-5583)

- `src/core/ControlChainPresetSupport.cpp:452-470`: every preset device is resolved to a loadable catalogue entry first. Any refusal returns before the live chain is touched.
- `src/core/ControlChainPresetSupport.cpp:472-505`: each device is instantiated into a scratch `EffectChain stagedChain(nullptr)` (line 476), not into the live chain. Its state is then restored through `controlRestoreDeviceState` (line 498). Each failure path returns before the live chain is touched:
  - a constructor failure (line 481)
  - `!isOkay()` (line 487)
  - an invalid state document (line 499)

  The scratch chain is destroyed on return and frees only the partial replacement.
- `src/core/ControlChainPresetSupport.cpp:507-514`: the live chain's effects are dropped only after the complete replacement is staged and restored.
- `src/core/ControlChainPresetSupport.cpp:516-531`: ownership moves from the scratch chain to the live chain in this order: `stagedChain.removeEffect` → `setParent(chain)` → `appendEffect`.
- Callers: every path into the function sees the staged behaviour.
  - `src/core/ControlCommandsChainEdit.cpp:117-118`: `chain.apply` returns on failure before `addUndoStep` (line 123), so a failed apply records no history.
  - `src/core/ControlCommandsChainEdit.cpp:128`: the redo lambda calls the same staged function.
- The fix landed in `9c7a95196e` ("WIP: Luna in-progress state at Space Bunny takeover"), which is the first commit on this branch whose history contains `stagedChain` (`git log -S stagedChain -- src/core/ControlChainPresetSupport.cpp`). It is documented as cluster 93 in `docs/bunny-fixes-2026-10-05/presets/takeover.md:28-56`.
- Existing regression test: `tests/src/core/ControlChainPresetTest.cpp:488-517`, `aFailedApplyKeepsTheOriginalDevicesAndHistory`. It covers the finding's exact scenario: a preset whose device identities resolve, but whose second device's state document is invalid. It asserts `invalid_args`, an unchanged chain and an unchanged journal serial.

## Commands run this session (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5583.r1/logs)

1. `cmake --build build --target zene ControlChainPresetTest -j4 > build-1.log`: EXIT=0. `ctest -R '^ControlChainPresetTest$' --output-on-failure > test-1.log`: EXIT=0.
   - `test-1-verbose.log` shows the target case **skipped** ("this build exposes no loadable built-in instrument"), because no instrument plugin was built. So that run proves nothing on its own.
2. `cmake --build build --target zene ControlChainPresetTest tripleoscillator amplifier -j4 > build-2.log`: EXIT=0. `ctest -R '^ControlChainPresetTest$' -V > test-2.log`: EXIT=8.
   - `70: PASS   : ControlChainPresetTest::aFailedApplyKeepsTheOriginalDevicesAndHistory()`
   - The only failure is `aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues` (`loadEffects(source, 2, &ids)` returned 1, expected 2 at `ControlChainPresetTest.cpp:592`). That case needs two loadable effect plugins and only `amplifier` was built, so it is unrelated to this finding (see Other findings).
3. Proof that the test catches the bug, by temporarily reintroducing the pre-fix order. The mutation was a drop loop (`while (!chain->effects().empty()) { removeEffect; deleteLater; }`) inserted before `ScopedJournalMute` and staging, saved as `mutation.patch`:
   - RED: `cmake --build build --target zene ControlChainPresetTest tripleoscillator amplifier -j4 > build-red-1.log`: EXIT=0. `ctest -R '^ControlChainPresetTest$' -V > test-red-1.log`: EXIT=8.
     - `FAIL!  : ControlChainPresetTest::aFailedApplyKeepsTheOriginalDevicesAndHistory() 'chainUnchanged && historyUnchanged' returned FALSE. (failed apply left chain unchanged=0 and history unchanged=0)`, Loc `ControlChainPresetTest.cpp(514)`
   - `git apply -R mutation.patch`: EXIT=0. `git diff --stat`: EXIT=0 with no output, so the tree was clean again.
   - GREEN: `cmake --build ... > build-green-1.log`: EXIT=0. `ctest -R '^ControlChainPresetTest$' -V > test-green-1.log`: EXIT=8, from the unrelated two-effect case only. It shows `70: PASS   : ControlChainPresetTest::aFailedApplyKeepsTheOriginalDevicesAndHistory()`.
   - Target case alone on the restored tree: `build/tests/ControlChainPresetTest aFailedApplyKeepsTheOriginalDevicesAndHistory > test-green-2.log`: EXIT=0 (`Totals: 3 passed, 0 failed, 0 skipped`).

No product code is changed by this job, so no new test was added. The existing test already fails without the fix and passes with it, as step 3 shows.

## Test matrix

| Path | Covered by | Result |
|---|---|---|
| Normal apply | `aCapturedChainAppliesToASecondTrack...` | Not exercised here: it needs two effect plugins (see Other findings) |
| Failure: invalid state document | `aFailedApplyKeepsTheOriginalDevicesAndHistory` | RED with the mutation, PASS without it (step 3) |
| Failure: unresolvable device | Resolution loop (lines 458-470) runs before staging | By code reading; not re-run separately |
| Exhaustion: oversized chain snapshot | `ControlCommandsChainEdit.cpp:107-114` refuses before apply | By code reading |
| Audio thread | No product change in this job | n/a |
| Platform | No product change in this job | n/a |

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1`: EXIT=1, **BLOCKED by the session guard, not by a gate result.** The script crashed before it printed its table:

```
bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane
subprocess.CalledProcessError: ... returned non-zero exit status 97.
```

The cause is that there is no cached baseline for base `23cd3568d9` in `gate-baselines/`. The script tries to check out the shared baseline tree, and this session's guard refuses that checkout. I did not work around the guard.

The same gate scripts, run directly in the worktree (logs `gate-<name>.log`):

| Gate | Command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| complexity | `bash tests/complexity-gate.sh --check` | 2: "lizard is not installed" (environment) |
| file-length | `bash tests/file-length-gate.sh --check` | 0 |

This job's only changed file is this report, a Markdown file. No complexity or file-length item can be new in my files, so neither ratchet can be red because of this job.

## Self-check

Answers to submit_check (`submit-1.log`, run before the commit; it reported FAIL for the missing commit, the dirty tree and the gates).

1. **The regression test fails with the product change reverted and passes with it.** This job changes no product code, so the "product change" is the existing fix from `9c7a95196e`.
   - With the pre-fix order reintroduced (`mutation.patch`), the target case FAILs: `test-red-1.log`, ctest EXIT=8, `aFailedApplyKeepsTheOriginalDevicesAndHistory` FAIL at `ControlChainPresetTest.cpp(514)`.
   - Reverted, it PASSes: `test-green-1.log`, where the case passes and the binary exits 8 only from the unrelated two-effect case.
   - The case alone: `test-green-2.log`, EXIT=0.
2. **The test is deterministic.** The test (`ControlChainPresetTest.cpp:488-517`) drives `chain.apply` synchronously through the control registry. Its preset is hand-built: a valid document plus the same document with its `<effect>` child removed. It compares the device chain JSON and the journal `topStepSerial()` before and after. It has no timers, sleeps or threads.
3. **The fix is at the cause and complete.** The staging is inside `controlApplyChainPreset` itself (`ControlChainPresetSupport.cpp:472-514`), so every caller gets it. There are only two callers: `ControlCommandsChainEdit.cpp:117` (the command, which records undo only after success, at line 123) and `ControlCommandsChainEdit.cpp:128` (redo). Both appear in the fff search for `controlApplyChainPreset`; the only other hit is the declaration at `include/ControlChainPresetSupport.h:178`.
4. **No collateral damage.** This job changes no product code (`git diff` covers only this report), so loading old projects and saved data is unaffected, and no limit or check was added.
5. **The code that shows ALREADY-FIXED.** `src/core/ControlChainPresetSupport.cpp:476` (scratch `stagedChain`), `:498-504` (the state-restore failure returns before the live chain is touched) and `:507-514` (the live chain is dropped only after staging). The test `tests/src/core/ControlChainPresetTest.cpp:488-517` fails when that order is reversed (item 1).
6. **Gates.** feature_check.py is BLOCKED in this session by the guard on the shared baseline-tree checkout (see Gates). Every in-tree gate it wraps passed when run directly, except complexity, which could not run because lizard is not installed. Unverified: the feature_check table itself, and the complexity ratchet.

## Other findings

- `ControlChainPresetTest::aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues` fails, not skips, when exactly one effect plugin is loadable. It requires `loadEffects(source, 2, ...)`; with only `amplifier` built it gets 1 (`test-2.log`, `ControlChainPresetTest.cpp:592`). With no instrument built it skips. It probably needs a `QSKIP` when fewer than two effects are loadable, or a CI build with more effect plugins. Not changed here.

Delegation:
- Haiku, run 1: built and ran ControlChainPresetTest, and found that the target case skips with no instrument plugin.
- Haiku, run 2: found the plugin target names, built `tripleoscillator` and `amplifier`, and ran the test verbosely.
- Haiku, run 3: ran the RED (mutation) and GREEN (restored) build and test cycle.
- I wrote the temporary mutation, ran the single-function rerun, and did the diagnosis and this report.
- Sonnet was not used, because no product code or test needed writing.
