ALREADY-FIXED

4961: ALREADY-FIXED — `stem.job_start` promises resampling and the engine performs it (44100 Hz output)

Finding: `src/core/ControlCommandsStems.cpp:249` (historical) said non-44.1 kHz audio is resampled, while
`src/core/ControlStemSupport.cpp` refused a mismatched rate because "resampling is not implemented yet"
(SPEC-stem-split.md OQ-1).

## Decision and code evidence

The branch already carries the fix, commit `44e0826335` ("stem separation resamples a source to the model's
44.1 kHz instead of refusing it (E27)"). I read its diff this session with `git show 44e0826335 --
src/core/ControlCommandsStems.cpp src/core/ControlStemSupport.cpp src/gui/StemSplitController.cpp` (EXIT=0).
It deletes the refusal — "No resampler, by decision ... resampling is not implemented yet (SPEC-stem-split.md
OQ-1)" — replaces it with `mix = resampleBuffer(mix, StemModelSampleRate);`, and replaces the description
sentence ("when its rate is not 44100 Hz (resampling is not implemented - SPEC-stem-split.md OQ-1)") in the
same commit.

Current code, read this session (line numbers confirmed with `nl -ba`):

- `src/core/ControlCommandsStems.cpp:354-355`: "The source must be stereo; a rate other than the model's own
  44100 Hz is resampled to it first (offline, the engine's best sinc converter), so the stems come back at
  44100 Hz." The promise the finding quotes, now true.
- `src/core/ControlStemSource.cpp:129-130`: "a source at another rate is resampled to the model's own,
  offline, instead of refused" / `return resampleBuffer(decoded, StemModelSampleRate);`. The loader refuses
  only a file the decoders cannot read (`:119-123`) or a length that cannot fit a job (`:49-50`, `:124-128`),
  never a rate.
- `src/core/SampleBufferResample.cpp:94`: `AudioResampler resampler(AudioResampler::Mode::SincBest, 2);`, and
  `src/core/AudioResampler.cpp:95-96` maps `Mode::SincBest` to `SRC_SINC_BEST_QUALITY` — "the engine's best
  sinc converter" is literal, not a paraphrase.
- `src/core/ControlStemSupport.cpp:227-237`: the command thread reads only the header (`stemSourceLength`),
  `record.sampleRate = StemModelSampleRate` (`:230`), and the loader `stemDecodeAtModelRate` (`:236`) is
  handed to `m_manager.submitFrom` (`:235-237`), so the decode and the conversion run on the worker.
- The GUI sibling takes the same route: `src/gui/StemSplitController.cpp:250-255` hands a file path to
  `startJob`, or prepares a native-rate WAV for an in-memory clip; an fff grep for `resampleBuffer` finds no
  hit under `src/gui/` (lane 5397 recorded the same at `docs/qwen-fixes-2026-10/cluster-5397.md:5-24`).
- The contract is stated where callers read it: `include/ControlStemSupport.h:122-124` ("An input rate other
  than the model's own is RESAMPLED to it offline (0.5.0 E27), not refused"),
  `include/StemSeparation/StemTypes.h:71-73`, and `docs/KNOWN-LIMITATIONS.md:1886-1889` ("other input rates
  are resampled to it offline ... instead of being refused").

The two backends still refuse a buffer that is not at 44100 Hz (`src/core/OnnxRuntimeStemSeparator.cpp:253-257`,
`src/core/ExternalProcessStemSeparator.cpp:264-269`). That is their own contract, not the command's: every
route into them submits at `StemModelSampleRate` (`src/core/ControlStemSupport.cpp:230`, `:237`), after the
conversion above. The 18-test stem family (that backend's own refusal test included) passes; see below.

End-to-end evidence from this session: ctest `ControlStemCommands` (#1017) submits a 1 s stereo 48 kHz WAV
through the registered `stem.job_start` over the real control socket and asserts the job is accepted with
`sample_rate == 44100` (`tests/stem_commands_lib.py:274-284`). It passed, not skipped: `test-1.log`, EXIT=0.

## The regression test added here

No product change was needed, but nothing pinned this contract at the C++ seam, so
`tests/src/core/StemJobLoaderTest.cpp` gains `testAJobSourceAtAnotherRateIsResampledNotRefused` (`:184-210`):

- `writeFortyEightKilohertzSource` (`:54-67`) writes a 0.1 s stereo 48 kHz PCM16 WAV with one burst, so a
  conversion that drops the audio is visible;
- the header path reports 4800 frames at 48000 and `stemFramesAtModelRate` 4410 (`:199-202`);
- `control::stemDecodeAtModelRate` — the loader `ControlStemSupport.cpp:236` hands the manager — must return
  a non-null buffer at 44100 Hz, 4410 frames long, with its burst intact (`:205-209`).

Test matrix for this change:

| Path | Covered |
| --- | --- |
| Normal | 48 kHz stereo source → decoded at 44100, 4410 frames, audio present (`:199-209`) |
| Failure | The pre-E27 refusal ("needs 44100 Hz input") is the RED run below; an undecodable source is still refused by `ControlStemSource.cpp:119-123`, exercised by `tests/stem_commands_lib.py:266-268` in `ControlStemCommands` |
| Exhaustion | Not applicable to this seam: the only bounded quantity is the frame total, which `fitsAtModelRate` (`ControlStemSource.cpp:47-51`) already refuses before the resampler allocates; `tests/src/core/SampleBufferResampleTest.cpp` covers the converter's own extreme rates |
| Reconfiguration | Not applicable: no setting selects the converter; the rate is the model's fixed `StemModelSampleRate` |
| Audio thread | The code under test is the offline worker loader; `stemDecodeAtModelRate` and `resampleBuffer` never run on the audio thread (`include/StemSeparation/StemTypes.h:66-69`) and the test adds nothing to a render path |
| Platforms | Plain C++20/Qt Test plus libsndfile and libsamplerate, both already required by the stem build; the fixture is a RIFF/WAVE PCM16 file, no POSIX path assumption |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4961.r1/logs/`)

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target StemJobLoaderTest SampleBufferResampleTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^(StemJobLoaderTest\|SampleBufferResampleTest\|ControlStemCommands\|StemAvailabilityDocsGate)$' --output-on-failure` — 4/4 passed | 0 | `test-1.log` |
| 3 | `cmake --build build --target StemJobLoaderTest -j4` (test added) | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R '^StemJobLoaderTest$' --output-on-failure` — passed | 0 | `test-2.log` |
| 5 | `git diff -- src/core/ControlStemSource.cpp > logs/red-revert.patch` (the temporary pre-E27 refusal) | 0 | `red-revert.patch` |
| 6 | `cmake --build build --target StemJobLoaderTest -j4` (RED build) | 0 | `build-3-red.log` |
| 7 | `cd build/tests && ctest -R '^StemJobLoaderTest$' --output-on-failure` — **FAIL**: `testAJobSourceAtAnotherRateIsResampledNotRefused`, `'decoded != nullptr' returned FALSE` with `'...mix-48k.wav' is 48000 Hz; stem separation needs 44100 Hz and resampling is not implemented yet`, `StemJobLoaderTest.cpp(206)`, 0/1 passed | **8** | `test-3-red.log` |
| 8 | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/4961.r1/logs/red-revert.patch` | 0 | — |
| 9 | `cmake --build build --target StemJobLoaderTest -j4` (GREEN build) | 0 | `build-4-green.log` |
| 10 | `cd build/tests && ctest -R '^StemJobLoaderTest$' --output-on-failure` — passed | 0 | `test-4-green.log` |
| 11 | `cmake --build build --target zene StemJobManagerTest StemSplitPipelineTest StemSplitBackgroundTest StemSplitMenuTest ControlStemWavTest StemQualityTest StemPythonDiscoveryServiceTest StemModelStoreTest SampleBufferResampleTest -j4` | 0 | `build-5-family.log` |
| 12 | `cd build/tests && ctest -R 'Stem\|SampleBufferResample' --output-on-failure` — 14/18 passed, 4 **Not Run** because their executables were not in the target list of #11 | 8 | `test-5-family.log` |
| 13 | `cmake --build build --target StemExportTest ControlStemExportTest StemPythonDiscoveryTest OnnxRuntimeStemSeparatorTest -j4` | 0 | `build-6-family.log` |
| 14 | `cd build/tests && ctest -R 'Stem\|SampleBufferResample' --output-on-failure` — **18/18 passed** | 0 | `test-6-family.log` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — every gate PASS | 0 | `gates-1.log` |

Step 4b is adapted for an ALREADY-FIXED verdict: there is no product change of mine to reverse, so the RED run
(#5-#7) restores the pre-E27 refusal the finding describes, and #8 reverses exactly that patch. With the
refusal present the test fails (EXIT=8); with the branch's code restored it passes (EXIT=0).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** No product
  change was made (verdict ALREADY-FIXED). The test was proven against the pre-E27 refusal restored in
  `src/core/ControlStemSource.cpp`: build `build-3-red.log` EXIT=0, test `test-3-red.log` **EXIT=8** with the
  engine's own refusal message; after `git apply -R` (EXIT=0) and a rebuild (`build-4-green.log` EXIT=0) the
  test passes (`test-4-green.log` EXIT=0). The patch is `logs/red-revert.patch`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It writes a fixed 4800-frame, 48 kHz,
  stereo PCM16 WAV into a `QTemporaryDir`, reads its header, and calls `stemDecodeAtModelRate` synchronously on
  the test thread with a `std::atomic<bool>` cancel flag that is never set. No timer, no thread, no model file,
  no network. The expected numbers (4800 frames at 48000, 4410 at 44100) are exact integer arithmetic.
- **The fix is at the cause and complete: every caller and sibling checked.** The conversion sits in
  `stemDecodeAtModelRate` (`src/core/ControlStemSource.cpp:130`), whose only caller is the loader lambda at
  `src/core/ControlStemSupport.cpp:236`; `stemStartJob` is called by `stem.job_start`
  (`src/core/ControlCommandsStems.cpp:143`). The GUI route does not resample at all:
  `src/gui/StemSplitController.cpp:250-255` passes a path (`startJob`) or a prepared native-rate WAV, so both
  routes reach the one loader. The backends' own 44100-only checks stay as their contract and are fed 44100
  only (`ControlStemSupport.cpp:230`, `:237`); their refusal test
  (`tests/src/core/OnnxRuntimeStemSeparatorTest.cpp:182`) still passes. Sibling verbs of the same group were
  not touched; the 18-test stem family is green (`test-6-family.log`).
- **No collateral damage.** Only `tests/src/core/StemJobLoaderTest.cpp` changed; no project, save, undo or
  engine code was touched, so old projects load exactly as before. No limit or check was added. The only
  product-adjacent call is `stemDecodeAtModelRate`, unchanged by this lane.
- **ALREADY-FIXED: the code that shows it.** `src/core/ControlCommandsStems.cpp:354-355` (the promise),
  `src/core/ControlStemSource.cpp:129-130` (the conversion), `src/core/SampleBufferResample.cpp:94` with
  `src/core/AudioResampler.cpp:95-96` (SincBest = `SRC_SINC_BEST_QUALITY`), and the fixing commit
  `44e0826335` whose diff removes the OQ-1 refusal from `ControlStemSupport` and the stale description from
  `ControlCommandsStems` in the same change.

## Other findings

- `src/core/ExternalProcessStemSeparator.cpp:266-268` still words its (unreachable through the product)
  backend refusal as "resampling is not implemented yet, SPEC-stem-split.md OQ-1". The backend's contract
  (44100 Hz in) is accurate, but that parenthetical is stale since E27; the docs gate checks only
  `docs/KNOWN-LIMITATIONS.md` and `include/ControlStemSupport.h` for the phrase
  (`tests/stem-availability-docs-gate.py:113-114`, `:186-187`). Not changed here: it is a message on a path no
  registered verb can reach, and touching it would be a product change with no behaviour to test.
