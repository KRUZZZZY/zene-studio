FALSE-POSITIVE

# cluster new-p15-217: "Concurrent renders can invalidate the shared surround tap"

new-p15-217: FALSE-POSITIVE

## The claim

`src/core/SurroundExport.cpp` keeps the surround export tap as a process-wide singleton
(`tap()`, SurroundExport.cpp:86-90). `arm()` reallocates its vector (SurroundExport.cpp:172-179)
and `disarm()` frees it (SurroundExport.cpp:181-187). The finding says that if two surround
renders overlap, the second renderer's `arm()` can reallocate the first one's storage, and
either renderer's `disarm()` can free storage the other is still using.

## Why the precondition cannot happen

The singleton is only a problem if two surround `ProjectRenderer`s are alive in one process at
the same time. No code path creates that overlap, and the engine's contract does not allow it:

1. **Only `ProjectRenderer` touches the tap's storage.** In `src/`, `surroundexport::arm` and
   `surroundexport::disarm` are called only at ProjectRenderer.cpp:198 (constructor, and only when
   `m_channels > DEFAULT_CHANNELS` and the file device opened) and ProjectRenderer.cpp:224
   (destructor, under the same `!m_interleaved.empty()` condition). The mixer only writes through
   the tap while `surroundexport::armed() && exporting()` (MixerSurroundMix.cpp:191-194,
   MixerSurroundMix.cpp:370). The renderer reads it with `readPlane()` on its own render thread,
   after `renderNextPeriod()` has returned (ProjectRenderer.cpp:312, 322-323, 384).
2. **Only `RenderManager` constructs a `ProjectRenderer` in product code**
   (RenderManager.cpp:216). Other mentions are in tests only.
3. **Inside a `RenderManager`, renders run one after another.** `renderNextTrack()` destroys the
   finished renderer (`m_activeRenderer.reset()`, RenderManager.cpp:78) before `render()`
   constructs the next one (RenderManager.cpp:113 -> 216). So the old renderer's `disarm()`
   always runs before the next renderer's `arm()`. `renderNextTrack()` runs from the renderer's
   `finished()` signal (RenderManager.cpp:226-227), that is, after `run()` has returned and the
   render thread has stopped reading the tap.
4. **Each in-process `RenderManager` owns the engine alone:**
   - The CLI (`main.cpp:1578`) creates one per process. The process ends when it finishes.
   - The GUI export dialog runs modally (`epd.exec()`, MainWindow.cpp:2028-2031). Its Start
     button is disabled the moment a render starts (ExportProjectDialog.cpp:515-516), and nothing
     enables it again; the only other `setEnabled` call is another `false`
     (ExportProjectDialog.cpp:592).
   - `MasteringJob::renderSourceMix` (MasteringJob.cpp:322-333) renders stereo, so it never arms or
     disarms the tap. It also runs only in the `master` CLI child process:
     `mastering.run` starts that child through `QProcess` (ControlCommandsMasteringRun.cpp:247-268)
     and refuses a second run while one is in flight (ControlCommandsMasteringRun.cpp:293-301).
   - Socket renders such as stems also run in a child process (ControlCommandsRenderStems.cpp:17),
     which has its own singleton.
5. **The engine itself serves one render at a time.** That is the contract, and the tap follows
   it. `AudioEngine` has one audio-device slot and one saved-device slot
   (`storeAudioDevice`/`restoreAudioDevice`, AudioEngine.cpp:1435-1459, where the restore deletes
   whatever device is current). `ProjectRenderer::startProcessing` swaps the file device into
   that slot (ProjectRenderer.cpp:267), and `run()` drives
   `Engine::audioEngine()->renderNextPeriod()` and `Song::startExport/stopExport` itself
   (ProjectRenderer.cpp:294-346). If two renders overlapped, they would already break each
   other's audio device and song export state before the tap mattered. The mixer also has a
   single surround stage (MixerSurroundMix.cpp:370), so the suggested "one tap per render" would
   have no render to tell apart.

Exercised coverage of the supported sequential case: StemExportTest.cpp:238 builds a surround
`RenderManager` and runs a stem export, which arms and disarms the tap once per stem, one
renderer after another.

## Commands and exit codes

No product code changed, so there is no regression test or RED/GREEN run (the diff is this report only).

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/01-feature-check.log 2>&1` -> EXIT=1.
  The script printed no PASS/FAIL table. The lane guard refused its own baseline checkout:
  `bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`,
  followed by `subprocess.CalledProcessError ... returned non-zero exit status 97` at feature_check.py:60 (`base_listings`).
  This step is BLOCKED by the environment, not by this change. As the brief instructs, I did not work around the refusal.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-217 > logs/02-submit-check.log 2>&1` -> EXIT=1.
  PASS: commits on the branch, working tree clean, report, tests ("claim-only closure"). FAIL: gates (feature_check.py), only because of the refusal above.

## Self-check

- Regression test fails without the fix and passes with it: not applicable. The verdict is FALSE-POSITIVE, no product file changed, and so there is no fix to revert.
- Test is deterministic: not applicable, no test was added. The verdict rests on code references; it does not depend on a timing run.
- Fix at the cause and complete, callers and siblings checked: no fix. Every caller of the tap was checked: `arm`/`disarm` (ProjectRenderer.cpp:198, 224), the mixer writers (MixerSurroundMix.cpp:191-194, 207, 370) and the reader (ProjectRenderer.cpp:384). So was every product site that constructs `ProjectRenderer` (RenderManager.cpp:216) or `RenderManager` (main.cpp:1578, ExportProjectDialog.cpp:515, MasteringJob.cpp:324).
- No collateral damage: nothing changed outside this report, so old projects and saved data load exactly as before.
- FALSE-POSITIVE evidence: see "Why the precondition cannot happen". Two surround `ProjectRenderer`s are never alive in one process together:
  RenderManager.cpp:78 runs before :216, ExportProjectDialog.cpp:516 disables Start, MainWindow.cpp:2031 runs the dialog modally,
  mastering and socket renders go through child processes (ControlCommandsMasteringRun.cpp:247-268, 293-301; ControlCommandsRenderStems.cpp:17),
  and the engine has one device slot (AudioEngine.cpp:1435-1459).
- Gates: BLOCKED (see above). The lane guard refuses the gate script's baseline `git checkout`, so no gate table could be produced.

Delegation: Haiku ran feature_check.py and submit_check.py into the log folder and reported the exit codes and FAIL lines. I checked both logs myself. I did the diagnosis myself: it was about 15 targeted reads/searches, smaller than briefing a subagent. I did not start Sonnet or DeepSeek, because there was no test or product change to write.

## Other findings

- The gate script `feature_check.py` cannot run in this lane: its `git checkout --detach` on `gate-baselines/tree` is refused by bunny-guard (exit 97). The pipeline owner needs to look at this.
