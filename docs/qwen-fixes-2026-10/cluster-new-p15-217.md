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

No product code changed, so there is no regression test or RED/GREEN run. Gate and completion
check results are in the Self-check below.

## Self-check

(filled in from the gate and completion-check logs; see below)

Delegation: see the end of this report.
