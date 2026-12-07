FIXED

## Evidence

The finding reproduced on `8e48d6bd35`. Before the fix, `plugins/ConvolutionReverb/ConvolutionReverb.cpp:250–268` loaded the full `SampleBuffer` before trimming it. `src/core/SampleBuffer.cpp:111–142` called the unrestricted decoder, and `src/core/SampleDecoder.cpp:146–170` sized both the libsndfile staging array and the stereo result from the full file's frame count. The same operation had a second unrestricted call in `src/core/ControlCommandsDeviceTools.cpp:362–376`. The effect menu invokes that command at `src/gui/EffectDeviceMenu.cpp:164–169`.

The plugin now requests the first five seconds at the source rate plus its existing 4,096 source frames of resampler lookahead. It still keeps five seconds of taps at the engine rate. The command validates the leading five seconds before asking the plugin to restore the impulse. The allocation bound depends on the source rate and channel count. The libsndfile and Vorbis paths limit their PCM reads to the window, and the DrumSynth path renders only its covering blocks. The prefix decoder can accept usable audio when damage lies wholly beyond the window it reads.

- `plugins/ConvolutionReverb/ConvolutionReverb.cpp:244–262` requests the bounded buffer and trims the resampled channels to the engine-rate limit.
- `src/core/ControlCommandsDeviceTools.cpp:371–395` bounds preflight, restores settings and records one undo step after success.
- `include/SampleDecoder.h:64–71` declares the two window operations. `src/core/SampleDecoder.cpp:306–361` sets the frame bound, limits the libsndfile read and scopes its handle. `src/core/SampleDecoder.cpp:364–404` and `src/core/SampleDecoder.cpp:207–244` bound Vorbis and DrumSynth. `src/core/SampleDecoder.cpp:460–494` shares those backends and keeps full-length measurement opt-in for analysis.
- `src/core/SampleBuffer.cpp:111–161` shares the existing path resolution and error reporting. The full and prefix callers select their respective decoders there.
- `tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp:355–372` and `tests/src/core/DeviceDspTestParts1.h:435–457` exercise the direct and registered-command paths.

## Verification

The test matrix was written before the tests or product were edited in `03-test-matrix.txt`. The logs below are under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs`. CTest commands ran from `build/tests` and other commands ran from the worktree. The recorded exits are unpiped.

- `01-targets.log`  `cmake --build build --target help`  `EXIT=0`
- `02-ctest-list.log`  `ctest -N -R 'Convolution|SampleDecoder'`  `EXIT=0`
- `04-red-build.log`  `cmake --build build -j4 --target zene ConvolutionFftwPlanScopeTest`  `EXIT=0`
- `05-red-command-build.log`  `cmake --build build -j4 --target zene convolutionreverb deesser transientshaper vocoder dynamiceq DeviceDspTest`  `EXIT=0`
- `06-red-plugin-test.log`  `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure`  `EXIT=8`
- `07-red-command-test.log`  `ctest -R '^DeviceDspTest$' --output-on-failure`  `EXIT=8`
- `08-green-build.log`  `cmake --build build -j4 --target zene convolutionreverb ConvolutionFftwPlanScopeTest DeviceDspTest BrowserFeaturesWindowTest BrowserPreviewWindowTest ClipImportFileTest RecordingRecoveryMenuTest SampleDecoderLimitTest SampleDecoderOggChannelTest SampleDecoderOggStateTest SampleDecoderShortReadTest SessionLibrarySaveTest StemSplitBackgroundTest TaskCenterTest`  `EXIT=0`
- `09-changed-complexity.log`  `lizard include/SampleDecoder.h src/core/SampleDecoder.cpp src/core/SampleBuffer.cpp src/core/ControlCommandsDeviceTools.cpp plugins/ConvolutionReverb/ConvolutionReverb.cpp tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp tests/src/core/DeviceDspTestParts1.h`  `EXIT=1`
- `10-green-family.log`  `ctest -R '^(ConvolutionFftwPlanScopeTest|DeviceDspTest|SampleDecoder.*Test|BrowserFeaturesWindowTest|BrowserPreviewWindowTest|ClipImportFileTest)$' -V --output-on-failure`  `EXIT=0`
- `11-changed-complexity.log`  `lizard include/SampleDecoder.h src/core/SampleDecoder.cpp src/core/SampleBuffer.cpp src/core/ControlCommandsDeviceTools.cpp plugins/ConvolutionReverb/ConvolutionReverb.cpp tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp tests/src/core/DeviceDspTestParts1.h`  `EXIT=0`
- `12-final-green-build.log`  `cmake --build build -j4 --target zene convolutionreverb ConvolutionFftwPlanScopeTest DeviceDspTest BrowserFeaturesWindowTest BrowserPreviewWindowTest ClipImportFileTest RecordingRecoveryMenuTest SampleDecoderLimitTest SampleDecoderOggChannelTest SampleDecoderOggStateTest SampleDecoderShortReadTest SessionLibrarySaveTest StemSplitBackgroundTest TaskCenterTest`  `EXIT=0`
- `13-final-green-family.log`  `ctest -R '^(ConvolutionFftwPlanScopeTest|DeviceDspTest|SampleDecoder.*Test|BrowserFeaturesWindowTest|BrowserPreviewWindowTest|ClipImportFileTest)$' -V --output-on-failure`  `EXIT=0`
- `14-reverse.log`  `git diff -- include/SampleDecoder.h plugins/ConvolutionReverb/ConvolutionReverb.cpp src/core/ControlCommandsDeviceTools.cpp src/core/SampleBuffer.cpp src/core/SampleDecoder.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs/fix.patch`  `EXIT=0`
- `15-reverse-build.log`  `cmake --build build -j4 --target zene convolutionreverb ConvolutionFftwPlanScopeTest DeviceDspTest`  `EXIT=0`
- `16-reverse-plugin-test.log`  `ctest -R '^ConvolutionFftwPlanScopeTest$' --output-on-failure`  `EXIT=8`
- `17-reverse-command-test.log`  `ctest -R '^DeviceDspTest$' --output-on-failure`  `EXIT=8`
- `18-restore.log`  `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs/fix.patch`  `EXIT=0`
- `19-restored-build.log`  `cmake --build build -j4 --target zene convolutionreverb ConvolutionFftwPlanScopeTest DeviceDspTest BrowserFeaturesWindowTest BrowserPreviewWindowTest ClipImportFileTest RecordingRecoveryMenuTest SampleDecoderLimitTest SampleDecoderOggChannelTest SampleDecoderOggStateTest SampleDecoderShortReadTest SessionLibrarySaveTest StemSplitBackgroundTest TaskCenterTest`  `EXIT=0`
- `20-restored-plugin-test.log`  `ctest -R '^ConvolutionFftwPlanScopeTest$' -V --output-on-failure`  `EXIT=0`
- `21-restored-command-test.log`  `ctest -R '^DeviceDspTest$' -V --output-on-failure`  `EXIT=0`
- `22-restored-family.log`  `ctest -R '^(ConvolutionFftwPlanScopeTest|DeviceDspTest|SampleDecoder.*Test|BrowserFeaturesWindowTest|BrowserPreviewWindowTest|ClipImportFileTest)$' -V --output-on-failure`  `EXIT=0`
- `23-gates.log`  `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs/23-gate-details python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-96`  `EXIT=0`
- `24-stage.log`  `git add include/SampleDecoder.h plugins/ConvolutionReverb/ConvolutionReverb.cpp src/core/ControlCommandsDeviceTools.cpp src/core/SampleBuffer.cpp src/core/SampleDecoder.cpp tests/src/core/DeviceDspTestParts1.h tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp tests/upstream-modifications.txt docs/qwen-fixes-2026-10/cluster-new-p9-96.md && git diff --cached --check && git diff --cached --stat`  `EXIT=0`
- `25-commit.log`  `git commit -m 'fix: bound convolution impulse decoding (new-p9-96)'`  `EXIT=0`
- `27-completion.log`  `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-96.r1/logs/27-gate-details python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-96 new-p9-96`  `EXIT=0`

The initial CTest runs and the product-only reversal reached the decoder assertions. The direct load reported `Actual (decodes.full): 1` with expected `0`. The registered command reported `Actual (SampleDecoder::decodeCallCountsForTesting().full): 10` with expected `8`, a delta of two. The six-second fixtures loaded before those assertions. The final restored runs passed both regressions, and the related family passed all nine CTest targets.

The first targeted complexity inspection reported CCN 18 for the modified `boundedSF` and exited 1. Splitting the length handling brought `boundedSF` to CCN 10 and its new helper to CCN 8. The repeat inspection exited 0. All eight feature gates passed. The table is in `23-gates.log`.

## Self-check

- Reversed and restored regression evidence is in logs 14 through 22. The two reversed CTest exits were 8 after successful builds, and both restored CTest exits were 0. The patch contains the five product files and leaves the test assertions present in both builds.
- Both fixtures contain six seconds of PCM and use `SampleDecoder::decodeCallCountsForTesting`. The tests stop the engine device before loading, so the counters observe synchronous work. The direct test also checks the installed path and the five-second tail plus one convolution partition. The command test drives the registered handler and checks the audible impulse and zero allocations during block processing.
- The menu and agent use `impulseLoad`, which restores effect state through `controlRestoreEffectState` in `src/core/ControlDeviceSupport.cpp:561–567`. Project restore and the sample-rate callback reach the same kernel builder at `plugins/ConvolutionReverb/ConvolutionReverb.cpp:173–187`, `:199–208` and `:239–244`. The reconfiguration case exercised a rate change with a readable impulse and another after deleting it. The FFTW resource case injected allocation and plan failures. Decoder allocation failure was untested. The existing tests also covered matching and different rates, a one-frame response, a missing path, an unsupported resampling ratio and reporting a missing saved impulse.
- The full sample loader still calls `SampleDecoder::decode`. The analysis callers of `decodeLimited` still get the total frame count, including the analysis-only scan for formats without a known length. Browser features, preview, clip import and all four decoder test targets passed. Saved impulse paths and sample-load diagnostics use the existing serialization and path-resolution code. The five-second tap cap and resampler lookahead still apply on reload.
- The render callback at `plugins/ConvolutionReverb/ConvolutionReverb.cpp:312–338` sees the kernel through the existing guarded swap at `:213–223`. The new decoding and buffer construction execute in the control-side builder. `src/core/AudioEngine.cpp:1422–1432` and `src/core/AudioEngine.cpp:1448–1459` stop processing before the device-change signal and restart afterward. The command still records one settings inverse after a successful restore, as declared in `src/core/ControlReversibilityTableW3Devices.cpp:57–58`. The command refusal test checked that an unresamplable file leaves the prior response and undo depth intact. Local TSan was unavailable.
- The command-file sibling handlers `rack.split` and `mixer.console_apply` match the baseline. The rack siblings checked are `rack.add_chain`, `rack.get_state`, `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`, `rack.layer_zone_add`, `rack.layer_zone_remove`, `rack.layer_zone_set`, `rack.layers`, `rack.macro_add`, `rack.macro_remove`, `rack.macro_set`, `rack.macro_set_pair`, `rack.macro_target_add` and `rack.macro_target_remove`. Their chain, layer and macro handlers are outside the impulse-validation change. The only command-handler diff is the bounded read in `impulseLoad`.
- The verdict is FIXED based on the reproduced defect and the reversed and restored results. This is a local Linux C++20 / Qt 6 build. The change uses the existing Qt file APIs, C++ ownership and the existing decoder backends. Qt 5, MSVC and macOS execution were unavailable locally.

## Other findings

The test harness emitted local Fontconfig cache warnings. The reported CTest results include those runs.
