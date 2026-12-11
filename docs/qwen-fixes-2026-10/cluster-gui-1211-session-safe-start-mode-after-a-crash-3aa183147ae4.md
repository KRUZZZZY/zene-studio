FIXED

# cluster gui-1211-session-safe-start-mode-after-a-crash-3aa183147ae4

Safe start named the crashed session's project in its notice but never opened it: with
`app.openlastproject` disabled, accepting "Start in Safe Mode" opened the default project.
Safe start now reopens the project the crash marker names, with third-party plug-ins
skipped, regardless of the open-last-project preference.

## The bug, and the evidence it is real

- `include/SafeStart.h:43-48` specifies the contract: after an abnormal exit "the next
  launch sees it and loads **the project** with THIRD-PARTY PLUGIN INSTANCES SKIPPED".
- `src/core/main.cpp` (pre-fix) loaded a startup project only from `fileToLoad` (command
  line / queued / accepted recovery) or, when `app/openlastproject` was set, the first
  recent project; otherwise `createNewProject()`. `safestart::lastSession().projectPath`
  was read only for the notice text (`src/gui/SafeStartPrompt.cpp:42`) and the stderr
  line (`src/core/main.cpp:396-401`) — never as the startup file.
- Reproduced before the fix (RED, below): marker + `crashed.mmp`, no command-line
  project, preference unset → `safestart.get_state.project_path == ''`, `skipped == []`.
- Verdict: **REAL**.

## The fix

- `src/core/main.cpp` (in the GUI startup chain, after the explicit-file and import
  branches, before the open-last-project branch): when `safestart::safeStartActive()`
  and the marker names a project, and no offered recovery is pending, that project is
  loaded — subject to the same existence and non-template (`.mpt`) checks the
  recent-projects branch already applies; a missing or template marker project falls
  through to the unchanged recent-or-new logic. Explicit command-line/queued files,
  imports and offered recoveries keep their existing precedence (they sit in earlier
  branches); an acknowledged crash is not a safe start, so it never forces the reopen.
- Nothing persisted changes: the marker lifecycle, save/load format and the
  load-time predicate are untouched. No control command added. No audio-thread code
  touched (startup-path only).

## Test matrix (before editing)

| path | what it means | where |
|---|---|---|
| normal | marker names an existing project, no CLI file, preference off → marker project reopened, third-party instance skipped | `tests/control-safe-start-prompt.py` case `case_safe_start_reopens_the_marker_project` |
| failure | no marker → default project, nothing skipped (negative control) | `case_no_marker_no_reopen`, existing `case_without_a_marker` |
| reconfiguration / precedence | explicit CLI project still wins and loads under the skip (existing `case_after_a_crash`); recovery/import branches unchanged and outrank the marker branch | existing ctest family |
| audio thread | none: GUI startup path only | — |
| platforms | plain Qt (`QFileInfo`), no Qt-6-only API | — |

## Commands and exit codes (logs in `…/gui-1211-…r1/logs/`)

```
python3 -m py_compile tests/control-safe-start-prompt.py        -> EXIT=0          (pre-check)
cmake --build build --target zene -j4                           -> EXIT=0          build-1.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/red-evidence
   (first run: libmidiexport.so not built yet)                   -> EXIT=1          test-1-red.log
cmake --build build --target midiexport -j4                     -> EXIT=0          build-2.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/red-evidence
   -> "safe start reopens the project the crash marker names FAILED - ''" and
      "and its third-party instance was skipped on that load FAILED - skipped=[]"
                                                                -> EXIT=1          test-2-red.log
cmake --build build --target zene SafeStartTest SafeStartPromptTest SafeStartLoadPathTest -j4
                                                                -> EXIT=0          build-3.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/green-evidence
                                                                -> EXIT=0          test-3-green.log
ctest -R SafeStart --output-on-failure (from build/tests)       -> EXIT=0, 4/4    test-4-ctest.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/gui-proof --active-window-proof
                                                                -> EXIT=0          test-7-gui-proof.log
python3 .../feature_check.py <worktree>                         -> EXIT=0, RESULT: PASS   gates-1.log
```

## 4b — the test catches the bug (product patch reversed, then restored)

Product file: `src/core/main.cpp`.

```
git diff -- src/core/main.cpp > <logs>/fix.patch                -> DIFF_EXIT=0
git apply -R <logs>/fix.patch                                   -> REVERSE_EXIT=0
cmake --build build --target zene -j4                           -> BUILD_EXIT=0    build-4-reverted.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/red2-evidence
   -> EXIT=1, "FAIL: 2 check(s) did not hold: safe start reopens the project the
      crash marker names; and its third-party instance was skipped on that load"
                                                                -> EXIT=1          test-5-red2.log
git apply <logs>/fix.patch                                      -> APPLY_EXIT=0
cmake --build build --target zene SafeStartTest SafeStartPromptTest SafeStartLoadPathTest -j4
                                                                -> BUILD_EXIT=0    build-5-restored.log
python3 tests/control-safe-start-prompt.py build/zene <logs>/green2-evidence
                                                                -> TEST_EXIT=0     test-6-green2.log
```

The failure is behavioural, not a compile error: with the patch reversed the driver
runs, reads `project_path == ''` from `safestart.get_state`, and fails.

## GUI proof

`--active-window-proof` run (vnc QPA, real startup, no command-line project):
`EXIT=0` (`test-7-gui-proof.log`). I read both screenshots:

- `logs/gui-proof/crash/safe-start-notice-crash.png`, sha256
  `92ff9495adca7b055a201da960d7277a5dc3fa284992e45f0167a70c313bf43a` (500 px): the
  safe-start notice naming the marker's project, buttons "Start in Safe Mode" /
  "Load Plug-ins Anyway" — the active window, so the real startup path showed it.
- `logs/gui-proof/reopen/arranger-reopen.png`: the arranger after the no-command-line
  safe relaunch — tempo 140, the fixture's "third party" track present, i.e. the
  marker's project was reopened (with its third-party instance skipped, per
  `test-7-gui-proof.log`).

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
RESULT: PASS   -> EXIT=0   gates-1.log
```

`src/core/main.cpp` and `tests/control-safe-start-prompt.py` were already registered
(modifications recorded for main.cpp in `tests/upstream-modifications.txt`; the driver
is the existing `ControlSafeStartPrompt` ctest), so gates PASS with no new
registration. No new product file, no new control command.

## Self-check

1. **Regression fails without the fix, passes with it.** Reversed patch: reverted
   build `BUILD_EXIT=0`, driver `EXIT=1` with the two gui-1211 checks FAILED and
   `project_path == ''` (`test-5-red2.log`). Restored: `APPLY_EXIT=0`, build
   `BUILD_EXIT=0`, driver `EXIT=0` (`test-6-green2.log`), and `ctest -R SafeStart`
   `EXIT=0`, 4/4 (`test-4-ctest.log`). The driver starts the real binary and reads
   `safestart.get_state`; it never calls a startup helper.
2. **Deterministic.** The driver uses the harness's bounded socket polls
   (`wait_for_socket` / `wait_ready` on `control.ping`); there is no `sleep` and no
   timing assertion in the new cases. Inputs are fixed: planted marker
   (`pid=4242`), fixture project, preference unset. No wall-clock value is asserted.
3. **Fix at the cause, complete.** The cause was the startup branch order/content in
   `src/core/main.cpp`: the marker's project was never a startup candidate. The new
   branch sits after explicit-file/import/queued handling and before the
   open-last-project preference, gated on `safeStartActive()`, a non-empty marker
   project and no offered recovery. Siblings checked: the recent-projects branch
   (unchanged fallback, same exists/`.mpt` rules), the recovery branch (still
   outranks), the import branch (still outranks), and the notice
   (`src/gui/SafeStartPrompt.cpp`, unchanged — it already named the project).
4. **No collateral damage.** No persisted format touched; marker lifecycle unchanged
   (the existing cases assert `marker.exists` and the skip). No limit or check added,
   so no legitimate caller is rejected. Behaviour outside safe start is unchanged:
   the new branch is unreachable unless a crash marker was found and not acknowledged.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict FIXED. The
   REAL evidence is the RED run above plus `include/SafeStart.h:43-48` against the
   pre-fix `src/core/main.cpp` chain.
6. **Sibling `safestart` commands consistent.** No command id, argument or schema
   changed (`safestart.get_state`, `safestart.set_skip`, `safestart.acknowledge`,
   `safestart.clear` untouched); the control-commands snapshot is unmoved and
   `ControlSafeStartPrompt` passes (`test-4-ctest.log`). The reopen uses the existing
   `safestart::lastSession()` read, the same record `get_state` reports as
   `previous_session`/`project_path`.

## Other findings

- The marker's project path is capped at 512 bytes on write/read
  (`include/SafeStart.h:134`); a crashed session whose project path exceeded the cap
  would be truncated in the marker and could fail the existence check on relaunch,
  falling back to recent-or-new. Pre-existing bound, outside this bug; noted only.

Not run: the full ctest suite — only the `SafeStart` family (4/4) plus the gates.
