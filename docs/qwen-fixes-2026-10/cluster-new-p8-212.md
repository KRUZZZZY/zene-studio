FIXED

# cluster new-p8-212: warp-rate changes wait until the next audio period

Verdict: **FIXED** (finding REAL).

## Evidence that it was real

- `src/core/SamplePlayHandle.cpp:626` (before the fix): `const double ratio = warpRatio() / speedHere();` and
  ONE `m_sample->play(workingBuffer, &m_state, frames, m_loopMode, ratio)` for the whole period.
- `src/core/SamplePlayHandle.cpp:686` (before): `warpRatio()` read the rate at `m_state.frameIndex()`. That is the
  STAGED position (`Sample::play` stages `DEFAULT_BUFFER_SIZE` frames ahead of the converter, `src/core/Sample.cpp:145/190`),
  not the frame the converter had reached.
- The same single ratio was used by the pitch-preserving render (`:763`, `warpRatio() / speedHere()` once per call)
  and by the muted pass (`:821`, "One ratio for the period").
- On top of that, libsamplerate ramps any new `src_ratio` across the whole next `src_process` block (it interpolates
  from the previous ratio), so the new rate was reached only at the END of the following period.
- `docs/WARP.md` listed this as an "honest limit" ("One rate per audio period ... up to one period late"). It gave a
  technical cause (`Sample::play` takes one ratio per call), not a design intent, and AGENTS.md's by-design list does
  not include it. Because the handle's length follows the mapping (`totalFrames()` = timeline span), a late rate
  leaves the source behind the timeline and cuts off the tail.
- Measured by the new test before the fix (log `04-test-red.log`): output frame 1000 read source frame 997.1 where
  the warp maps it to 2818.0; muted pass: frame 5096 read 5189.0 vs 19202.0; stretched: mean 10870.2 vs 23394.0.

## The fix (at the cause)

- `SamplePlayHandle::renderResampled` (new): one `Sample::play` per warp segment. Each span ends where the converter
  reaches the next marker (`framesBeforeNextMarker`, from the converter's CONSUMED position `resampledPosition()` =
  `frameIndex - stagedFrames`). The span after a crossing takes its ratio as a step
  (`PlaybackState::stepRatioOnNextPlay` -> `AudioResampler::setRatioNow` = `src_set_ratio`), not a glide.
- `play()` and the muted pass `advanceSourceSilently()` both call it (the muted pass keeps its DEFAULT_BUFFER_SIZE
  chunks), and the comp-slip readers get each span with its own ratio and clip frame.
- `renderPreservingPitch` -> `renderStretchedSpans` (new): the same split, using the stretcher's exact source cursor
  (WSOLA and Rubber Band).
- `warpRatio()` -> `warpRatioAt(position)`; same arithmetic.
- A clip with fewer than two markers (every unwarped clip, every follower/leader without markers, previews, the
  metronome, pooled frozen-take voices) is one span with the same ratio expression (float `warp / speed`), so its
  call sequence and output are unchanged. The clip speed curve (ED-152/ED-179) stays one value per period and keeps
  libsamplerate's glide, as before; only a warp-segment change is a step.
- `docs/WARP.md` §3 limits updated.

Files: `include/Sample.h`, `src/core/Sample.cpp`, `include/AudioResampler.h`, `src/core/AudioResampler.cpp`,
`include/SamplePlayHandle.h`, `src/core/SamplePlayHandle.cpp`; test `tests/src/tracks/SampleClipWarpCrossingTest.cpp`;
registration in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`,
`tests/upstream-modifications.txt`.

## Commands and exit codes (logs in ~/.config/kads/zene/state/runs/new-p8-212.r1/logs)

All commands from the worktree root unless `cd build/tests` is shown. Builds go through the lane's build guard
(named targets only).

| step | command | EXIT | log |
|---|---|---|---|
| RED build (test only, product unchanged) | `cmake --build build --target SampleClipWarpCrossingTest -j4` | 0 | 03-build-red.log |
| RED run | `cd build/tests && ctest -R SampleClipWarpCrossingTest --output-on-failure` | **8** (3 slots FAIL, see above) | 04-test-red.log |
| GREEN build | `cmake --build build --target zene SampleClipWarpCrossingTest SampleClipWarpTest SampleClipMuteCursorTest AudioResamplerRatioTest SampleClipStretchTest SampleClipRubberBandTest SampleClipWarpModesTest -j4` | 0 | 05-build-green.log |
| GREEN run (family) | `cd build/tests && ctest -R 'SampleClipWarpCrossingTest\|SampleClipWarpTest\|SampleClipMuteCursorTest\|AudioResamplerRatioTest\|SampleClipStretchTest\|SampleClipRubberBandTest\|SampleClipWarpModesTest' --output-on-failure` | **0** (7/7) | 06-test-green.log |
| 4b reverse | `git diff -- include/Sample.h src/core/Sample.cpp include/AudioResampler.h src/core/AudioResampler.cpp include/SamplePlayHandle.h src/core/SamplePlayHandle.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b build without fix | `cmake --build build --target zene SampleClipWarpCrossingTest -j4` | 0 | 07-build-reverted.log |
| 4b run without fix | `cd build/tests && ctest -R SampleClipWarpCrossingTest --output-on-failure` | **8** (same 3 slots FAIL) | 08-test-reverted.log |
| 4b reapply | `git apply logs/fix.patch` | 0 | - |
| 4b build with fix | `cmake --build build --target zene SampleClipWarpCrossingTest -j4` | 0 | 09-build-reapplied.log |
| 4b run with fix | `cd build/tests && ctest -R SampleClipWarpCrossingTest --output-on-failure` | **0** | 10-test-reapplied.log |
| headers' consumers | `cmake --build build --target zene <91 test targets of the family below> -j4` | 0 | 17-build-broad.log |
| plugins (Sample.h layout changed) | `cmake --build build --target <every plugin target> -j4` | 0 | 19-build-plugins.log |
| freeze transcripts | `cd build/tests && ctest -R 'ControlFreezeCommandsTranscript\|ControlBusFreezeTranscript\|ControlFreezeTracksTranscript'` | 0 (3/3) | 20-test-freeze.log |
| broad family | `cd build/tests && ctest -j4 -R 'Sample\|Resampl\|Warp\|Clip\|Take\|Comp\|Stretch\|Metronome\|Freeze\|Preview\|RubberBand\|Transient' --output-on-failure` | 8: 106/111 pass, see below | 21-test-broad.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, all 8 rows PASS | 14-feature-check.log |

Broad family, the 5 not passing (none is in this change's path):
- `NoteCanvasComplexityGate`, `MmpzGitToolsComplexity`: "complexity-gate: lizard is not installed" - the box, not the code
  (feature_check's own complexity row, which does run, is PASS).
- `FreeBoySampleRateHandoff`, `NeuralAmpCompareRateTest`, `NeuralAmpWavRunSampleRateWarning`: "Not Run" - their
  executables are not separate build targets here (`No rule to make target`, 22-build-notrun.log); they match the
  pattern only through "SampleRate" and exercise the FreeBoy / NeuralAmp plugins. NOT verified this session.
- An earlier broad run (18-test-broad.log) also failed `ControlFreezeCommandsTranscript` and `ControlBusFreezeTranscript`
  with a silent reference render: the `audiofileprocessor` plugin binary was stale against the new
  `Sample::PlaybackState` layout. After rebuilding the plugin targets (19) both pass (20, 21).

Gate table (14-feature-check.log):
```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **Fails without the fix, passes with it:** 4b above - reverted run EXIT 8 (08-test-reverted.log: the three
  crossing slots FAIL with the numbers quoted in "Evidence"), reapplied run EXIT 0 (10-test-reapplied.log).
- **Deterministic:** no clock, no sleep, no thread. Each slot constructs a `SamplePlayHandle` over a clip and calls
  `play()` directly on fixed 4096-frame spans; the source is a position ramp (frame f has level f / 2^19, exact in
  float) and the markers are literal (`M0=(0,0)`, `M1=(trunc(framesPerTick),1)`, `M2=(M1 + 4*framesPerTick*48, 49)`),
  so every expected value is arithmetic on the mapping. Tolerance: 3 x the fast speed (12 source frames) on the
  resample paths; 2000 frames on the stretcher's mean, against a defect error of ~11,000.
- **At the cause and complete:** the cause is one ratio per `Sample::play` call per period, read at the staged
  position. Every caller of the old `warpRatio()` was changed: `play()` resample branch, `advanceSourceSilently()`
  (muted pass) and `renderPreservingPitch()` - all three are split at markers and each has a test slot. The comp-slip
  readers get each span with its ratio and clip frame. `renderTransientRepeat` does not use the warp ratio (its own
  cursor and interval), so it is unchanged. `PlaybackState::reset()` clears the step request and
  `resetPooledVoice()` clears `m_spanWarpRatio`, so a recycled voice starts like a new one.
- **Realtime:** the new code runs on the audio thread (`renderResampled`, `framesBeforeNextMarker`, `sourceSpeedFor`,
  `resampledPosition`, `warpRatioAt`, `renderStretchedSpans`, `PlaybackState::applyRatio`,
  `AudioResampler::setRatioNow`). It is arithmetic over the handle's fixed-capacity `WarpMarkers` copy plus
  `src_set_ratio`, which only validates the ratio and sets libsamplerate's `last_ratio` - no allocation, lock, wait,
  I/O or log. `crossingAMarkerDoesNotAllocate` renders a crossing period under the allocation probe: 0 allocations.
  `setRatioNow` throws only on a ratio libsamplerate refuses, exactly as `process()` already does on the same path.
- **No collateral damage:** nothing is saved or loaded differently (no serialisation touched). A clip with fewer than
  two markers - every unwarped clip, every marker-less tempo leader, previews, the metronome, frozen-take voices - makes
  the same single `Sample::play` call with the same float ratio expression as before, and `applyRatio` without a step
  request is `setRatio` exactly; 106 of the 111 sample/clip/warp/take/freeze tests pass (21-test-broad.log) and the
  other 5 are the environment / not-run cases listed above. For warped
  clips the rendered audio changes only where a marker is crossed, which is the defect. No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; verdict is FIXED.
- **Undo / commands:** no command, undo or control-surface code touched.
- **Portability:** C++20 and libsamplerate API only (`src_set_ratio` is in every libsamplerate release the tree
  already builds against with `src_process`/`src_reset`); no Qt API added.

Delegation: Haiku ran the first RED build (it found the new target missing before reconfigure; I reran the build)
and tried the full-tree rebuild (the lane's build guard refuses full builds, exit 97). I ran every other build and
test, with output going to the log folder. Sonnet was unavailable this session (plan limit). DeepSeek was not used:
each remaining step was a single command whose output went to a log.

## Other findings

- Reading the rate from the converter's INPUT position is exact for the linear converter (the default and the
  realtime voice) but early by libsamplerate's own look-ahead for the sinc qualities, which buffer input greedily.
  The old code had the same offset (plus the up-to-256-frame staging lead). A sample-exact change for sinc would
  need the converter's output-side position. Not changed here.
- The comp-slip readers (`CompSlipReaders::render`) still let libsamplerate glide to a new ratio over their span
  instead of stepping; they read other source spans, so a marker step on the main read does not map to theirs.
- `NoteCanvasComplexityGate` and `MmpzGitToolsComplexity` fail on this box because `lizard` is not installed.
