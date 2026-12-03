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
- No regression test: there is no identified defect to make a test fail, and a timing-based test is not allowed.
- I did not check:
  - the warp mode of the project's stereo-loop clip;
  - whether `getClipsInRange` allocates per tick on the PatternTrack song-mode path;
  - the other receivers of `Song::playbackStateChanged`.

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

## Self-check
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1`
  gave EXIT=0, and every row PASSed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files").
  The result was "RESULT: PASS".
- No product file or test changed (only this report), so no skip was added and no new function exists to count
  toward CCN.
- No audio-thread code was touched.
- submit_check `tests added or changed`: FAIL, by design for this verdict.
  - The verdict is NEEDS-CONTEXT and no product code changed, so no fix exists for a test to fail against.
  - A test added only to satisfy the check would pass both before and after (a tautology). A timing test that catches
    a 20 ms period is not allowed (definition of done, item 2).
  - The existing coverage nearest the claim was run instead: `NoteStartAllocationTest` (first period of play is
    allocation-free) and `CpuDiagnosticsDialogTest`. Both Passed, ctest EXIT=0, logs/test-1.log.
- ASK "regression test fails reverted / passes with fix": not applicable, because there is no product change and no
  test (see above).
- ASK "test is deterministic": not applicable, because no test was added. The finding's own signal is wall-clock render
  time on a shared host, which is why no deterministic test can be derived from it.
- ASK "fix at the cause and complete": no fix was made. The cause is not established (see "What would let this be
  fixed"). The dialog's whole read path and its audio-thread counterparts were checked (file:line under "Evidence: the
  dialog adds nothing to the audio thread").
- ASK "no collateral damage": nothing changed in product code, saved data or limits. Only this report was committed
  (`git show --stat HEAD`).
- ASK "ALREADY-FIXED / FALSE-POSITIVE evidence": not this verdict. The dialog-specific claim is refuted by
  `CpuDiagnosticsDialog.cpp:140`, `ControlCommandsTrackLooks.cpp:237-253`, `RenderDiagnostics.cpp:45-78` and the
  perf.jsonl per-use counts above. The underlying spike is unattributed, hence NEEDS-CONTEXT and not FALSE-POSITIVE.
