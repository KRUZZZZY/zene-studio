FIXED

Cluster: `test-ControlAbsentSocket`, round 2. Round 1 verified the product fix was
already on the branch but honestly recorded that the crash-based regression only
failed 1 of 5 runs with the join removed. The reviewer sent that back as
test-proves-nothing, correctly. This round adds a deterministic synchronisation
seam for the GUI shutdown audio-stop ordering and proves, three consecutive times,
that removing the join fails the test at the seam (no crash required) while the
restored code passes. No existing assertion was touched or weakened.

## The defect and the product fix (pre-existing on this branch)

The GUI exit path in `main()` never joined the audio device thread:
`Engine::stopAudioEngine()` was not called before `delete app` and process
teardown, so the `AudioDummy::run()` render thread kept rendering while static
destructors freed `AudioEngineWorkerThread::workerThreads` - a use-after-free
in `drainDeferredPlayHandleEdits()` (`exit=-11`, crash report, after a clean
"Shutting down..."). The fix is present in this tree: the call itself at
`src/core/main.cpp:2033`, its implementation `Engine::stopAudioEngine()` calling
`AudioEngine::stopProcessing()` at `src/core/Engine.cpp:102-108` (also used by
`Engine::destroy()` at `:116`), declaration at `include/Engine.h:60-67`; the
rationale comment sits directly above the call (`src/core/main.cpp:2022-2032`).
Ancestor commit `a138f4412b`; the direct-stderr SIGINT notice paired with it is
at `src/gui/GuiApplication.cpp:372-373` (ancestor `b68f51a829`).

## What this round changes

Product (`src/core/main.cpp` only, +53/-6): a test seam,
`pauseAtGuiExitSeam()` (`src/core/main.cpp:187-211`), called at `:2037` -
immediately after `Engine::stopAudioEngine()` (`:2033`) and before `delete app`.
When (and only when) `ZENE_GUI_EXIT_SEAM_DIR` names a directory, it records
whether the audio device was still running at that exact point
(`<dir>/after-audio-stop` gets `audio-device-running=0|1`, read from
`Engine::audioEngine()->audioDev()->isRunning()`, `include/AudioDevice.h:136`)
and then waits, bounded at 120 s, for `<dir>/release`. Unset, it is one
`getenv` at process exit and nothing else: every other test and every real run
takes the identical path as before. The seam runs on the main thread inside
`main()` after `exec()` has returned; nothing was added to any render/process
function, so the audio thread is untouched.

Test (`tests/control-absent-socket.py`, existing assertions all retained):
`NoSocketInstance` creates the seam dir in its own temp world and exports the
env var (`:142-155` area, constants at `:132-144`). Phase 3 now, in
`check_sigint_shutdown` (`:570`), first proves the method control
(`check_audio_thread_present_before_seam`, `:507`: while running, an
`lmms::AudioDumm*` thread must be visible in `/proc/<pid>/task` on procfs
hosts), sends SIGINT, then while the product is paused at the seam -
`check_audio_stopped_at_gui_exit_seam` (`:524`) - asserts the record is
`audio-device-running=0` AND (procfs) no audio thread remains in the thread
list. The release file is written in a `finally`, so a seam failure is a
bounded test failure, never a hung instance; the pre-existing exit-code-3,
session-marker, crash-report and notice assertions run unchanged afterwards.
`MALLOC_PERTURB_=165` is retained as a secondary crash trigger only, and the
comments claiming it made the crash deterministic ("5 of 5") are corrected in
both files to the measured 1-of-5 round-1 result.

Test matrix:

| path | covered by |
|---|---|
| normal | fixed binary: seam record `=0`, no audio thread at seam, exit 3, marker gone, no crash report, notice present (`test-3-green-direct.log`) |
| failure (the bug) | join call removed, seam kept: record `=1` + `lmms::AudioDumm` thread present at seam, every run (`test-4/5/6-nojoin-*.log`, 3/3 EXIT=8) |
| seam missing entirely | product diff reverted: marker never appears, bounded 30 s wait, FAIL (`test-7-fixpatch-reverted.log` EXIT=8) |
| exhaustion / hang | seam wait bounded 120 s in product, 30 s in test; release sent in `finally`; instance killed by harness `close()` |
| reconfiguration / seam unset | positive-control instance (no seam env, `control.quit` exit) inside the same test, plus `ControlNegativeControl` EXIT=0 (`test-10-negative-control.log`) |
| audio thread | seam is main-thread shutdown code after `exec()` returns; unset it is one `getenv`; no allocation/lock/log added to any render path |
| platforms | seam record assertion is platform-independent (file in the instance's temp dir); the `/proc` thread corroboration runs only when the existing probe mechanism is procfs, with the running-thread method control above in front of it |

## Evidence this session (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/test-ControlAbsentSocket.r2/logs`)

| run | command | exit |
|---|---|---|
| RED, test first (no seam in product yet) | `ctest -R '^ControlAbsentSocket$'` | **8** (`test-1-red-noseam.log`: seam marker never appeared) |
| GREEN, seam added + rebuilt | same | **0** (`test-2-green.log`) |
| GREEN direct script | `QT_QPA_PLATFORM=offscreen python3 tests/control-absent-socket.py build/zene` | **0** (`test-3-green-direct.log`: recorded `'audio-device-running=0'`, SIGINT exit=3) |
| RED, join call `:2033` removed, seam kept, rebuilt | same ctest x3 consecutive | **8, 8, 8** (`test-4/5/6-nojoin-*.log`: all record `audio-device-running=1` and thread `lmms::AudioDumm` present at seam; run 3 also crashed after release) |
| RED, literal 4b: `git diff -- src/core/main.cpp > fix.patch; git apply -R fix.patch`, rebuilt | same | **8** (`test-7-fixpatch-reverted.log`) |
| GREEN, `git apply fix.patch`, rebuilt | same x2 | **0, 0** (`test-8-fixpatch-restored.log`, `test-9-green-again.log`) |
| sibling | `ctest -R '^ControlNegativeControl$'` | **0** (`test-10-negative-control.log`) |
| gates | `python3 .../qwen/feature_check.py <worktree>` | **0** (`gates-1.log`, all PASS) |

Registration: `src/core/main.cpp` is already listed in
`tests/upstream-modifications.txt`; the test file is the already-registered
`ControlAbsentSocket` ctest (`tests/CMakeLists.txt:9868`). No new file, no new
control command, no header declaration change (the seam is a static helper in
one .cpp; `zene` rebuilt EXIT=0 in `build-1-seam.log`).

## Self-check

1. **Regression test FAILS with the product change reverted, PASSES restored.**
   Two independent reversions, both this session: (a) removing only the join
   call at `src/core/main.cpp:2033` while keeping the seam fails **3/3
   consecutive runs, EXIT=8 each**, each time on the seam assertions
   (`audio-device-running=1`, audio thread present in `/proc/<pid>/task`) -
   deterministic, no crash needed; (b) the literal `fix.patch` apply -R cycle
   fails EXIT=8 and the re-apply passes EXIT=0 twice. The test-first run
   against the seam-less binary also failed EXIT=8. Green runs: `test-2`,
   `test-3`, `test-8`, `test-9` all EXIT=0.
2. **Deterministic: no wall-clock timing, sleeps or races.** The synchronisation
   is the seam pause itself: the product stops at a named point in `main()`
   (after the audio stop, before `delete app`), writes its state, and does not
   move until the test writes the release file. The test inspects external
   state (seam record file, `/proc` thread list) while the product is provably
   parked there. Waits remain bounded polls on files/process state (existing
   style), and the 8 s socket-observation window is still measured from the
   positive control (`tests/control-absent-socket.py` phase 2), unchanged.
   TSan does not run on this box (per brief); the race-freedom argument is
   structural: at the seam the main thread is the only thread that can proceed,
   and the assertion is that the render thread no longer exists.
3. **Fix at the cause, complete, siblings checked.** The cause is GUI-exit
   ordering in `main()`; the seam sits at exactly that ordering point and no
   other. Siblings: render/script exits reach `Engine::destroy()`, which calls
   the same `stopAudioEngine()` (`src/core/Engine.cpp:116`) - unchanged;
   `control.quit` and window-close exits converge on the same `app->exec()`
   return as SIGINT, so the one call site and the one seam cover the family.
   The seam-free path (env unset) is exercised by the positive-control instance
   in this test and by `ControlNegativeControl`, both green.
4. **No collateral damage.** Old projects/saved data: no save/load code touched.
   Behaviour with the env var unset is byte-for-byte the previous path (one
   `getenv` at exit). No limit or check was added that any caller trips: the
   120 s seam bound only applies when a test explicitly arms the seam, and the
   release file is the test's own. No control command added (snapshot canary
   unmoved); no undo surface touched. Realtime: seam code runs on the control
   thread after `exec()` returns; when armed it allocates/writes files only in
   shutdown, never on the audio thread.
5. **ALREADY-FIXED evidence for the underlying product defect** (round-1
   verdict, now superseded by this round's deterministic coverage):
   `src/core/main.cpp:2033` (join call), `src/core/Engine.cpp:102-116`,
   `include/Engine.h:60-67`, `src/gui/GuiApplication.cpp:372-373`, ancestors
   `a138f4412b` / `b68f51a829`.

## Other findings

* Round 1's intermittency measurement stands as the motivation: with the join
  removed and the old `.py` test, runs passed 4 of 5 (`test-red-3/4/5.log` in
  the r1 log folder). The superseded "5 of 5 with MALLOC_PERTURB_=165" claims
  in comments have been corrected in both files this round.
* The finding handed to this lane still carries an empty title; the cluster
  scope was taken from the round-1 send-back text, which is unambiguous.
