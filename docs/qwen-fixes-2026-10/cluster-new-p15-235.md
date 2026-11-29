FIXED

# new-p15-235: a cancel after the last per-frame check could still publish the WAV

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-235.r1/logs/`

## Verdict: REAL

- `src/core/VideoAudioExtract.cpp` `reportFrame()` (the only cancel check, ~line 206-213) runs once per decoded frame, and `decodeAll()` then flushes the resampler. `extract()` went straight from `decodeAll` to `sink.commit()` with no check in between. A `control->cancel` set (the task's Cancel button, or `aboutToQuit` in `ControlCommandsVideo.cpp:305`) after the last frame's check published the WAV (`QSaveFile::commit`) over the destination although the header documents "a cancelled run fails, leaving @a wav unchanged" (`include/VideoAudioExtract.h:61-62`).
- The red run below shows it: with the cancel set at that point `extractVideoAudio` returned success.

Note on the review hint: the code on this branch does have `WavSink::commit()` and a `QSaveFile` temp file (`VideoAudioExtract.cpp:~151`), so the check goes before `sink.commit()`. An uncommitted `QSaveFile` is discarded when the sink is destroyed (Qt docs, `QSaveFile::cancelWriting`: "simply make sure not to call commit()"; direct-write fallback is off, `setDirectWriteFallback(false)`), so no separate `discard()` is needed - the test checks that no temporary file is left.

## Fix

- `src/core/VideoAudioExtract.cpp`: new `publish(sink, wav, control)` is the commit point. It re-checks `control->cancel` and returns "the extraction was cancelled" (shared via `cancelledText()`, also used by `decodeFailureText`); only then does it run the `frames <= 0` check and `sink.commit()`. `extract()` calls it and fills `*out` only when it returns empty. Comment there: after `sink.commit()` a cancel cannot be honoured, the WAV is already in place. This also covers a cancel during the final flush in `decodeAll` (no separate check needed).
- Both callers go through `extract()` (direct `extractVideoAudio` and the background worker in `ControlCommandsVideo.cpp:307-315`). The background path already maps a non-empty `why` with `cancel` set to `TaskState::Cancelled` (`landExtracted`, `ControlCommandsVideo.cpp:276-279`), so it needs no change. A cancel after commit lands the audio as before (unchanged behaviour; I did not change `landExtracted`).
- Seam: `VideoExtractControl::afterDecode` (`include/VideoAudioExtract.h`), a `std::function<void()>` that is empty in the product and called on the decoding thread just before the commit point. It changes no behaviour; it is what lets the test cancel at exactly that moment without a timing race. It was committed with the test, before the fix, so the red run builds and fails on its behaviour assertion.
- No audio-thread code, no control command, no saved-data change.

## Regression test

`tests/src/core/VideoTrackTestParts1.h` `VideoTrackTest::aCancelAfterTheLastFrameCheckStillStopsBeforeTheWavCommits`: pre-existing `existing.wav`-style destination, `control.afterDecode` sets `cancel`; expects `extractVideoAudio` false, error contains "cancelled", destination bytes unchanged, directory listing unchanged (no temp file). (The test returns early rather than skipping when there is no FFmpeg clip.)

## Commands (EXIT codes from the logs)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (seam + test, no fix) | `cmake --build build --target zene VideoTrackTest -j4 > logs/build-1.log` | 0 |
| RED run | `cd build/tests && ctest -R VideoTrackTest --output-on-failure > logs/test-1.log` | 8 - `aCancelAfterTheLastFrameCheckStillStopsBeforeTheWavCommits` failed: `'!extractVideoAudio(...)' returned FALSE. (a cancel before the commit published the WAV)` at `VideoTrackTestParts1.h:414`; 34 passed, 1 failed, 1 skipped (`withoutFfmpegEveryCommandIsUnavailable`) |
| GREEN build | same target, `logs/build-2.log` | 0 |
| GREEN run | `ctest -R VideoTrackTest --output-on-failure > logs/test-2.log` | 0 (1/1 passed) |
| 4b revert | `git diff -- src/core/VideoAudioExtract.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build / run | `logs/build-3.log` / `logs/test-3.log` | 0 / 8 (same failure, 34 passed, 1 failed, 1 skipped) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build / run | `logs/build-4.log` / `logs/test-4.log` | 0 / 0 |
| Gates | `python3 .../feature_check.py <worktree> > logs/gates-1.log` | 0 - all PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

The rest of the `VideoTrackTest` binary (35 cases, including `cancelledDirectExtractionPreservesExistingDestination` and `aCancelledBackgroundExtractionAddsNothing`) passes with the fix. The 4b proof keeps the seam and reverts only the check, because the seam was committed beforehand (`152db31566`) so that the red build compiles. TSan does not run on this box: the cancel flag is an `std::atomic<bool>` read with the default ordering, and the seam is called on the same thread as the commit, so no new shared state is introduced.

## Other findings

None.

Delegation: Haiku ran the red build/test, then the green build/test and the revert / re-apply proof; I read the logs and the failure message myself.

## Self-check

- **Red/green with the product change reverted:** with `git apply -R logs/fix.patch` (the `publish()` check) the test failed, ctest EXIT=8 (`logs/test-3.log`, also `logs/test-1.log` before the fix); with the fix ctest EXIT=0 (`logs/test-2.log`, `logs/test-4.log`). Both builds exited 0, so the failure is the behaviour assertion at `VideoTrackTestParts1.h:414`, not a build error.
- **Deterministic:** no timing, sleeps or threads. The cancel is raised by the `VideoExtractControl::afterDecode` seam, called synchronously on the extracting thread after the decode and before the commit point, so the cancel lands at exactly the moment the finding describes on every run.
- **Cause and completeness:** the cause is the missing check between the last `reportFrame` check / resampler flush and `sink.commit()`; `publish()` is on the only path to `commit()` (`extract()`), and `extract()` is the only body behind both `extractVideoAudio` overloads (direct and the background worker, `ControlCommandsVideo.cpp:310`). The background task maps the returned error with `cancel` set to `TaskState::Cancelled` (`ControlCommandsVideo.cpp:276-279`); the sibling no-FFmpeg stub never writes. `decodeFailureText` shares `cancelledText()`, so the text is identical on both cancel paths.
- **No collateral damage:** nothing is saved or loaded by this change; a run that is never cancelled takes the same steps as before (the seam is empty in the product, the check reads one atomic). No limit or rejection was added; `afterDecode` is a new default-empty member, so existing `VideoExtractControl` users compile unchanged. `VideoTrackTest` (35 cases) passes with the fix.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.
