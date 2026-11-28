FIXED

# Cluster 3664 - closing one tuner window turns off every tuner window

## Verdict: REAL

`TunerTap` is one process-wide tap (`TunerTap::instance()`), and `TunerWindow::~TunerWindow()`
(src/gui/WorkspaceWindows.cpp, was line 257-260) set it to `Off` unconditionally.

The only product path that creates a window is `window.tuner` -> `openDialog<gui::TunerWindow>`
(src/gui/ControlCommandsWorkspace.cpp:172). `raiseOpen` (ControlCommandsWorkspace.cpp:136-147) reuses an open
window, but skips a window that is hidden and "waiting for its deferred delete" (line 141). So the bug is reachable:
close tuner A (`WA_DeleteOnClose`, destroyed later), run `window.tuner` again (new window B, source still `input`),
then A's deferred delete runs and switches the tap off under B. Two windows built directly (as the test does) hit it too.

## Fix

`src/gui/WorkspaceWindows.cpp`: a GUI-thread live-window counter (`liveTunerWindows()` in an anonymous namespace),
incremented in the constructor and decremented in the destructor. The tap is set to `Off` only when the count reaches 0.
`include/WorkspaceWindows.h`: doc comment now says closing the last tuner window switches it off (no declaration change).
Nothing on the audio thread, no new command, no saved data touched.

## Regression test

`tests/src/gui/WorkspaceAccessTest.cpp`, slot `closingOneTunerWindowKeepsTheOtherListening`: opens two `TunerWindow`s,
destroys the inner one, expects `tuner.get_state` source still `input`, then destroys the last and expects `off`.
No timing or sleeps. Existing `theTunerWindowListensWhileOpen` still covers the single-window case.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3664.r1/logs)

Step 4b order (fix removed first, as the test must fail without it):
- `git diff -- src/gui/WorkspaceWindows.cpp include/WorkspaceWindows.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0
- RED: `cmake --build build -j4 --target zene WorkspaceAccessTest > build-red.log 2>&1` EXIT=0
- RED: `cd build/tests && ctest -R WorkspaceAccessTest --output-on-failure > test-red.log 2>&1` EXIT=8:
  `FAIL! closingOneTunerWindowKeepsTheOtherListening()  Actual "off"  Expected "input"  Loc: WorkspaceAccessTest.cpp(413)`; 26 passed, 1 failed.
- `git apply .../logs/fix.patch` EXIT=0
- GREEN: `cmake --build build -j4 --target zene WorkspaceAccessTest > build-green.log 2>&1` EXIT=0
- GREEN: `cd build/tests && ctest -R 'WorkspaceAccess|ControlCommandsWorkspace|Tuner' --output-on-failure > test-green.log 2>&1` EXIT=0
  (after also building `TunerTapTest`, `build-tuner-green.log` EXIT=0; first ctest run was EXIT=8 only because TunerTapTest was not built).
  WorkspaceAccessTest 27 passed, 0 failed (direct run log `wsaccess-direct.log`); TunerTapTest 5 passed. No test matches `ControlCommandsWorkspace`.
- GUI harness: `python3 -I logs/tuner_gui_driver.py build/zene logs > gui-harness.log 2>&1` EXIT=0: `window.tuner` twice (raises the one
  window), `tuner.get_state` source `input`, `window.screenshot` -> `logs/tuner-open.png`
  (sha256 c50f76575085fd1baee54ef83bd3735c64f6b91b3f658962c29fb6a5f2735f26).
  This shows the open state only; the close-then-reopen race is covered by the unit test, not by the socket harness.

## Gates (step 5): BLOCKED, not run

`python3 .../qwen/feature_check.py <worktree> > gates.log 2>&1` EXIT=1. It died before any gate ran:
`bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`
(its own baseline checkout is refused by the guard). I did not work around it. Checked by hand instead: the new code is
one tiny function (CCN 1) and constructor/destructor edits of 1-2 lines; no new file; `src/gui/WorkspaceWindows.cpp` and
the test file are already registered (fork-NEW / upstream-modifications.txt:5325), so no registration change.

## Delegation

Haiku ran the RED build+test and the GREEN build+test (and the extra TunerTapTest build); I checked the RED log myself
(test-red.log lines 26-30) and re-read the diff. I did the driver script, fix, test and report.

## Other findings

None.

## Self-check

- Red/green: with the product change reverted (`git apply -R fix.patch`) ctest EXIT=8 and the slot fails (test-red.log:27-30);
  with it applied ctest EXIT=0 (test-green.log), WorkspaceAccessTest 27 passed.
- Deterministic: two `TunerWindow` objects built and destroyed on the stack in a fixed order; `tuner.get_state` is read
  synchronously. No timers waited on, no sleeps, no threads. The 100 ms refresh timer is never needed for the assertions.
- Complete: `TunerWindow` is constructed only at ControlCommandsWorkspace.cpp:172 (via `openDialog`) and in tests; the
  `TunerTap::setSource(Off)` call was in the destructor only (tuner.set from the buttons and the command is unchanged and
  still switches source on request). Every construction increments the counter and every destruction decrements it, so the
  count stays consistent even when a window is destroyed without being shown.
- Collateral: no saved data, project file or command schema involved; the first-window behaviour (source Off -> input) and
  the last-window-closes -> Off behaviour are unchanged (`theTunerWindowListensWhileOpen` still passes). The counter is
  GUI-thread only; nothing runs on the audio thread (no lock/alloc added there). Races reasoned about only in the design
  (local TSan unavailable): all construction/destruction happens on the GUI thread.
- Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
- Gates: see "Gates (step 5): BLOCKED" above; the submit check's own gates line fails for the same guard refusal.

## Round 2

The round-1 manifest was refused because the screenshot artifact carried extra `command`/`exit` fields; the schema
allows only `kind`, `path` and `sha256` there. The manifest is rewritten (`3664.r2/logs/proof.json`). The product code is unchanged
since round 1 (commit 4ac4ff4e47). I re-ran the GUI harness against the current `build/zene`:
`python3 -I 3664.r2/logs/tuner_gui_driver.py build/zene 3664.r2/logs > gui-harness.log 2>&1` EXIT=0; screenshot
`tuner-open.png` sha256 c50f76575085fd1baee54ef83bd3735c64f6b91b3f658962c29fb6a5f2735f26.
Gates were re-tried: `feature_check.py <worktree> > 3664.r2/logs/gates.log 2>&1` EXIT=1, the same bunny-guard refusal of its
baseline `git checkout --detach` (still BLOCKED; not worked around). The red/green runs above were not repeated: they were run in round 1
(logs in `3664.r1/logs`) on the same product code.
