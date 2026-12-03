NEEDS-CONTEXT

# gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9: "Playback misses its render deadline twice during diagnostics"

## Verdict

NEEDS-CONTEXT. No product code was changed.

The CPU diagnostics dialog does not cause the misses. It adds no work to the audio thread, and plays that never open
the dialog show the same late period at play start. That rules out the finding's link to the diagnostics window.

The two playing periods it counted (20.52 ms at 1.1, the first period after Play, and 7.80 ms at 4.3) are wall-clock
render times. They come from a sweep on the Dummy (no sound output) backend on a host shared with parallel compiles.
The code does not identify a deterministic cause for them. Telling a real play-start cost apart from scheduling noise
needs a per-stage timestamp trace on a quiet host with a real backend. A wall-clock regression test is not allowed
(definition of done, item 2), so no honest RED/GREEN test can be written from what the finding gives us. The finding's
own root-cause text says the same: "the specific source of the spikes needs profiling."

## Evidence: the dialog adds nothing to the audio thread (code)

- `src/gui/shell/CpuDiagnosticsDialog.cpp:140`: `refresh()` reaches the engine only through
  `ControlRegistry::invoke("mixer.cpu_load")`. A search of the file for `requestChangeInModel`, `lock` and `Engine::`
  matched only that line.
- `src/core/ControlCommandsTrackLooks.cpp:237-253` (`cpuLoad`) runs on the GUI thread and only reads:
  - `dspLoad()`;
  - `synthesisPercent()` (`:98-100`), which calls `SynthesisLoad::percent` (`src/core/RenderDiagnostics.cpp:57-64`),
    two atomic loads;
  - `latePeriods()`, which calls `LatePeriodLog::recent()` (a seqlock reader, nothing the writer waits on);
  - `audioDeviceReport()` (`src/core/AudioDeviceDiagnostics.cpp:110-131`). Its `deviceTiming()`
    (`src/core/audio/AudioAlsa.cpp:902-926`, `src/core/audio/AudioJack.cpp:769-788`) reads cached members and JACK
    getters. It takes no engine lock.
- The audio-thread side of these diagnostics has no allocation or lock:
  - `AudioEngine::foldSynthesisLoads` (`src/core/AudioEngine.cpp:1122-1133`) and `SynthesisLoad::fold`
    (`RenderDiagnostics.cpp:45-55`) use atomics only.
  - `AudioEngine::noteLatePeriod` (`AudioEngine.cpp:1137-1147`, the finding's line) and `LatePeriodLog::record`
    (`RenderDiagnostics.cpp:66-78`) write atomics only.
  - These run every period whether or not the dialog is open.

## Evidence: the misses are not tied to the dialog (the finding's own sweep data)

From `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-61/chunk-07/perf.jsonl`, read
read-only with `python3 -I`:

- Late-period increments per use (playing samples, late while playing, late while idle):
  - `b-record-midi-takes-on`: [18, 1, 0]. The dialog was never opened.
  - `b-midi-take-lanes-comp`: [14, 1, 0]. The dialog was never opened.
  - `b-drum-pad-effects-chain`: [0, 0, 17]
  - `b-cpu-diagnostics-dialog`: [20, 2, 1]
- In the dialog use, perf rows 997-1012 have the dialog open and the song stopped. The late counter stays at 20 for
  those 16 s while the dialog refreshes twice a second.
  - The counter goes to 21 at the first playing row (1013) and to 22 six seconds later (row 1019).
  - It goes to 23 after playback stopped (row 1056).
- The sweep's own screenshot `shot-147.png` shows the dialog's late-period table:
  - #19: 1.1, 5.82 ms, stopped
  - #20: 1.1, 6.58 ms, stopped
  - #21: 1.1, 20.52 ms, playing
  - #22: 4.3, 7.80 ms, playing
  - The audio device reads "Backend: Dummy (no sound output)", so the expected outcome's "device xruns" cannot occur.
  - Periods were already over budget while stopped (#19, #20), so the 5.80 ms budget is exceeded at idle on this host.

## Evidence: the known play-start path

- The render's measured time excludes waiting for the GUI.
  - `AudioEngine::renderNextPeriod` takes `m_changeMutex` at `AudioEngine.cpp:1223` and only then starts the period
    timer, `m_profiler.startPeriod()` at `:1233`.
  - `lastPeriodMicros` is the elapsed time from that start (`src/core/AudioEngineProfiler.cpp:46-48`).
  - So `Song::startSongPlayback` holding the model lock (`src/core/Song.cpp:1102-1115`) delays the render without
    counting toward "took".
- The first period of a played instrument clip is already proven allocation-free:
  - `tests/src/core/NoteStartAllocationTest.cpp:157-172` (`aPlayedClipAllocatesNothingOnTheRenderThread`) plays from
    tick 0 and checks every period, starting with the first.
  - It passed this session (below).
- Worker joins busy-wait: `AudioEngineWorkerThread::JobQueue::wait`, `src/core/AudioEngineWorkerThread.cpp:328-331`.
  - A worker that the OS deschedules on a loaded host therefore stretches the render thread's measured period.
  - This fits a one-off 20 ms period with no code-level cause. I could not confirm it without a trace.

## What would let this be fixed

A per-stage trace of the 20 ms period: `AudioEngineProfiler` detail times for Instruments, Effects and Mixing, plus
thread scheduling. It should be captured with a real backend (JACK or ALSA) on a host that is not compiling. That would
show whether a stage does real work at play start (for example Rubber Band start padding in
`RubberBandVoice::start` for a Beats or Complex warped clip, or a sample clip's `new SamplePlayHandle` at
`src/tracks/SampleTrack.cpp:222`) or whether the time is scheduling noise. Neither is established by the evidence
above, and I did not guess a fix.

## Commands run (copied from this session's logs)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9.r1/logs`

- `cmake --build build --target zene CpuDiagnosticsDialogTest NoteStartAllocationTest -j4 > .../logs/build-1.log 2>&1`
  - EXIT=0. The log ends "[100%] Built target NoteStartAllocationTest".
- `cd build/tests && ctest -R "CpuDiagnosticsDialogTest|NoteStartAllocationTest" --output-on-failure > .../logs/test-1.log 2>&1`
  - EXIT=0.
  - `Test #181: NoteStartAllocationTest ... Passed` and `Test #670: CpuDiagnosticsDialogTest ... Passed`.
  - "100% tests passed out of 2".
- Gates: see the Self-check section.

## Not done / unverified

- No live profiling run. The cause of the 20.52 ms and 7.80 ms periods is not established.
- No red/green regression test: there is no identified defect to make a test fail, and a timing-based test is not
  allowed. Round 2 added a characterization test instead (below).
- I did not check:
  - the warp mode of the project's stereo-loop clip;
  - whether `getClipsInRange` allocates per tick on the PatternTrack song-mode path;
  - the other receivers of `Song::playbackStateChanged`.

## Round 2: a characterization test for the verifiable half of the verdict

Round 1 was sent back with "no test added or changed". The verdict is still NEEDS-CONTEXT: there is still no
product change. I did not add a fake red/green test. Instead, a deterministic test now pins the part of the verdict
that can be checked: an open, refreshing CPU diagnostics window costs the render thread nothing.

- **Test:** `CpuDiagnosticsDialogTest::anOpenWindowAddsNothingToTheRenderThread`
  (`tests/src/gui/CpuDiagnosticsDialogTest.cpp:254-272`). Its helpers are at `:298-399`.
  - It plays a TripleOscillator clip from tick 0, the same fixture as `NoteStartAllocationTest`.
  - It opens the window through the CPU readout's own `cpuDiagnosticsAction`.
  - For every period it calls `refresh()` (which reads `mixer.cpu_load`), then renders one period with the
    allocation probe (`tests/src/core/AllocationProbe.h`) armed around `renderNextPeriod()` only.
  - It asserts that no period allocated and no period freed.
  - It also asserts that the notes sounded (so the zero is not vacuous), that the window refreshed while playing,
    and that the synthesis table lists the playing track.
  - It uses no sleeps and no wall clock: periods are rendered by direct calls after `stopProcessing()`.
- **`tests/CMakeLists.txt`:** `CpuDiagnosticsDialogTest` was added to the real-plugin list (around line 3263,
  defines `LMMS_TEST_PLUGIN_DIR`) and to the `tripleoscillator` dependency (around line 3443), the same entries
  `NoteStartAllocationTest` has. The test points the "plugins" search path at that directory with
  `QDir::addSearchPath` and does not set `LMMS_PLUGIN_DIR`.
- **Sensitivity (mutation check).** `logs/mutation.patch` adds `{ int* volatile mutationProbe = new int(1); delete
  mutationProbe; }` to `AudioEngine::foldSynthesisLoads` (`src/core/AudioEngine.cpp:1129`). That function is the
  diagnostics' own per-period render hook.
  - `git apply logs/mutation.patch` gave EXIT=0, and `cmake --build build --target zene CpuDiagnosticsDialogTest -j4`
    gave EXIT=0 (`build-4.log`).
  - `cd build/tests && ctest -R CpuDiagnosticsDialogTest --output-on-failure` gave **EXIT=8** (`test-3.log`):
    `FAIL! : CpuDiagnosticsDialogTest::anOpenWindowAddsNothingToTheRenderThread() 'cost.isEmpty()' returned FALSE.
    (period 0 of the play with CPU diagnostics open allocated 1 times and freed 1 times)`, at
    `CpuDiagnosticsDialogTest.cpp(264)`.
  - `git apply -R logs/mutation.patch` gave EXIT=0, and the rebuild gave EXIT=0 (`build-5.log`).
  - The same ctest gave **EXIT=0** (`test-4.log`): `Test #670: CpuDiagnosticsDialogTest ... Passed`.
  - `git diff --quiet -- src/` printed `SRC_CLEAN` afterwards, so the mutation is not in the tree.

Round 2 commands, from `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-open-cpu-diagnostics-from-the-he-3b4bd1c257a9.r2/logs`:
- `cmake --build build --target CpuDiagnosticsDialogTest -j4`:
  - `build-1.log` gave EXIT=2: a wrong include path for `AllocationProbe.h`, fixed to `"../core/AllocationProbe.h"`.
  - `build-2.log` gave EXIT=0.
  - `build-3.log` gave EXIT=0.
- `ctest -R CpuDiagnosticsDialogTest --output-on-failure`:
  - `test-1.log` gave EXIT=8. Only the new slot's exact track-name check failed, because `loadInstrument` renames
    the track to "TripleOscillator". The check now matches the track id and "triple". It was not an allocation
    failure.
  - `test-2.log` gave EXIT=0: `1/1 Test #670: CpuDiagnosticsDialogTest ... Passed`, "100% tests passed out of 1".
- The mutation runs above: `build-4.log`, `test-3.log`, `build-5.log` and `test-4.log`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` gave EXIT=0 (`gates-1.log`).
  Every row PASSed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files"). The result
  was "RESULT: PASS".

Also checked in round 2: the sample-clip start allocation (`new SamplePlayHandle`, `src/tracks/SampleTrack.cpp:222`)
is upstream behaviour (`docs/CLIP-SLICE0.md:236-237`). A previous realtime round recorded the same handle shape as
needing an engine pool and retire hook, and did not attempt it (`docs/m0-blocker-fixes-2026-10-08/B-realtime.md`,
items 5414 and 5127). It is not shown to cause this finding's misses, so it is not changed here.

## Other findings

- `b-drum-pad-effects-chain` logged 17 late periods while stopped in the same run (perf.jsonl). This may be worth
  separate profiling, but it is unrelated to this dialog.
- `new SamplePlayHandle` (`src/tracks/SampleTrack.cpp:222`, about 38 KB, no pool) is a heap allocation on the render
  thread at each sample clip's start, and it is freed there too. No test covers the play-start period with sample clips
  (`NoteStartAllocationTest` covers instrument notes only). The size and the missing coverage come from the delegated
  investigation, and I did not re-measure them. This may be a realtime-rule violation worth its own finding. I did not
  change it here because it is not shown to cause this finding's misses.

Delegation:
- Sonnet ran the play-start audio-thread investigation: what runs on it, the locks involved, the allocation-test
  coverage, and a judgement. I verified its key citations myself (`AudioEngine.cpp:1220-1240`,
  `AudioEngineProfiler.cpp:46-48`, `NoteStartAllocationTest.cpp:150-172`, `AudioEngineWorkerThread.cpp:328-331`,
  `Song.cpp:1098-1116`).
- DeepSeek was asked to run the build and tests but returned a 502 and was unavailable, so I ran them myself.
- Haiku was unavailable this session.
- Round 2: Sonnet wrote the characterization test and its CMake entries. I reviewed the diff. Haiku ran the mutation
  check builds and tests, and I verified the FAIL line and the exit codes in `test-3.log` and `test-4.log` myself.
  DeepSeek was not used in round 2.

## Self-check
- **Round 1 bounce, "tests: no test added or changed":** addressed.
  `tests/src/gui/CpuDiagnosticsDialogTest.cpp` gained `anOpenWindowAddsNothingToTheRenderThread`, and
  `tests/CMakeLists.txt` gained its plugin and dependency entries.
- **ASK "regression test fails reverted / passes with fix":** there is no product fix (NEEDS-CONTEXT), so there is no
  revert to run.
  - The equivalent sensitivity proof is the mutation check. With a render-thread allocation injected into the
    diagnostics' own hook, ctest gave EXIT=8 (`test-3.log`). Without it, ctest gave EXIT=0 (`test-4.log`).
  - On the unchanged product the test passes, ctest EXIT=0 (`test-2.log`). That is expected for a characterization
    test.
- **ASK "test is deterministic":**
  - The engine's device is stopped (`stopProcessing()`), and the test thread renders each period with a direct
    `renderNextPeriod()` call.
  - The allocation probe is thread-local and armed only around that call.
  - There is no sleep, no `qWait`, no wall-clock reading and no second thread.
- **ASK "fix at the cause and complete":** no fix was made, because the cause of the 20.52 ms and 7.80 ms periods is
  not established (see "What would let this be fixed").
  - The window's whole read path was checked: `CpuDiagnosticsDialog.cpp:140` and
    `ControlCommandsTrackLooks.cpp:237-253`, which reads `RenderDiagnostics.cpp:57-64` and
    `AudioDeviceDiagnostics.cpp:110-131`.
  - Its render-side counterparts were checked too: `AudioEngine.cpp:1122-1147` and `RenderDiagnostics.cpp:45-78`.
  - The new test covers both sides together.
- **ASK "no collateral damage":** no product file changed (`git diff --quiet -- src/` printed `SRC_CLEAN`).
  - `initTestCase` only gained a `QDir` search path, under `#ifdef LMMS_TEST_PLUGIN_DIR`.
  - The new slot stops the device, inside the slot itself and last in the slot list, so the six existing slots run
    as before. All seven passed (`test-2.log`, `test-4.log`).
  - No saved data, limit or command changed.
- **ASK "ALREADY-FIXED / FALSE-POSITIVE evidence":** not this verdict. The dialog-specific claim is refuted by the code
  above and the perf.jsonl per-use counts. The underlying spike is unattributed, hence NEEDS-CONTEXT and not
  FALSE-POSITIVE.
- **Skips and complexity:** the new test has no `QSKIP` or `QEXPECT_FAIL`. The complexity gate reports "no new item
  in your files", and the test file is 492 lines, under 500.
- **Proof manifest:** not required for NEEDS-CONTEXT. A `test` artifact is written anyway at `logs/proof.json`.
