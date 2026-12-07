FALSE-POSITIVE

# Cluster gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181 — "Running audio output is not identified in the workspace"

- Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181`
- Branch: `bugs/qwen-gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181`, base `005dcb2171`
- Product change: **none**. This commit adds only this report; the product tree is identical to the base.
- Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181.r1/logs/`

## What the sweep recorded (same run, the finding's own evidence)

The finding comes from the flip probe of one control. The run's own verdict file holds two records for
`menu-navigate|menu item|Fit Loop` (`verdicts.jsonl`, run `050/m0-train-57`):

| record | verdict | saw |
|---|---|---|
| the control check (`menu-navigate\|menu item\|Fit Loop\|…`) | **PASS** | "The arranger timeline zooms in to show the loop bounds across the available width." |
| the heuristic probe (`flip\|menu-navigate\|menu item\|Fit Loop\|…\|D-FRS4`) | FAIL | "check D-FRS4, severity ugly: Screenshot 1: no active audio device is identified in the visible workspace; environment-suspect." |

So the menu item did exactly what its contract says (`results.jsonl`, `expected`: "The arranger zooms and
scrolls to fit the timeline loop bounds across its width", `outcome: clicked`, pair `shots/0252-pair.png`).
The FAIL is the probe that asks the judge whether *any* D-FRS first-impression rule fires on the whole screen
after the click — it is not a check of the control. The judge wrote "environment-suspect" itself, and the
probe fired for unrelated controls in the same run: `flip|main|check box|Play|…|D-FRS4`,
`flip|tab-pattern|check box|Arm the track for recording|…|D-FRS4`, `flip|menu-file|menu item|Run Script...|…|D-FRS4`,
`flip|menu-view|menu item|Pattern Editor|…|D-FRS4`, `flip|menu-window|menu item|Layouts|…|D-FRS4`
(the queued run has two copies of this same condition: this cluster and
`gui-1201-menu-file-run-script-d-frs4-005dcb217181`). The run's triage split on the same condition: `"real":true`
in `triage-6.runner.log` (Pattern arm, Run Script) and `triage-8.runner.log` (this Fit Loop copy), `"real":false`
in `triage-5.runner.log` (Play header), `triage-7.runner.log` (Pattern Editor view) and `triage-9.runner.log`
(Layouts, "No defect established: … audio-device status is surfaced in CPU diagnostics and Settings > Audio.").
The queue kept the `real:true` copies, which is why it arrived here.

## Why it is not a defect, and not this control

1. **Fit Loop cannot touch the audio device.** `src/gui/MenuBarExtras.cpp:80` binds the menu item to
   `arrangement.zoom {fit: "loop"}`. The handler takes the fit branch at
   `src/gui/ControlCommandsArrangerView.cpp:190-200`, builds the loop's tick range in `fitRange`
   (`:88-104`) and applies it in `fitSpan` (`:106-113`), which sets only `zoomingModel()` and
   `horizontalScroll()`. The file has no `AudioEngine` reference at all, and the command's result carries
   zoom/history/forward only (`:84-85`).

2. **The D-FRS4 trigger is absent in this environment.** The rule is
   `D-FRS4 — Dummy/no audio device and the UI says nothing (ugly)`
   (`~/.local/share/zene-bunny-fix/ux-sweep/ux-heuristics.md:78`). A fresh unattended instance of this worktree's
   build reports a working device, not Dummy, in `logs/probe-fit-loop.log` (`EXIT=0`):

   ```
   audio before : {"device": "PulseAudio", "requested": "", "start_failed": false, "sound_output": true, "state": "ok"}
   arrangement.zoom fit=loop -> ok=True result={"forward": 0, "history": 1, "pixels_per_bar": 400, "previous_zoom": 151, "zoom": 200}
   audio after  : {"device": "PulseAudio", "requested": "", "start_failed": false, "sound_output": true, "state": "ok"}
   audio unchanged by Fit Loop: True
   ```

   The device is active and identified (`sound_output: true`), and Fit Loop changed the zoom (151 -> 200) and
   nothing else. The sweep's own app runs in the same unattended shape: it is launched with a control socket
   (`~/.local/share/zene-bunny-fix/ux-sweep/gui.py:345-347`), which is the branch `src/gui/MainWindow.cpp:612-621`
   describes.

3. **The running output is identified in the workspace, where the shell spec puts it.** Settings > Audio adds
   the running-output box at `src/gui/modals/SetupDialog.cpp:617-619`
   (`new AudioOutputStatusBox(audioInterfaceBox, …)`), whose text is built by
   `AudioOutputStatusBox::describe` (`src/gui/modals/AudioOutputStatusBox.cpp:79-101`) from `audio.device_list`:
   "Running: <device>", "Configured: <device>", and the fallback reason when the saved device could not start
   ("Fallback: … could not start - …"). In the workspace itself, the header's CPU readout opens CPU diagnostics
   (`src/gui/shell/TransportReadouts.cpp:442` -> `addCpuDiagnosticsAction`), and that table names the backend
   (`src/gui/shell/CpuDiagnosticsDialog.cpp:177-205`, row `backend` at `:181`). The header's contents are a
   specified list — tempo, meter, position, time, master level, transposition, engine load
   (`docs/UI-SHELL.md:16`) — with no device readout; a permanent device label would be a UI-spec change, not the
   completion of this menu item.

4. **When the output really cannot start, the UI does say so.** `src/gui/MainWindow.cpp:645-655` shows a critical
   box ("Failed to setup audio device for playback…") and then opens Settings > Audio. For an unattended instance
   (`interactive = !lmms::isUnattendedRun()`, `src/gui/MainWindow.cpp:621`, the task #625 decision documented at
   `:612-620`) that modal is deliberately replaced by one typed stderr line, which is the pinning contract of
   `tests/control-headless-no-audio-device.py:1-37` ("'audio device setup failed' must not block a headless run …
   report it"). The sweep drives exactly that path: a socket-driven instance, no human, no modal. That is why the
   screenshot shows no device banner — by design, not by defect.

5. **The probe is one global condition scored per control** (`ux-heuristics.md:108`, F15: "one finding per root
   cause with a count"). Counted in the run: six controls carry the same D-FRS4 probe failure (`verdicts.jsonl`
   holds six `flip|…|D-FRS4` records, all FAIL), and the same condition is the root cause of a sibling cluster.

## Commands run for this verdict (nothing in the product changed)

| # | command | EXIT | log |
|---|---|---|---|
| 1 | `python3 probe_fit_loop.py <logdir> > logs/probe-fit-loop.log 2>&1; echo EXIT=$? >> logs/probe-fit-loop.log` (starts `build/zene --config … --control-socket /tmp/zc1201f.sock`, polls `control.ping` until `engine_ready`, calls `arrangement.zoom {"fit":"loop"}`, re-reads `control.ping`) | 0 | `probe-fit-loop.log` (output quoted above), `probe-fit-loop-stderr.log` |
| 2 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | 0 | `gates-1.log`: `RESULT: PASS`, all eight rows PASS, `complexity`/`file-length`: "no new item in your files" |
| 3 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181 > logs/submit-0.log 2>&1; echo EXIT=$?` (before the report commit) | 1 | `submit-0.log`: four FAILs — no commit, report missing, no `Self-check`, no test — the last flips to the claim-only closure once the report exists (see `submit-1.log`) |
| 4 | `git status --porcelain > logs/git-status.log 2>&1; echo EXIT=$? >> logs/git-status.log` (after the commit) | 0 | `git-status.log`: empty tree state |
| 5 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$? >> logs/gates-2.log` (after the commit: 1 changed file) | 0 | `gates-2.log`: `RESULT: PASS`, eight rows PASS, `complexity`/`file-length` "no new item in your files" |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-menu-navigate-fit-loop-d-frs4-005dcb217181 > logs/submit-1.log 2>&1; echo EXIT=$?` (after the commit) | 0 | `submit-1.log`: `RESULT: PASS - submit`, every row PASS including "tests added or changed - claim-only closure" |

Row 5 is the post-commit gates run: the only changed file on the branch is this report, and it trips neither
`file-length` nor `complexity`.

No product file was edited, so procedure steps 3, 4 and 4b (write a failing test, fix, prove red/green) do not
apply: for a not-real verdict there is no product change to revert, and a regression test would pin behaviour that
already exists. The behaviour the finding names is instead demonstrated with the probe above and the code paths
below, which is the evidence a reviewer needs for this verdict.

## Evidence map (product behaviour, this branch)

- `src/gui/MenuBarExtras.cpp:80` — Navigate > Fit Loop = `arrangement.zoom {fit:"loop"}`.
- `src/gui/ControlCommandsArrangerView.cpp:190-200`, `:88-113` — fit takes the loop's ticks and sets zoom + scroll only.
- `src/gui/modals/SetupDialog.cpp:617-619` + `src/gui/modals/AudioOutputStatusBox.cpp:37-101` — Settings > Audio
  names the running output, the configured one and a fallback reason.
- `src/gui/shell/TransportReadouts.cpp:442` + `src/gui/shell/CpuDiagnosticsDialog.cpp:177-205` — the workspace's CPU
  readout opens CPU diagnostics, whose `backend` row names the running device; right-click is the shell's own
  discovery path for it (`addCpuDiagnosticsAction`).
- `src/gui/MainWindow.cpp:621`, `:645-687` — a failed or unknown device is reported (modal for a human; the typed
  stderr line for an unattended instance), and `tests/control-headless-no-audio-device.py:1-37` pins that contract.
- `docs/UI-SHELL.md:16` — the header's readout list is specified; the device is not in it.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not
  applicable and not claimed: the verdict is FALSE-POSITIVE, the branch changes no product file, so there is no
  product hunk to revert. `submit_check.py` accepts this as the claim-only closure ("tests added or changed —
  claim-only closure: independent QA must verify its cited code/contract", `logs/submit-1.log` and
  `logs/submit-2.log`; the pre-report `logs/submit-0.log` still failed it because there was no report at all). The
  check that stands in for it is step 1 above: with the product untouched, `arrangement.zoom {fit:"loop"}` changed
  the zoom 151 -> 200 and left every audio field it reports identical — `device`, `start_failed`, `sound_output`,
  `state` (`probe-fit-loop.log`, EXIT=0).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** No test is committed. The probe is not a
  test and asserts nothing on a timer: it waits for the control socket and then polls `control.ping` until the
  engine reports `engine_ready`, and its claims are read from the two command replies it quotes
  (`arrangement.zoom` result, `control.ping` audio block). It uses no sleeps as evidence and no wall-clock
  comparison; its output is in `probe-fit-loop.log`.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** No fix and
  no changed caller. For the record the control's siblings were read: Fit Song and Fit Selection go through the
  same fit path (`fitRange`/`fitSpan`, `src/gui/ControlCommandsArrangerView.cpp:88-113`, `:190-200`), Fit Tracks
  lives in the same file but sets track heights (`:291-310`), and none of them includes audio code (the file has
  no `AudioEngine` reference). The other path into the same function — the keyboard/zoom-tool path — reaches the
  same `fitSpan` (`:183-189`), also zoom-only.
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it."** Nothing in `src/`, `include/`, `plugins/` or `tests/`
  changed: these commits add only this report. No limit or check was added, so no caller can be affected; loading
  and saving are identical to the code at `005dcb2171`.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** `src/gui/MenuBarExtras.cpp:80` + `src/gui/ControlCommandsArrangerView.cpp:190-200, 88-113` (the item only
  zooms); `src/gui/modals/SetupDialog.cpp:617-619` + `src/gui/modals/AudioOutputStatusBox.cpp:79-101` and
  `src/gui/shell/TransportReadouts.cpp:442` + `src/gui/shell/CpuDiagnosticsDialog.cpp:177-205` (the running output
  is identified); `src/gui/MainWindow.cpp:621, 645-687` + `tests/control-headless-no-audio-device.py:1-37` (the
  failure is reported; the unattended line is the documented #625 contract); `docs/UI-SHELL.md:16` (the header's
  readout list is specified without a device field); `ux-heuristics.md:78` (D-FRS4 requires Dummy/no device, which
  `probe-fit-loop.log` refutes here: `PulseAudio`, `start_failed:false`, `sound_output:true`).

## Other findings

- **The probe's scope, not this branch.** `flip|…|D-FRS4` scores one whole-screen first-impression condition
  against every control it flipped; the same condition is queued twice in this run (this cluster and
  `gui-1201-menu-file-run-script-d-frs4-005dcb217181`) and failed for six controls. Whichever cluster is meant to
  own it, the product question is a design one: whether the header should carry a persistent output label. That
  list is specified in `docs/UI-SHELL.md:16`, so adding one is a UI-spec change (a feature job), and the sibling
  cluster is the place for it; this cluster's control does not touch it.
- **Triage disagreed inside one run.** For the identical global condition, `triage-5`, `triage-7` and `triage-9`
  wrote `"real":false` and `triage-6`/`triage-8` wrote `"real":true`; the queue kept only the `real:true` copies.
  The run's own judge called the observation "environment-suspect".
- **The finding's `where` points at the code that already does the job.** `src/gui/modals/SetupDialog.cpp:618` is
  the line that adds the running-output box to Settings > Audio; the finding cites it as the place the status is
  said to be missing from the workspace.
- **Environment note (not a defect, not fixed here).** In this sandbox `/var/tmp` does not exist and the fontconfig
  cache is read-only, so the app prints `GuiApplication: working-directory-error` and Fontconfig errors to stderr
  when started from a scratch directory (`probe-fit-loop-stderr.log`). Neither affects the audio state or the
  control; the app still answers a command that requires the ready engine (`arrangement.zoom` returned `ok`, step 1,
  EXIT=0).
